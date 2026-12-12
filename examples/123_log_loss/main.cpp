// 123_log_loss: log lines the target drops become visible. A burst far larger than the RTT ring, from the thread and
// from a timer interrupt, with every tenth line long enough to be written in pieces; the backend
// (uc_log::LossPolicy::Counted<>, common/HWConfigCommon.hpp) drops whole records, counts them per ring and says so
// in the log. Then a panic through a full ring, whose own line still arrives because Kvasir::Panic::beginFatal()
// makes it wait for room. A tour across boots: each boot runs the next step.
//
// What it shows
//   - "⚠ N log records lost on this channel" in front of the next line that fits, on the channel that lost them
//   - a record is dropped whole: never a frame with a hole, so the printer reports no resync or corrupted data
//   - the ledger (`::lossLedger`, what the printer reads too) read back by the firmware itself
//   - Kvasir::Panic::beginFatal() (KVASIR_PANIC calls it): from there on a line waits for room while the printer
//     reads, so the panic's line arrives through a full ring
//   - what a log line costs with the counting backend, in cycles
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <core/Barrier.hpp>
#include <cstdint>
#include <kvasir/Runtime/Check.hpp>
#include <kvasir/Runtime/FaultInject.hpp>
#include <kvasir/Runtime/Panic.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;
using Timer = HW::TimerClock;

namespace Bursts { void onAlarm(); }   // namespace Bursts

using IsrAlarm = Kvasir::Timer::Alarm<Timer, 0, &Bursts::onAlarm>;

// the halt, by name (the default end reboots): a panic stops on its breakpoint for `kvasir_bench.py crash`
template<>
struct Kvasir::Panic::PanicReaction<Kvasir::Tag::User> {
    using type = Kvasir::Panic::OnPanic::Halt;
};

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         Timer,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         IsrAlarm>;

namespace {
// The thread ring and the ISR ring are 16 KiB each; a line here is 10-13 bytes on the wire, a long one ~60.
constexpr std::uint32_t threadBurst = 3000;
constexpr std::uint32_t isrBurst    = 2000;
constexpr std::uint32_t costLines   = 200;

// 52 characters: with the frame around it more than the 32 staging bytes, so the record is several writes
constexpr std::string_view longText{"a line long enough to be written in more than 1 piece"};

// The tour, in .noInit: a debugger or watchdog reset keeps it, a power cycle starts it again.
struct Tour {
    static constexpr std::uint32_t magicValue = 0x1055'7012U;
    std::uint32_t                  magic;
    std::uint32_t                  boots;
};

[[gnu::section(".noInit")]] Tour volatile tour;

// After the burst, one fatal path per boot, each through a full ring: its own crit line must arrive
// (Panic::beginFatal() at every SDK fatal site; tools/check_fatal_sites.py checks the sites that log directly)
enum class Step : std::uint32_t { burst, panic, check, fault, irq };
constexpr std::uint32_t steps = 5;

std::string_view nameOf(Step s) {
    switch(s) {
    case Step::burst: return "burst";
    case Step::panic: return "panic";
    case Step::check: return "KVASIR_CHECK";
    case Step::fault: return "fault";
    case Step::irq:   return "unhandled interrupt";
    }
    return "?";
}

// RP2350 IRQ 46 is SPAREIRQ_IRQ_0 (RP2350 datasheet 3.2, Table 95); RP2040 IRQs 26..31 are tied to zero and only an
// ISPR write pends them (RP2040 datasheet 2.3.2). The image installs no handler: Startup's default one panics.
constexpr bool          m33      = Kvasir::Chip::part != Kvasir::Chip::Part::rp2040;
constexpr std::uint32_t spareIrq = m33 ? 46U : 26U;

[[noreturn]] void unhandledInterrupt() {
    // NVIC_ISER / NVIC_ISPR (DDI0419E B3.4.3 / B3.4.5, DDI0553B.y D1.2.171 / D1.2.174)
    using Nvic = Kvasir::Peripheral::NVIC::Registers<>;
    // write-one-to-set fields: each one store, no read
    apply(set(Nvic::ISER<spareIrq / 32U>::SETENA<spareIrq % 32U>::setena));
    apply(set(Nvic::ISPR<spareIrq / 32U>::SETPEND<spareIrq % 32U>::setpend));
    Kvasir::Core::dsb();
    Kvasir::Core::isb();
    while(true) {}
}

std::uint32_t volatile checkedValue = 7;

// The ISR side: one alarm writes its burst, a second one (armed by the first) a line after the printer drained.
std::atomic<std::uint32_t> isrPhase{0};

using Ledger = decltype(HW::ComBackend::lossLedger);

std::uint32_t lost(std::size_t ring) { return HW::ComBackend::lossLedger.rings[ring].lost; }

std::uint32_t reported(std::size_t ring) { return HW::ComBackend::lossLedger.rings[ring].reported; }

void waitFor(std::chrono::milliseconds d) {
    auto const t0 = Clock::now();
    while(Clock::now() - t0 < d) {}
}

void burst() {
    for(std::uint32_t i = 0; i != threadBurst; ++i) {
        if(i % 10 == 9) {
            UC_LOG_I("LOSS|BURST|{}|{}", i, longText);
        } else {
            UC_LOG_I("LOSS|BURST|{}", i);
        }
    }
    IsrAlarm::armIn(1ms);
    waitFor(2000ms);   // the printer drains both rings
    UC_LOG_I("LOSS|AFTER|thread burst {} lines, isr burst {} lines", threadBurst, isrBurst);
    // the line above was preceded by the thread ring's lost-record: everything lost is reported now
    UC_LOG_I("LOSS|LEDGER|thread lost={} reported={}|isr lost={} reported={}|no ring lost={}",
             lost(0),
             reported(0),
             lost(1),
             reported(1),
             lost(Ledger::noRing));

    // the cost of a line on a drained ring (Clock counts core cycles)
    auto const t0 = Clock::now();
    for(std::uint32_t i = 0; i != costLines; ++i) { UC_LOG_I("LOSS|COST|{}", i); }
    auto const cycles = (Clock::now() - t0).count();
    UC_LOG_I("LOSS|CYCLES|{} lines|{} cycles a line", costLines, cycles / costLines);
    UC_LOG_I("LOSS|DONE|burst={}|isr={}", threadBurst, isrBurst);
}

void fill() {
    // long lines: faster than the printer reads (~60 bytes a line, several MB/s), so the ring is full at the end
    for(std::uint32_t i = 0; i != threadBurst; ++i) { UC_LOG_I("LOSS|FILL|{}|{}", i, longText); }
}
}   // namespace

