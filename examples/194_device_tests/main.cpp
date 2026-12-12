// 194_device_tests: on-device tests with Kvasir::Test - tests as types listed by hand, EXPECT / REQUIRE / SKIP, a run
// that goes on across a panic, a fault and a watchdog reset, perf with the DWT cycle counter (microseconds on the
// M0+), a test compiled for one chip only. Judged by the host tool (Kvasir_SDK/tools/kvasir_test.py) or by itself:
// TEST|DONE|pass=..|fail=..|skip=..|boots=..|seq=..
//
// What it shows
//   - KVASIR_TEST / KVASIR_TEST_WITH / KVASIR_PERF_TEST / KVASIR_TEST_SUITE / KVASIR_AFTER_RESET (kvasir/Test/Test.hpp):
//     a test is a type in KvasirTests::<Suite>, the image's list a Kvasir::Test::List
//   - KVASIR_EXPECT_* (goes on) and KVASIR_REQUIRE_* (ends the test), operands logged on failure; KVASIR_SKIP
//   - Kvasir::Test::Runner<Config, Tests>::run() (kvasir/Test/Runner.hpp): the run state in .noInit across the resets,
//     the panic / fault / watchdog tests judged at the next boot from the records and the reset kind
//   - Config: ChipWatchdog over the chip's watchdog, CoreCycles (DWT_CYCCNT where the core has it)
//   - Options::enabled: dwt.counts is reported SKIP on the RP2040 (its core has no cycle counter)
#include "Board.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/Check.hpp>
#include <kvasir/Runtime/FaultInject.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Test/Perf.hpp>
#include <kvasir/Test/Runner.hpp>
#include <kvasir/Util/Rollover.hpp>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

using Startup
  = Kvasir::Startup::Startup<HW::ClockSettings,
                             Clock,
                             HW::ComBackend,
                             Kvasir::Boot::ReportInMain,   // the runner reports the boot itself
                             FaultHandler,
                             StackProtector>;

namespace {
constexpr bool rp2040 = Kvasir::Chip::part == Kvasir::Chip::Part::rp2040;

// The watchdog of the watchdog test: not paused while the printer reads over SWD (pause_jtag would hold it).
struct TestWatchdogConfig {
    static constexpr auto clockSpeed   = HW::crystalSpeed;
    static constexpr auto overrunTime  = 500ms;
    static constexpr bool pauseOnDebug = false;
};

using TestWatchdog = Kvasir::Watchdog<TestWatchdogConfig>;
}   // namespace

// fed while an announced reset waits for the log printer (kvasir/Runtime/AnnouncedReset.hpp)
template<>
struct Kvasir::AnnouncedReset::WatchdogFor<Kvasir::Tag::User> {
    using type = ::TestWatchdog;
};

KVASIR_TEST(Rollover,
            Wraps) {
    Kvasir::Rollover<std::uint32_t, 24> const last{0xFF'FFFFU};
    KVASIR_REQUIRE_EQ((last + 1).value(), 0U);
    KVASIR_EXPECT_EQ((last + 1) - last, 1);   // the signed distance across the wrap
}

KVASIR_TEST(Timing,
            ClockAdvances) {
    auto const t0 = Clock::now();
    while(Clock::now() - t0 < 2ms) {}
    KVASIR_EXPECT_GE(Clock::now() - t0, 2ms);
    KVASIR_EXPECT_LT(Clock::now() - t0, 3ms);
}

KVASIR_TEST(Bench,
            HasMagnet) {
    KVASIR_SKIP("no AS5600 on a bare board");
}

// Must panic: the image's panic reaction (the default) records and reboots; the next boot judges the record.
KVASIR_TEST_WITH(Panic,
                 CheckFailed,
                 {.outcome = Kvasir::Test::Outcome::panic,
                  .cause   = Kvasir::Panic::Cause::checkFailed}) {
    KVASIR_CHECK_NE(Kvasir::Test::opaque(0), 0, "the test's own panic");
}

KVASIR_AFTER_RESET(Panic,
                   CheckFailed) {
    KVASIR_EXPECT_NE(evidence.pc, 0U);
}   // the record names a site

// Must fault: a load from an unmapped address; Fault::HandlerFor records it and panics "fault" (OnFault::Panic).
KVASIR_TEST_WITH(Fault,
                 BusLoad,
                 {.outcome = Kvasir::Test::Outcome::fault}) {
    Kvasir::Fault::Inject::busFaultLoad();
}

// Must be reset by the watchdog: the runner arms it (500 ms) and announces the reset to a listening printer.
KVASIR_TEST_WITH(Watchdog,
                 Fires,
                 {.outcome = Kvasir::Test::Outcome::watchdog}) {
    // opaque: the compiler cannot prove the loop endless (a body may not be noreturn, -Wmissing-noreturn)
    while(Kvasir::Test::opaque(true)) { asm volatile(""); }
}

KVASIR_PERF_TEST(Memcpy,
                 OneKib,
                 {.iterations = 64}) {
    static std::array<std::byte, 1024> a{};
    static std::array<std::byte, 1024> b{};
    while(perf.keepRunning()) {
        std::memcpy(b.data(), Kvasir::Test::opaque(a.data()), a.size());
        asm volatile("" : : "r"(b.data()) : "memory");
    }
}

KVASIR_TEST_WITH(Dwt,
                 Counts,
                 {.enabled = !rp2040}) {
#if KVASIR_CORE_HAS_CYCLE_COUNTER
    Kvasir::Core::Debug::enableCycleCounter();
    auto const c0 = Kvasir::Core::Debug::cycleCount();
    for(unsigned i = 0; i != 1000; ++i) { asm volatile("nop"); }
    KVASIR_EXPECT_GE(Kvasir::Core::Debug::cycleCount() - c0, 1000U);
#endif
}

struct TestConfig : Kvasir::Test::DefaultConfig {
    using Clock    = ::Clock;
    using Watchdog = Kvasir::Test::ChipWatchdog<TestWatchdog>;
    using Cycles   = Kvasir::Test::CoreCycles<::Clock>;
    using Startup  = ::Startup;   // StackProtector's turn while the runner idles
};

using Tests = Kvasir::Test::List<KvasirTests::Rollover::Wraps,
                                 KvasirTests::Timing::ClockAdvances,
                                 KvasirTests::Bench::HasMagnet,
                                 KvasirTests::Panic::CheckFailed,
                                 KvasirTests::Fault::BusLoad,
                                 KvasirTests::Watchdog::Fires,
                                 KvasirTests::Memcpy::OneKib,
                                 KvasirTests::Dwt::Counts>;

int main() {
    HW::logBoardBanner();
    Kvasir::Test::Runner<TestConfig, Tests>::run();
}

template struct Kvasir::Startup::Start<Startup>;
