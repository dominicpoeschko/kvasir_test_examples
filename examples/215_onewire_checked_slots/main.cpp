// 215_onewire_checked_slots: kvasir_devices' 1-Wire slot timing, seen from an interrupt that stands in for a heater's
// mains-synchronous one. TIMER0's alarm 0 fires every millisecond, works 40 us and notes how late it started against
// its comparator time. Two phases of MAX31820 conversions on the same pin, one bus each: A with the default masked
// slots, B with checked slots and a SlotGate that keeps every timed part clear of the alarm. Judges itself:
// ONEWIRE|DONE|ok=..|fail=..
//
// What it shows
//   - OneWireSlotTiming::masked (the default): interrupts masked over each slot's timed part, up to the 70 us presence
//     wait and the 65 us write-0 pulse - the alarm runs that late
//   - OneWireSlotTiming::checked: nothing masked; each timed part measured against its MAX31820 maximum, an overrun
//     restarts the transaction from its reset pulse (timingFaults(), lastTimingFault()), timingRetries restarts in a
//     row fail it
//   - Config::SlotGate::open(length): a part starts only when it ends, with a guard, before the alarm's next firing
//   - the SlotTimer: the Clock's ShortInterval by default (HW::SystickClock has one: 214)
//   - two OneWire instantiations on one pin are two state machines: the loop holds the one it is done with
//     (acquire()), so its sensor starts no other transaction
//
// Wiring: as 21 - a DS18B20 / MAX31820 on the board's `onewire` pin with 4.7 k to 3V3. Without one the alarm's numbers
// are still judged (the presence wait is masked too), the readings are not ("no presence").
#include "Board.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Devices/Max31820.hpp>
#include <kvasir/Devices/OneWire.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <ranges>
#include <string_view>
#include <type_traits>

using namespace std::chrono_literals;

namespace HW {
// The 1-Wire line starts as an input; the bus switches it between input and driven low at run time.
struct PinConfig : PinConfigBase {
    static constexpr auto initStepPinConfig = list(makeInput(Pin::onewire{}));
};
}   // namespace HW

using Clock = HW::SystickClock;   // the buses' clock: its ShortInterval times the checked parts
using Timer = HW::TimerClock;     // the alarm's counter; every lateness is taken on it

namespace Heater {
void onTick();

/// The checked bus's SlotGate: a timed part `length` long may start when it ends, with a guard, before the alarm's
/// next firing as scheduled, or when that firing and its handler are over - the schedule is read before the clock, so
/// a firing between the two reads leaves it one period old. jbc_solder_station_fw's HalfCycleTimer::quietFor on one
/// event.
struct Gate {
    static bool open(std::chrono::microseconds length);
};
}   // namespace Heater

using TickAlarm = Kvasir::Timer::Alarm<Timer, 0, &Heater::onTick>;

namespace Heater {
constexpr auto period = 1ms;
constexpr auto work   = 40us;   // the handler's own time (a heater's conversion and control step)
// from open() to the part's first pin change, and the clock reads around it
constexpr auto guard = 10us;
// the longest part a bus asks the gate for: a write-0, tLOW0 max (MAX31820 "AC Electrical Characteristics")
constexpr auto longestPart = 120us;
static_assert(period > work + guard + longestPart + guard,
              "a firing's handler and the longest gated part fit between two firings");

/// 32-bit microseconds: what crosses the atomics (a 64-bit atomic is not lock-free on either core).
using Micros32 = std::chrono::duration<std::uint32_t, std::micro>;
using Signed32 = std::chrono::duration<std::int32_t, std::micro>;

// a firing more than this late counts as delayed
constexpr Micros32 delayedFrom{10};

struct Stats {
    Micros32      worst;
    std::uint32_t firings;
    std::uint32_t delayed;
};

namespace {
    Timer::time_point          due{};   // the handler's own after the first arm
    std::atomic<Micros32::rep> dueLow{};
    std::atomic<Micros32::rep> worst{};
    std::atomic<std::uint32_t> firings{};
    std::atomic<std::uint32_t> delayed{};

    [[nodiscard]] Micros32 lowOf(Timer::time_point t) {
        return Micros32{static_cast<Micros32::rep>(t.time_since_epoch().count())};
    }

    /// `to` - `from` on the TIMER's low word: right within half its 2^32 us wrap.
    [[nodiscard]] Signed32 between(Micros32 from,
                                   Micros32 to) {
        return Signed32{static_cast<Signed32::rep>(to.count() - from.count())};
    }

    void start() {
        due = Timer::now() + period;
        dueLow.store(lowOf(due).count(), std::memory_order_relaxed);
        TickAlarm::arm(due);
    }

    /// From here on. The loop's stores against the handler's read-modify-writes: the handler runs to its end before
    /// the loop goes on, so a store either follows it or the handler sees the zero.
    void restartStats() {
        worst.store(0, std::memory_order_relaxed);
        firings.store(0, std::memory_order_relaxed);
        delayed.store(0, std::memory_order_relaxed);
    }

