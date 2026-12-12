// 128_log_stress: a self-checking log stream for soak tests of uc_log, remote_fmt and the printer. Six producers -
// core 0's thread, three timer interrupts on core 0 at three priorities (they preempt each other), core 1's thread and
// a timer interrupt on core 1 - each write numbered records whose every value is a function of (producer, boot,
// number), covering every remote_fmt type (uc_log/stress/Records.hpp). The host checker
// (Kvasir_SDK/uc_log/tools/log_stress_check) regenerates each line's exact text from its numbers and proves, per
// producer, that every record arrived exactly once with the right text, or lies inside a loss the target announced.
//
// What it shows
//   - logging from both cores, from nested interrupts and from threads at once, with no lock: the multicore backend
//     gives each (core, context) its own RTT ring, IsrPolicy::MaskedRecord keeps nested ISRs' records whole
//   - LossPolicy::Counted under a flood: what does not fit is dropped whole and announced, never torn
//   - a request word the host pokes (`logStressRequest`): paced (the printer keeps up: no loss expected), flood (the
//     rings overflow all the time), quiet (every producer stops and the issued counts are logged)
#include "Board.hpp"
#include "Periodic.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <core/Barrier.hpp>
#include <cstdint>
#include <kvasir/Runtime/Panic.hpp>
#include <kvasir/StartUp/SecondaryCore.hpp>
#include <optional>
#include <span>
#include <tuple>
#include <uc_log/Runtime.hpp>
#include <uc_log/stress/Records.hpp>
#include <variant>

using namespace std::chrono_literals;
using namespace sc::literals;

#if defined(KVASIR_MULTICORE) && KVASIR_MULTICORE
    #define KVASIR_MULTICORE_ENABLED 1
#else
    #define KVASIR_MULTICORE_ENABLED 0
#endif

// TIMER0: one counter for the chip, readable from both cores (HWConfigCommon.hpp)
using Clock = HW::TimerClock;

namespace Stress {
void isrLow();
void isrMid();
void isrHigh();
void isrCore1();
}   // namespace Stress

// Three alarms on core 0 at three priorities (a lower number preempts a higher one).
using AlarmLow  = Kvasir::Timer::Alarm<Clock, 0, &Stress::isrLow, 3>;
using AlarmMid  = Kvasir::Timer::Alarm<Clock, 1, &Stress::isrMid, 2>;
using AlarmHigh = Kvasir::Timer::Alarm<Clock, 2, &Stress::isrHigh, 1>;

constexpr bool multicore = KVASIR_MULTICORE_ENABLED;

#if KVASIR_MULTICORE_ENABLED
// Core 1's interrupt: its own SysTick, every 50 us on the core clock. TIMER0 belongs to core 0's list, and the SIO FIFO
// is the launch handshake's channel (a FIFO handler on core 1 broke the launch). SysTick is per core; core 0 does not
// use its own here (the log clock is TIMER0).
struct Core1Tick {
    using Regs = Kvasir::Peripheral::SYSTICK::Registers<>;

