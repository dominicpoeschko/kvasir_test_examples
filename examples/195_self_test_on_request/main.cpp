// 195_self_test_on_request: an application that carries its own self-test - Kvasir::Test::OnRequest<Config, Tests> in
// the Startup list runs the listed tests from the main loop when a host asks (kvasir_test.py run --no-flash), with the
// lines and the run state of a test image. The application itself blinks and beats as any other.
//
// What it shows
//   - Kvasir::Test::OnRequest (kvasir/Test/OnRequest.hpp): a Startup entry with a MainLoop turn (two loads while no
//     request is there), the tests of an application's factory self-test (every one Outcome::returns)
//   - a run on request against the running product: no flash, no reset, the LED keeps blinking between the requests
//   - the same tests could be listed in a test image too (Kvasir::Test::Runner): a test is only a type
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Test/OnRequest.hpp>
#include <kvasir/Util/Crc.hpp>
#include <span>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

KVASIR_TEST(SelfTest,
            ClockAdvances) {
    auto const t0 = Clock::now();
    while(Clock::now() - t0 < 1ms) {}
    KVASIR_EXPECT_GE(Clock::now() - t0, 1ms);
}

// The LED pin's input reads back what its output drives (the pad's input buffer is on) - after the input
// synchroniser's two clk_sys cycles of latency (SYSCFG PROC_IN_SYNC_BYPASS: RP2040 data sheet 2.21.2, RP2350 data
// sheet 12.15.2.3): read at once, the input still shows the old level (this test's first board run failed so).
namespace {
void settle() {
    for(unsigned i = 0; i != 8; ++i) { asm volatile("nop"); }
}
}   // namespace

KVASIR_TEST(SelfTest,
            LedReadsBack) {
    apply(set(HW::Pin::led{}));
    settle();
    KVASIR_EXPECT(get<0>(apply(read(HW::Pin::led{}))));
    apply(clear(HW::Pin::led{}));
    settle();
    KVASIR_EXPECT(!get<0>(apply(read(HW::Pin::led{}))));
}

// The CRC engine against zlib's check value of "123456789".
KVASIR_TEST(SelfTest,
            CrcCheckValue) {
    static constexpr std::array<char, 9> text{'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    KVASIR_EXPECT_EQ(Kvasir::Crc::Crc32::compute(std::as_bytes(std::span{text})), 0xCBF4'3926U);
}

struct SelfTestConfig : Kvasir::Test::DefaultConfig {
    using Clock = ::Clock;
};

using SelfTests = Kvasir::Test::List<KvasirTests::SelfTest::ClockAdvances,
                                     KvasirTests::SelfTest::LedReadsBack,
                                     KvasirTests::SelfTest::CrcCheckValue>;
using SelfTest  = Kvasir::Test::OnRequest<SelfTestConfig, SelfTests>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         SelfTest>;

int main() {
    HW::logBoardBanner();
    UC_LOG_I("SELFTEST|READY|tests={}", SelfTest::count);

    HW::Every<Clock> blink{500ms};
    HW::Every<Clock> heartbeat{5s};
    std::uint32_t    beats{};
    while(true) {
        Startup::run<Kvasir::Hook::MainLoop>();   // StackProtector, and the self-test's turn
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        if(heartbeat.due()) { UC_LOG_I("SELFTEST|HEARTBEAT|{}", ++beats); }
    }
}

template struct Kvasir::Startup::Start<Startup>;