    [[nodiscard]] Stats stats() {
        return {Micros32{worst.load(std::memory_order_relaxed)},
                firings.load(std::memory_order_relaxed),
                delayed.load(std::memory_order_relaxed)};
    }
}   // namespace

void onTick() {
    auto const late = Micros32{
      static_cast<Micros32::rep>(std::max(Timer::now() - due, Timer::duration::zero()).count())};
    if(late.count() > worst.load(std::memory_order_relaxed)) {
        worst.store(late.count(), std::memory_order_relaxed);
    }
    firings.store(firings.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    if(late > delayedFrom) {
        delayed.store(delayed.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    }
    Timer::delay(work);
    due += period;
    dueLow.store(lowOf(due).count(), std::memory_order_relaxed);
    TickAlarm::arm(due);
}

bool Gate::open(std::chrono::microseconds length) {
    auto const next  = Micros32{dueLow.load(std::memory_order_relaxed)};
    auto const toDue = between(lowOf(Timer::now()), next);
    return toDue > length + guard || toDue < -(work + guard);
}
}   // namespace Heater

/// The sensor's knobs: a failed transaction is tried again after 5 ms, not 200 - without a sensor the bus then still
/// runs a presence wait every few milliseconds, so phase A's masked waits meet the alarm often enough to be measured.
struct SensorConfig : Kvasir::Max31820Defaults {
    static constexpr auto retryDelay = 5ms;
};

struct CheckedConfig : Kvasir::OneWireDefaults {
    static constexpr auto slotTiming = Kvasir::OneWireSlotTiming::checked;
    using SlotGate                   = Heater::Gate;
};

// 16 bytes of buffer: the scratchpad read is nine
using MaskedBus  = Kvasir::OneWire<Clock, HW::Pin::onewire, 16>;
using CheckedBus = Kvasir::OneWire<Clock, HW::Pin::onewire, 16, CheckedConfig>;
static_assert(MaskedBus::slotTiming == Kvasir::OneWireSlotTiming::masked,
              "masked is the default");
static_assert(std::is_same_v<CheckedBus::SlotTimer,
                             Clock::ShortInterval>,
              "the checked parts are timed on the SysTick counter alone (214)");

using MaskedSensor  = Kvasir::Max31820<MaskedBus, Clock, SensorConfig>;
using CheckedSensor = Kvasir::Max31820<CheckedBus, Clock, SensorConfig>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         Timer,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::PinConfig,
                                         TickAlarm>;

namespace {
constexpr auto phaseLength = 10s;
// a phase's last transaction ends within the bus's own deadline (transactionTimeout + slotBudget a bit)
constexpr auto endDeadline = 1s;
// The masked parts are 65..70 us: an alarm due in one starts the rest of it late. A phase gives about twelve
// conversions with a sensor (a presence wait every ~6 ms without one), so the alarm lands in some part's first 40 us.
constexpr auto maskedAtLeast = Heater::Micros32{30};
constexpr auto checkedAtMost = Heater::Micros32{10};

int ok{};
int fail{};

std::string_view tally(bool good) {
    if(good) {
        ++ok;
        return "ok";
    }
    ++fail;
    return "FAIL";
}

void judge(bool             good,
           std::string_view what) {
    auto const verdict = tally(good);
    UC_LOG_I("ONEWIRE|CHECK|{}|{}", what, verdict);
}

void judgeLate(bool             good,
               std::string_view what,
               Heater::Micros32 worst,
               std::string_view relation,
               Heater::Micros32 bound) {
    auto const verdict = tally(good);
    UC_LOG_I("ONEWIRE|CHECK|{}: alarm worst {} late, {} {}|{}",
             what,
             worst,
             relation,
             bound,
             verdict);
}

void housekeeping() {
    StackProtector::turn();
    Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
}

// Read ROM (33h) and the ROM code's family code 28h in its low byte (MAX31820 "Read ROM [33h]", "64-Bit Lasered ROM
// Code"): with one part on the bus only.
constexpr std::byte    readRom{0x33};
constexpr std::byte    familyCode{0x28};
constexpr std::uint8_t romBytes = 8;

enum class Presence : std::uint8_t { sensor, noPulse, noPart };

struct Probe {
    Presence      presence;
    std::uint64_t rom;
};

/// Before the phases, on the masked bus: does a MAX31820 answer? A line without a part and its pull-up can read low
/// at the presence sample; then the ROM comes back as no MAX31820's.
Probe probe() {
    Probe p{Presence::noPulse, 0};
    if(!MaskedBus::acquire()) { return p; }   // idle at boot: nobody else holds it
    MaskedBus::sendReceive(Clock::now(), std::array{readRom}, romBytes);
    auto state = MaskedBus::operationState(Clock::now());
    while(state
          == MaskedBus::OperationState::ongoing) {   // bounded: the bus's transaction deadline
        MaskedBus::turn();
        state = MaskedBus::operationState(Clock::now());
    }
    if(state == MaskedBus::OperationState::succeeded) {
        std::array<std::byte, romBytes> bytes{};
        MaskedBus::getReceivedBytes(bytes);
        for(auto const b : std::views::reverse(bytes)) {   // the low byte first on the wire
            p.rom = (p.rom << 8U) | std::to_integer<std::uint64_t>(b);
        }
        bool const part = MaskedBus::crc(bytes) == 0 && bytes.front() == familyCode;
        p.presence      = part ? Presence::sensor : Presence::noPart;
    }
    MaskedBus::release();
    return p;
}

struct Outcome {
    Heater::Stats alarm;
    std::uint32_t readings;
    std::uint32_t errors;
    bool          ended;   // the last transaction ended and the loop holds the bus
};

/// phaseLength of conversions on `Bus`, then the transaction in flight to its end; the loop then holds the bus, so
/// `Sensor` starts no other.
template<typename Bus,
         typename Sensor>
Outcome runPhase() {
    Sensor sensor{};
    Heater::restartStats();
    auto const end = Clock::now() + phaseLength;
    while(Clock::now() < end) {
        Bus::turn();
        sensor.turn();
        housekeeping();
    }
    auto const deadline = Clock::now() + endDeadline;
    bool       held     = Bus::acquire();
    while(!held && Clock::now() < deadline) {
        Bus::turn();
        sensor.turn();
        housekeeping();
        held = Bus::acquire();
    }
    auto const alarm = Heater::stats();
    if(!held) { UC_LOG_W("ONEWIRE|the bus was still busy {} after the phase", endDeadline); }
    return {alarm, sensor.samples(), sensor.errors(), held};
}

std::string_view nameOf(CheckedBus::Part p) {
    switch(p) {
    case CheckedBus::Part::presence: return "presence";
    case CheckedBus::Part::write1:   return "write-1";
    case CheckedBus::Part::write0:   return "write-0";
    case CheckedBus::Part::read:     return "read";
    }
    return "?";
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "215_onewire_checked_slots: 1-Wire on GPIO{}, TIMER0 alarm 0 every {} working {}, phases of "
      "{}",
      Kvasir::Io::pinNumber(HW::Pin::onewire{}),
      Heater::period,
      Heater::work,
      phaseLength);
    Heater::start();

    auto const p      = probe();
    bool const sensor = p.presence == Presence::sensor;
    if(sensor) {
        UC_LOG_I("ONEWIRE|SENSOR|ROM {:#018x}", p.rom);
    } else if(p.presence == Presence::noPart) {
        UC_LOG_I("ONEWIRE|SENSOR|no presence: ROM {:#018x} is no MAX31820's|readings not judged",
                 p.rom);
    } else {
        UC_LOG_I("ONEWIRE|SENSOR|no presence: no pulse after the reset|readings not judged");
    }

    auto const a = runPhase<MaskedBus, MaskedSensor>();
    UC_LOG_I("ONEWIRE|A masked|alarm worst {} late|{} of {} firings over {}|readings {}|errors {}",
             a.alarm.worst,
             a.alarm.delayed,
             a.alarm.firings,
             Heater::delayedFrom,
             a.readings,
             a.errors);

    auto const b = runPhase<CheckedBus, CheckedSensor>();
    UC_LOG_I(
      "ONEWIRE|B checked|alarm worst {} late|{} of {} firings over {}|readings {}|errors "
      "{}|restarts {}",
      b.alarm.worst,
      b.alarm.delayed,
      b.alarm.firings,
      Heater::delayedFrom,
      b.readings,
      b.errors,
      CheckedBus::timingFaults());
    if(CheckedBus::timingFaults() != 0) {
        auto const last = CheckedBus::lastTimingFault();
        UC_LOG_I("ONEWIRE|B checked|last restart: a {} part took {}", nameOf(last.part), last.took);
    }

    judge(a.ended && b.ended, "each phase's last transaction ended");
    judgeLate(a.alarm.worst >= maskedAtLeast, "A masked", a.alarm.worst, ">=", maskedAtLeast);
    judgeLate(b.alarm.worst <= checkedAtMost,
              "B checked + gate",
              b.alarm.worst,
              "<=",
              checkedAtMost);
    if(sensor) {
        judge(a.readings > 0 && b.readings > 0, "readings in both phases");
        judge(b.errors == 0, "B checked: no failed transaction");
    } else {
        UC_LOG_I("ONEWIRE|SKIP|readings|no presence");
    }
    UC_LOG_I("ONEWIRE|DONE|ok={}|fail={}|{}",
             ok,
             fail,
             std::string_view{sensor ? "sensor" : "no presence"});

    // asm volatile: a side effect, or the loop may be assumed to end
    while(true) {
        housekeeping();
        asm volatile("" ::: "memory");
    }
}

template struct Kvasir::Startup::Start<Startup>;