    static constexpr std::uint32_t reload
      = static_cast<std::uint32_t>(HW::clockSpeedValue / 20'000) - 1U;

    static constexpr auto initStepPeripheryConfig
      = list(write(Regs::CSR::ENABLEValC::counter_is_disabled),
             write(Regs::CSR::CLKSOURCEValC::processor),
             write(Regs::RVR::reload, Kvasir::Register::value<reload>()),
             write(Regs::CVR::current, Kvasir::Register::value<0>()));

    static constexpr auto initStepInterruptConfig
      = list(Kvasir::Nvic::makeSetPriority<2>(Kvasir::Interrupt::systick),
             Kvasir::Nvic::makeClearPending(Kvasir::Interrupt::systick));

    static constexpr auto initStepPeripheryEnable
      = list(write(Regs::CSR::TICKINTValC::interrupt_enabled),
             write(Regs::CSR::ENABLEValC::counter_is_operating),
             Kvasir::Nvic::makeEnable(Kvasir::Interrupt::systick));

    using Isr
      = Kvasir::Nvic::Isr<&Stress::isrCore1, std::decay_t<decltype(Kvasir::Interrupt::systick)>>;
};

// 4 KiB: above core 1's static stack bound (<target>_stack.txt: up to ~3 KB in sanitize), so a fault leaves the live
// frames alone; half of the 8 KiB stack, the most the handler takes anyway (Fault::HandlerFor caps it at the middle)
using Core1FaultHandler
  = Kvasir::Fault::HandlerFor<Kvasir::Fault::Options{.reserveBytes = 4096, .cleanUp = false},
                              Kvasir::Startup::Core1StackTop>;

[[noreturn]] void core1Main();

using Core1 = Kvasir::Startup::SecondaryCore<&core1Main,
                                             Kvasir::Startup::LaunchTimeout<Clock, 2000>,
                                             Core1FaultHandler,
                                             Core1Tick>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         AlarmLow,
                                         AlarmMid,
                                         AlarmHigh,
                                         Core1>;
#else
// one core (the single-core variants): producers 4 and 5 issue nothing; the log clock is SysTick (HWConfigCommon)
using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::SystickClock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         AlarmLow,
                                         AlarmMid,
                                         AlarmHigh>;
#endif

// What the host asks for, poked with `kvasir_bench.py poke <build> <target> logStressRequest <n>`: a mode (0..2), or
// one of the ways a run ends (3..6), taken from the main loop while the producers run; 13..16 take ending N - 10 two
// seconds after the request is seen (a reboot with no debug access in it: the probe that poked is gone by then).
enum class Mode : std::uint32_t { paced = 0, flood = 1, quiet = 2, rateThread = 7, rateIsr = 8 };

enum class Ending : std::uint32_t {
    sysResetReq = 3,   // AIRCR.SYSRESETREQ, nobody told
    announced = 4,   // Kvasir::Bootrom::reboot(): the printer is told, then the boot ROM's watchdog reboot
    watchdog = 5,   // a watchdog reboot, nobody told
    panic = 6   // KVASIR_PANIC: its line waits for room, then the core halts on the panic's breakpoint
};

extern "C" {
extern std::uint32_t volatile logStressRequest;
extern std::uint32_t volatile logStressRate;
// gnu::used: the host writes it, nothing in the image does
[[gnu::used]] std::uint32_t volatile logStressRequest = 0;
// records per second for the throughput modes 7 (core 0's thread alone, the 16 KiB ring) and 8 (one timer interrupt
// alone, the 4 KiB ISR ring); 0 = 1000. Zero-initialised on purpose: in .bss it is a data symbol the host tools find
// (an initialised one sits in .data, which this image's linker script marks executable: "T", not an object)
[[gnu::used]] std::uint32_t volatile logStressRate = 0;
}

namespace {
// Request 9, the watchdog loop: while loopKey is this variant's ImageKey, every boot reboots through the watchdog
// again, loopLeft more times. The _alt has another key: flashing it ends the loop. Not initialised: survives the
// reset. In .noInitLowRam, right after uc_log's boot words: at the same address in every variant.
struct WatchdogLoop {
    std::uint32_t loopKey;
    std::uint32_t loopLeft;
};

// the variant: the _alt has its own key, so flashing it over the others (or them over it) ends a loop; a loop
// flashed over by the same variant runs out after its 200 boots
#ifdef LOG_STRESS_ALT
constexpr std::uint32_t imageKey = 0x1A17'1A17U;
#else
constexpr std::uint32_t imageKey = 0x10C0'0F01U;
#endif

[[gnu::section(".noInitLowRam.logStressLoop")]] WatchdogLoop volatile watchdogLoop;

// The boot number every record carries: uc_log's count of boots that logged (uc_log::bootsThatLogged()), read after
// this boot's first record - the count the printer says unread boots by.
std::uint32_t boot = 0;

// next sequence number per producer, written by that producer only
std::array<std::atomic<std::uint32_t>, uc_log::stress::numProducers> issued{};

std::atomic<bool> isrsRun{false};
// after a stop: each ring's producer writes one SYNC record, which carries that ring's last lost-record
std::atomic<std::uint32_t> syncRequest{0};
std::atomic<bool>          core1Run{false};
std::atomic<bool>          core1Idle{true};

Mode mode() {
    auto const m = logStressRequest;
    if(m == 7 || m == 8) { return static_cast<Mode>(m); }
    if(m == 23 || m == 33) { return Mode::flood; }
    return m <= 2 ? static_cast<Mode>(m)
                  : Mode::flood;   // an ending is taken in flood: the rings are full
}

std::chrono::microseconds ratePeriod() {
    auto const rate = logStressRate;
    return std::chrono::microseconds{
      std::max<std::uint32_t>(1, 1'000'000 / (rate == 0 ? 1000 : rate))};
}

// AIRCR (DDI0419E B3.2.6 / DDI0553B.y D1.2.3): VECTKEY 0x05FA, SYSRESETREQ bit 2. A warm reset of core 0 alone
// (RP2040 datasheet 2.4.2.9, RP2350 12.9) - the SDK never uses it; this test does on purpose (an unannounced reset as
// third-party code might do it). On the RP2350 the boot ROM then seeds both cores' RCP salts, and writing a salt that is
// still valid - core 1's, from its running boot - raises an RCP fault: NMI on both cores, core 0 in lockup (datasheet
// 3.6.3). Core 1 reset and released first leaves its salt invalid; a pause lets it get back into its pen before core 0
// restarts. On the RP2040 a core 1 still running from flash fetches through the SSI while the boot ROM reads boot2 over
// it in SPI mode (datasheet 2.8.1.2), which can hang the ROM or fill XIP cache lines with junk: parked first too.
[[noreturn]] void sysResetReq() {
#if KVASIR_MULTICORE_ENABLED
    Kvasir::Multicore::resetCore1();
    for(auto const until = Clock::now() + 1ms; Clock::now() < until;) {}
#endif
    Kvasir::Core::dsb();
    apply(Kvasir::SystemControl::SystemReset{});   // AIRCR = VECTKEY | SYSRESETREQ
    Kvasir::Core::dsb();
    while(true) {}
}

[[noreturn]] void plainSysResetReq() {
    Kvasir::Core::dsb();
    apply(Kvasir::SystemControl::SystemReset{});   // AIRCR = VECTKEY | SYSRESETREQ
    Kvasir::Core::dsb();
    while(true) {}
}

void takeEnding() {
    auto request = logStressRequest;
    // 23: SYSRESETREQ with nothing done to core 1 first; 33: the same two seconds later
    if(request == 23) { plainSysResetReq(); }
    if(request == 33) {
        static std::optional<Clock::time_point> plainDue{};
        if(!plainDue) { plainDue = Clock::now() + 2s; }
        if(Clock::now() >= *plainDue) { plainSysResetReq(); }
        return;
    }
    if(request >= 13 && request <= 16) {
        static std::optional<Clock::time_point> due{};
        if(!due) { due = Clock::now() + 2s; }
        if(Clock::now() < *due) { return; }
        request -= 10;
    }
    if(
      request
      == 9) {   // the watchdog loop (WatchdogLoop): 200 boots that each reboot at once, nobody told
        watchdogLoop.loopKey  = imageKey;
        watchdogLoop.loopLeft = 200;
        Kvasir::Rp::watchdogReboot();
    }
    if(request < 3 || request > 6) { return; }
    switch(static_cast<Ending>(request)) {
    case Ending::sysResetReq: sysResetReq();
    case Ending::announced:   Kvasir::Bootrom::reboot();
    case Ending::watchdog:    Kvasir::Rp::watchdogReboot();
    case Ending::panic:       KVASIR_PANIC("LS|PANIC|{}", boot);
    }
}

// The levels variant logs shape k at level k % 6 (Records.hpp levelOf); every other image logs at info.
#ifdef LOG_STRESS_LEVELS
    #define LS_LEVEL(shape) static_cast<::uc_log::LogLevel>(::uc_log::stress::levelOf(shape))
#else
    #define LS_LEVEL(shape) ::uc_log::LogLevel::info
#endif

// The record of shape s % numShapes, at its level (the split variant's ISR producers at warn: see emit()).
#define LS_EMIT_SWITCH(LOGMACRO)                                                              \
    switch(s % uc_log::stress::numShapes) {                                                   \
        UC_LOG_STRESS_SHAPES(LOGMACRO)                                                        \
        LOGMACRO(10,                                                                          \
                 "LS|{}|{}|{}|m|{}",                                                          \
                 p,                                                                           \
                 b,                                                                           \
                 s,                                                                           \
                 uc_log::metric<"value"_sc, "u"_sc, "ls"_sc>(uc_log::stress::metricValue(v))) \
    default: break;                                                                           \
    }

#define LS_AT_LEVEL(shape, fmt, ...)                              \
    case shape: UC_LOG(LS_LEVEL(shape), fmt, __VA_ARGS__); break;
#define LS_AT_WARN(shape, fmt, ...)                \
    case shape: UC_LOG_W(fmt, __VA_ARGS__); break;

// Records of producer 0 numbered a multiple of 37 come from here: a function with a long signature, whose name the
// printer takes from the catalog's abbreviated signature (the checker holds the function column to it).
namespace stress_deep {
    template<typename A, typename B, int N, typename... Rest>
    struct DeepSite {
        [[gnu::noinline]] static void emit(unsigned                      p,
                                           std::uint32_t                 b,
                                           std::uint32_t                 s,
                                           uc_log::stress::Values const& v) {
            LS_EMIT_SWITCH(LS_AT_LEVEL)
        }
    };