namespace Bursts {
void onAlarm() {
    if(isrPhase.fetch_add(1, std::memory_order_relaxed) == 0) {
        for(std::uint32_t i = 0; i != isrBurst; ++i) { UC_LOG_I("LOSS|ISRBURST|{}", i); }
        IsrAlarm::armIn(1500ms);
    } else {
        // the first line on the ISR ring after the burst: its lost-record comes in front of it
        UC_LOG_I("LOSS|ISRAFTER|{} lines", isrBurst);
    }
}
}   // namespace Bursts

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();

    if(tour.magic != Tour::magicValue) {
        tour.magic = Tour::magicValue;
        tour.boots = 0;
    }
    auto const step = static_cast<Step>(tour.boots % steps);
    tour.boots      = tour.boots + 1;
    UC_LOG_I("LOSS|STEP|{}|{}", static_cast<std::uint32_t>(step), nameOf(step));

    // the panic step halts on a breakpoint, which needs halting debug on: on the RP2350 the printer's own reset
    // clears it until its session is back (112_late_boot_lines)
    if(step != Step::burst) { waitFor(300ms); }

    switch(step) {
    case Step::burst: burst(); break;
    case Step::panic:
        fill();
        // beginFatal() first: this line waits for room while the printer reads, and halts on bkpt 5
        KVASIR_PANIC("LOSS|PANIC|the last line, after {} fill lines", threadBurst);
    case Step::check:
        fill();
        KVASIR_CHECK_EQ(checkedValue, 8U, "LOSS|CHECKFAIL|after {} fill lines", threadBurst);
        break;
    case Step::fault:
        fill();
        // a read of an address nothing answers (the chip's Port::UnmappedAddress): a bus fault, precise on the M33, a
        // HardFault on the M0+
        Kvasir::Fault::Inject::busFaultLoad();
        break;
    case Step::irq: fill(); unhandledInterrupt();
    }

    HW::Every<Clock> second{1s, Clock::now() + 1s};
    while(true) {
        if(second.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
