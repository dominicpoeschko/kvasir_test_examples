// 160_reaction_count: the Count reactions, each through its component's late hook (the table in
// kvasir/Port/Hooks.hpp). A health check that stops checking in is counted while the watchdog stays fed, a failed
// soft check is counted after its line (even in the sanitize variant, whose default would panic), and a corrupt image
// check pass is counted without a line - and the run goes on through all of it. One boot, judged on the board:
// COUNT|DONE|ok=..|fail=..
//
// What it shows
//   - Health::StarvationReaction = OnStarvation::Count: `starvations` grows, keepFeeding - the watchdog is fed
//     through the starvation, the check gets a fresh window and is counted again each time it runs out
//   - Check::SoftFailureReaction = OnSoftFailure::Count: KVASIR_SOFT_CHECK writes its error line, returns false, and
//     `failures` grows; no panic (the hook replaces the sanitize variant's default OnSoftFailure::Panic)
//   - ImageCheck::MismatchReaction = OnMismatch::Count: a flipped byte (KVASIR_IMAGE_CRC_TEST, debug and sanitize) is
//     a corrupt pass, `mismatches` grows, no line of its own, the next pass is clean
//   - none of it is a fatal path: the image's fatal start counts, and stays at 0
#include "Board.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Health/Health.hpp>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/Check.hpp>
#include <kvasir/Runtime/ImageCheck.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace IC = Kvasir::ImageCheck;

namespace {
// whether main checks in this turn
bool volatile beating = true;

// a fatal start would run on every fatal path: none happens here
std::uint32_t volatile fatalStarts = 0;

struct CountingFatalStart {
    static void operator()() { fatalStarts = fatalStarts + 1; }
};
}   // namespace

template<>
struct Kvasir::Panic::FatalStartReaction<Kvasir::Tag::User> {
    using type = CountingFatalStart;
};

template<>
struct Kvasir::Health::StarvationReaction<Kvasir::Tag::User> {
    using type = Kvasir::Health::OnStarvation::Count;
};

template<>
struct Kvasir::Check::SoftFailureReaction<Kvasir::Tag::User> {
    using type = Kvasir::Check::OnSoftFailure::Count;
};

template<>
struct Kvasir::ImageCheck::MismatchReaction<Kvasir::Tag::User> {
    using type = Kvasir::ImageCheck::OnMismatch::Count;
};

struct LoopHealth {
    static constexpr std::string_view name        = "loop";
    static constexpr auto             maxInterval = 100ms;
};

// the main loop's check, beating while `beating` says so
struct Loop {
    static void turn() {
        if(beating) { Kvasir::Health::checkIn<LoopHealth>(); }
    }

    using Extends = brigand::list<Kvasir::Startup::Extend<Kvasir::Hook::MainLoop, &turn>,
                                  Kvasir::Health::Check<LoopHealth>>;
};

struct WatchdogConfig {
    static constexpr auto clockSpeed   = HW::crystalSpeed;
    static constexpr auto overrunTime  = std::chrono::milliseconds{500};
    static constexpr bool pauseOnDebug = false;   // the printer reads over SWD all the time
    static constexpr bool gatedFeed    = true;
};

using Watchdog = Kvasir::Watchdog<WatchdogConfig>;

// fed while an announced reset waits for the log printer (kvasir/Runtime/AnnouncedReset.hpp)
template<>
struct Kvasir::AnnouncedReset::WatchdogFor<Kvasir::Tag::User> {
    using type = ::Watchdog;
};

using ImageCheck = IC::Checker<IC::Software<>, IC::EveryTurn<1024>>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Loop>;

struct HealthConfig {
    static constexpr auto period = 10ms;
};

using Health = Kvasir::Health::Supervisor<Startup, Watchdog, Clock, HealthConfig>;

namespace {
std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("COUNT|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

void runFor(std::chrono::milliseconds d) {
    auto const until = Clock::now() + d;
    while(Clock::now() < until) {
        Startup::run<Kvasir::Hook::MainLoop>();
        Health::service();
    }
}

// a value the compiler cannot see through
std::uint32_t volatile depth = 9;
}   // namespace

int main() {
    Health::holdOff();   // a watchdog the last run left armed waits for the supervisor's first turn
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();

    // 1. a healthy second, then the check falls silent for 450 ms: counted, fed through it
    runFor(1s);
    judge(Kvasir::Health::OnStarvation::Count::starvations == 0U,
          "healthy second: nothing counted");
    beating = false;
    runFor(450ms);
    beating                     = true;
    std::uint32_t const starved = Kvasir::Health::OnStarvation::Count::starvations;
    UC_LOG_I("COUNT|HEALTH|starvations={}", starved);
    runFor(1s);   // well past the watchdog's 500 ms: it was fed
    judge(starved >= 3U && starved <= 4U
            && Kvasir::Health::OnStarvation::Count::starvations == starved,
          "silent 450 ms: counted once per 100 ms window, the watchdog fed, then healthy again");

    // 2. two failed soft checks: false, counted, no panic (also in sanitize)
    bool const first  = KVASIR_SOFT_CHECK(depth < 8U, "depth {} over 8", depth);
    bool const second = KVASIR_SOFT_CHECK(depth < 4U);
    bool const passes = KVASIR_SOFT_CHECK(depth < 16U);
    UC_LOG_I("COUNT|SOFT|failures={}", Kvasir::Check::OnSoftFailure::Count::failures);
    judge(!first && !second && passes && Kvasir::Check::OnSoftFailure::Count::failures == 2U,
          "two failed soft checks: false, counted, the run goes on");

    // 3. one corrupt image check pass: counted, no line, the next pass clean
#if defined(KVASIR_IMAGE_CRC_TEST) && KVASIR_IMAGE_CRC_TEST
    auto const& d = ImageCheck::descriptor();
    judge(ImageCheck::runPass() == IC::Result::ok, "image check: a clean pass");
    IC::Test::corruptNextPass(d.segments[0].address + d.segments[0].length / 2);
    auto const corrupt = ImageCheck::runPass();
    UC_LOG_I("COUNT|IMAGE|mismatches={}", IC::OnMismatch::Count::mismatches);
    judge(corrupt == IC::Result::corrupt && IC::OnMismatch::Count::mismatches == 1U,
          "a flipped byte: a corrupt pass, counted");
    judge(ImageCheck::runPass() == IC::Result::ok && IC::OnMismatch::Count::mismatches == 1U,
          "the next pass is clean, the count stays");
#else
    UC_LOG_I("COUNT|SKIP|image check: built without KVASIR_IMAGE_CRC_TEST");
#endif

    judge(fatalStarts == 0U, "no fatal path started");
    while(true) {
        UC_LOG_I("COUNT|DONE|ok={}|fail={}", ok, fail);
        runFor(2s);
        StackProtector::turn();
    }
}

template struct Kvasir::Startup::Start<Startup>;