    using Deep
      = DeepSite<std::array<std::uint16_t, 7>,
                 std::tuple<int, char, std::array<std::uint8_t, 3>, std::optional<std::uint32_t>>,
                 42,
                 std::variant<std::uint32_t, float, std::array<std::int64_t, 2>>,
                 std::span<std::uint16_t const>>;
}   // namespace stress_deep

// One record of producer p: the next number, its shape from the number, its text from Records.hpp.
[[gnu::noinline]] void emit(unsigned p) {
    std::uint32_t const s = issued[p].load(std::memory_order_relaxed);
    issued[p].store(s + 1, std::memory_order_relaxed);
    std::uint32_t const b = boot;
    auto const          v = uc_log::stress::values(p, b, s);
    if(uc_log::stress::deepSite(p, s)) {
        stress_deep::Deep::emit(p, b, s, v);
        return;
    }
#ifdef LOG_STRESS_ISR_WARN
    // the split variant: the ISR producers at warn, routed to the backend's second logical channel
    if(p >= 1 && p <= 3) {
        LS_EMIT_SWITCH(LS_AT_WARN)
        return;
    }
#endif
    LS_EMIT_SWITCH(LS_AT_LEVEL)
}

template<typename Alarm>
void rearm(std::chrono::microseconds paced,
           std::chrono::microseconds flood,
           std::uint32_t             jitter) {
    if(!isrsRun.load(std::memory_order_relaxed)) { return; }
    auto const base = mode() == Mode::flood ? flood : paced;
    Alarm::armIn(base + std::chrono::microseconds{jitter % (base.count() / 2 + 1)});
}

void wait(std::chrono::microseconds d) {
    auto const t0 = Clock::now();
    while(Clock::now() - t0 < d) {}
}

// The thread producers: one record, then a pause in paced mode (none in flood mode).
void threadTurn(unsigned p) {
    emit(p);
    if(mode() == Mode::paced) {
        wait(std::chrono::microseconds{700 + (issued[p].load() % 7) * 100});
    }
}
}   // namespace

namespace Stress {
// periods in us: paced, flood. The three core 0 alarms do not divide each other: they preempt each other at every
// phase. Each fires one or two records.
void isrLow() {
    if((syncRequest.load(std::memory_order_relaxed) & 2U) != 0) {
        UC_LOG_I("LS|SYNC|1|{}", boot);
        syncRequest.fetch_and(~2U, std::memory_order_relaxed);
        return;
    }
    if(mode() == Mode::rateIsr) {
        emit(1);
        if(isrsRun.load(std::memory_order_relaxed)) { AlarmLow::armIn(ratePeriod()); }
        return;
    }
    if(mode() == Mode::rateThread) { return; }
    emit(1);
    rearm<AlarmLow>(2300us, 61us, issued[1].load(std::memory_order_relaxed) * 7919U);
}

void isrMid() {
    // the per-level backend gives each alarm level a ring of its own: each needs its own SYNC record
    if((syncRequest.load(std::memory_order_relaxed) & 16U) != 0) {
        UC_LOG_I("LS|SYNC|2|{}", boot);
        syncRequest.fetch_and(~16U, std::memory_order_relaxed);
        return;
    }
    if(mode() == Mode::rateIsr || mode() == Mode::rateThread) { return; }
    emit(2);
    if((issued[2].load(std::memory_order_relaxed) & 3U) == 0) { emit(2); }
    rearm<AlarmMid>(3100us, 89us, issued[2].load(std::memory_order_relaxed) * 104'729U);
}

void isrHigh() {
    if((syncRequest.load(std::memory_order_relaxed) & 32U) != 0) {
        UC_LOG_I("LS|SYNC|3|{}", boot);
        syncRequest.fetch_and(~32U, std::memory_order_relaxed);
        return;
    }
    if(mode() == Mode::rateIsr || mode() == Mode::rateThread) { return; }
    emit(3);
    rearm<AlarmHigh>(4100us, 113us, issued[3].load(std::memory_order_relaxed) * 1'299'709U);
}

#if KVASIR_MULTICORE_ENABLED
// every tick in flood mode, every 40th (2 ms) when paced
void isrCore1() {
    static std::uint32_t ticks = 0;
    ++ticks;
    if((syncRequest.load(std::memory_order_relaxed) & 8U) != 0) {
        UC_LOG_I("LS|SYNC|5|{}", boot);
        syncRequest.fetch_and(~8U, std::memory_order_relaxed);
        return;
    }
    if(!isrsRun.load(std::memory_order_relaxed)) { return; }
    if(mode() == Mode::rateIsr || mode() == Mode::rateThread) { return; }
    if(mode() == Mode::flood || ticks % 40 == 0) { emit(5); }
}
#else
void isrCore1() {}
#endif
}   // namespace Stress

#if KVASIR_MULTICORE_ENABLED
[[noreturn]] void core1Main() {
    while(true) {
        if(core1Run.load(std::memory_order_acquire) && mode() != Mode::rateIsr
           && mode() != Mode::rateThread)
        {
            core1Idle.store(false, std::memory_order_relaxed);
            threadTurn(4);
        } else {
            if((syncRequest.load(std::memory_order_relaxed) & 4U) != 0) {
                UC_LOG_I("LS|SYNC|4|{}", boot);
                syncRequest.fetch_and(~4U, std::memory_order_relaxed);
            }
            core1Idle.store(true, std::memory_order_release);
        }
    }
}
#endif

namespace {
void start() {
    isrsRun.store(true, std::memory_order_relaxed);
    core1Run.store(true, std::memory_order_release);
    AlarmLow::armIn(100us);
    AlarmMid::armIn(130us);
    AlarmHigh::armIn(170us);
}

// Every producer stops; then the issued counts, which the checker holds the received records against.
void stopAndReport() {
    isrsRun.store(false, std::memory_order_relaxed);
    core1Run.store(false, std::memory_order_release);
    auto const t0 = Clock::now();
    while(!core1Idle.load(std::memory_order_acquire) && Clock::now() - t0 < 100ms) {}
    wait(10ms);   // longer than any alarm period: every alarm has fired its last record
    // the rings drain first (the printer reads them): a SYNC record that finds its ring full is dropped, and the
    // ring's last losses would then be announced by nobody (the printer's ledger read says them, 2 s later)
    uc_log::drain();
    syncRequest.store(2U | 16U | 32U | (multicore ? 4U | 8U : 0U), std::memory_order_relaxed);
    AlarmLow::armIn(10us);
    AlarmMid::armIn(20us);
    AlarmHigh::armIn(30us);
    auto const t1 = Clock::now();
    while(syncRequest.load(std::memory_order_relaxed) != 0 && Clock::now() - t1 < 100ms) {}
    uc_log::drain();
    for(unsigned p = 0; p != uc_log::stress::numProducers; ++p) {
        UC_LOG_I("LS|TOTAL|{}|{}|{}", p, boot, issued[p].load(std::memory_order_relaxed));
    }
    UC_LOG_I("LS|QUIET|{}", boot);
}
}   // namespace

#ifdef LOG_STRESS_ALT
// 128_log_stress_alt: a few lines of its own in front, so every call site and string sits elsewhere and the catalog
// differs - the text of the stream does not
namespace {
[[gnu::noinline]] void altPreamble() {
    UC_LOG_I("LS-ALT|this image is 128_log_stress_alt|{}", boot);
    UC_LOG_D("LS-ALT|another line only this image has");
    UC_LOG_W("LS-ALT|and a third, {} and {}", 1U, 2U);
}
}   // namespace
#endif

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    boot = uc_log::bootsThatLogged();
    UC_LOG_I("LS|BOOT|{}|{} producers|{} shapes",
             boot,
             uc_log::stress::numProducers,
             uc_log::stress::numShapes);
    if(watchdogLoop.loopKey == imageKey && watchdogLoop.loopLeft != 0) {
        watchdogLoop.loopLeft = watchdogLoop.loopLeft - 1;
        UC_LOG_I("LSX|WDLOOP|{} left", watchdogLoop.loopLeft);
        uc_log::drain();
        Kvasir::Rp::watchdogReboot();
    }
    watchdogLoop.loopKey = 0;
#ifdef LOG_STRESS_ALT
    altPreamble();
#endif

    bool             running = false;
    HW::Every<Clock> second{1s, Clock::now() + 1s};
    while(true) {
        if(mode() == Mode::quiet) {
            if(running) {
                stopAndReport();
                running = false;
            }
        } else {
            if(!running) {
                start();
                running = true;
            }
            if(mode() == Mode::rateThread) {
                // exactly logStressRate records a second from core 0's thread, nothing else
                static auto next = Clock::now();
                if(Clock::now() >= next) {
                    emit(0);
                    next += ratePeriod();
                    if(Clock::now() > next + 100ms) {
                        next = Clock::now();
                    }   // a rate the core cannot make
                }
            } else if(mode() == Mode::rateIsr) {
                // the thread is quiet; the low alarm logs at the rate
            } else {
                threadTurn(0);
            }
            takeEnding();
        }
        if(second.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
