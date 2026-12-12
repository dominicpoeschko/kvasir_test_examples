// 154_recovery_kit: the SDK's recovery primitives, driven with made-up time points so every run logs the same -
// Kvasir::Backoff (a doubling pause), Kvasir::LinkTracker / FailureStreak (a part's link from failures in a row),
// Kvasir::FaultLog (an enum of faults, a log limiter and a count per kind), KVASIR_LOG_LIMITED (Log/LogLimited.hpp),
// Kvasir::Result + discard, and Bus::Outcome's values. Judges itself: RECOVERY|DONE|ok=..|fail=..
//
// What it shows
//   - Backoff<Clock, Cfg>: 100, 200, 400, 800, 800 ms after five failures (ceiling 800 ms), due only once its pause is
//     over, back to the first pause after a success
//   - LinkTracker<3>: starting -> answering (bring-up 1) -> still answering after two failures -> absent after the
//     third -> answering again (bring-up 2); FailureStreak<3>::justAbsent() true exactly once per streak
//   - FaultLog<Clock, Fault, {}, 2>: one kind noted 1000 times in 4 s; the count says 1000, the limiter lets a line through
//     at 0, 1 and 3 s and each later one ends in "(+N not logged)" for those dropped before it
//   - Result<T, E>: a value or the reason, and Kvasir::discard() for a result dropped on purpose
//   - Bus::Outcome: failed 0, nack 1, ok 2, the order every bus result enum had
#include "Board.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Devices/BusTypes.hpp>
#include <kvasir/Log/FaultLog.hpp>
#include <kvasir/Log/LogLimited.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Backoff.hpp>
#include <kvasir/Util/Link.hpp>
#include <kvasir/Util/Result.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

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
    UC_LOG_I("RECOVERY|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

/// Made-up time: the example must log the same on every run and every board.
Clock::time_point at(std::chrono::milliseconds t) {
    return Clock::time_point{} + std::chrono::duration_cast<Clock::duration>(t);
}

std::uint32_t ms(Clock::duration d) {
    return static_cast<std::uint32_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(d).count());
}

struct ShortBackoff {
    static constexpr std::chrono::milliseconds first{100};
    static constexpr std::chrono::milliseconds longest{800};
};

void backoff() {
    Kvasir::Backoff<Clock, ShortBackoff> b{};
    bool                                 schedule = true;
    constexpr std::uint32_t              want[]   = {100, 200, 400, 800, 800};
    auto                                 now      = at(0ms);
    for(auto const w : want) {
        b.failed(now);
        auto const wait = ms(b.next - now);
        UC_LOG_I("RECOVERY|backoff: failure {}, next try in {} ms", b.failures, wait);
        schedule = schedule && wait == w && !b.due(now) && b.due(b.next);
        now      = b.next;
    }
    judge(schedule, "backoff doubles up to its ceiling, due once the pause is over");
    b.succeeded();
    judge(b.failures == 0 && !b.due(now) && ms(b.pause) == 100, "a success starts it over");
}

std::string_view name(Kvasir::Link l) {
    switch(l) {
    case Kvasir::Link::starting:  return "starting";
    case Kvasir::Link::answering: return "answering";
    case Kvasir::Link::absent:    return "absent";
    case Kvasir::Link::offline:   return "offline";
    }
    return "?";
}

void link() {
    Kvasir::LinkTracker<3> t{};
    bool                   good = t.link() == Kvasir::Link::starting;
    t.up();
    good = good && t.link() == Kvasir::Link::answering && t.bringUps() == 1;
    t.failed();
    t.failed();
    good = good && t.link() == Kvasir::Link::answering && t.failures() == 2;
    t.failed();
    UC_LOG_I("RECOVERY|link: after 3 failures {}, bring-ups {}", name(t.link()), t.bringUps());
    good = good && t.link() == Kvasir::Link::absent;
    t.up();
    UC_LOG_I("RECOVERY|link: after a success {}, bring-ups {}", name(t.link()), t.bringUps());
    judge(good && t.link() == Kvasir::Link::answering && t.bringUps() == 2 && t.failures() == 0,
          "LinkTracker<3>: answering until the third failure, a bring-up counted per return");

    Kvasir::FailureStreak<3> s{};
    std::uint32_t            once = 0;
    for(int i = 0; i != 6; ++i) {
        s.failed();
        if(s.justAbsent()) { ++once; }
    }
    judge(once == 1 && s.absent() && s.link(false) == Kvasir::Link::absent
            && s.link(true) == Kvasir::Link::answering,
          "FailureStreak<3>: justAbsent once per streak");
}

enum class Fault : std::uint8_t { timeout, overrun };

void faults() {
    Kvasir::FaultLog<Clock, Fault, Kvasir::RateLimiterConfig{}, 2> log{};
    std::uint32_t                                                  logged = 0;
    for(std::uint32_t i = 0; i != 1000; ++i) {
        auto const d
          = log.note(Fault::timeout, at(std::chrono::milliseconds{4 * i}), std::uint8_t{0x48});
        if(d) { ++logged; }
        KVASIR_LOG_LIMITED(d,
                           UC_LOG_W,
                           "RECOVERY|fault: timeout at {:#04x}, occurrence {}",
                           0x48,
                           i + 1);
    }
    UC_LOG_I("RECOVERY|fault: timeout counted {}, overrun counted {}, lines logged {}",
             log.count(Fault::timeout),
             log.count(Fault::overrun),
             logged);
    // without logging the limiter is empty (LogRateLimiter) and every decision says "allowed"; nothing is printed
    bool const limited = !Kvasir::logLimitersKept || (logged != 0 && logged < 20);
    judge(log.count(Fault::timeout) == 1000 && log.count(Fault::overrun) == 0 && limited,
          "FaultLog: every occurrence counted, a handful logged");
}

enum class Error : std::uint8_t { busy, absent };

Kvasir::Result<std::uint16_t,
               Error>
measure(bool answers) {
    if(!answers) { return std::unexpected{Error::absent}; }
    return std::uint16_t{1234};
}

void result() {
    auto const good = measure(true);
    auto const bad  = measure(false);
    Kvasir::discard(measure(false));   // dropped on purpose: a later attempt reports it
    judge(good && *good == 1234 && !bad && bad.error() == Error::absent,
          "Result: a value or the reason");

    using O = Kvasir::Bus::Outcome;
    judge(static_cast<std::uint8_t>(O::failed) == 0 && static_cast<std::uint8_t>(O::nack) == 1
            && static_cast<std::uint8_t>(O::ok) == 2,
          "Bus::Outcome: failed 0, nack 1, ok 2");
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I(
      "154_recovery_kit: Backoff, LinkTracker, FailureStreak, FaultLog, LogLimited, Result, "
      "Bus::Outcome");
    backoff();
    link();
    faults();
    result();
    UC_LOG_I("RECOVERY|DONE|ok={}|fail={}", ok, fail);

    while(true) { Startup::run<Kvasir::Hook::MainLoop>(); }
}

template struct Kvasir::Startup::Start<Startup>;
