// 132_log_fan_out: one log record to several backends at once (uc_log::FanOutBackend), with a sink that takes the
// record's level. The backend is this example's own (Backend.hpp, EXAMPLES_LOG_BACKEND_HEADER): a level-routing RTT
// backend, a black box that keeps warn and up, a level-blind counter. Judges itself: FAN|DONE|ok=..|fail=..
//
// What it shows
//   - FanOutBackend<Primary, Others...> as the firmware's log backend: every record produced once, every sink gets it
//   - levels: a sink with write<Level> / finalizeTransfer<Level> gets the record's level - the RTT backend routes
//     warn and up to a channel of its own (LevelSplitRouter), the black box keeps only those - while the level-blind
//     counter beside them gets every record (`levelAware` is on because one sink takes the level)
//   - losses stay with the primary: a burst overflows the RTT backend's 1 KiB info ring, the other sinks still get
//     every record, the "⚠ N log records lost" line goes to RTT alone (the counter does not count it), and the warn
//     ring, a ring of its own, loses nothing
//   - the Startup ISR contract handed on: the RTT backend's IsrPolicy::SingleLevel reaches Startup through the
//     fan-out, so every enabled interrupt must be at one level. -DEXAMPLE132_TWO_LEVELS adds a second alarm at
//     another priority, which Startup refuses (README: the message)
//   - duplex channels handed on: the RTT backend's channel "echo" is the fan-out's DuplexChannel<0> (the other sinks
//     have none); after the checks the loop echoes what a host sends on it, upper-cased
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <span>
#include <string_view>
#include <type_traits>

using namespace std::chrono_literals;

using Clock = HW::TimerClock;

static_assert(HW::ComBackend::levelAware,
              "the RTT backend and the black box take the level");
static_assert(HW::ComBackend::singleIsrPriorityLevel,
              "the RTT backend's SingleLevel contract, handed on");

// the primary's duplex channels are the fan-out's (FanOutBackend.hpp DuplexMember)
using Echo = HW::ComBackend::DuplexChannel<0>;
static_assert(HW::ComBackend::numDuplexChannels == 1,
              "the RTT backend's one duplex channel, handed on");
static_assert(std::is_same_v<Echo,
                             Fan::Rtt::DuplexChannel<0>>,
              "and it is the primary's own");
static_assert(Echo::name == std::string_view{"echo"});

namespace {
constexpr std::uint32_t isrRecords = 20;

std::uint32_t volatile isrLogged = 0;
}   // namespace

namespace Alarms {
void onTick();
#ifdef EXAMPLE132_TWO_LEVELS
void onOther();
#endif
}   // namespace Alarms

using TickAlarm = Kvasir::Timer::Alarm<Clock, 0, &Alarms::onTick>;
#ifdef EXAMPLE132_TWO_LEVELS
using OtherAlarm = Kvasir::Timer::Alarm<Clock, 1, &Alarms::onOther, 2>;   // the default is 3
#endif

namespace Alarms {
// IsrRecords info records from an interrupt, 5 ms apart
void onTick() {
    if(isrLogged < isrRecords) {
        isrLogged = isrLogged + 1;
        UC_LOG_I("FAN|ISR|{}", isrLogged);
        TickAlarm::arm(Clock::now() + 5ms);
    }
}
#ifdef EXAMPLE132_TWO_LEVELS
void onOther() {}
#endif
}   // namespace Alarms

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         HW::SystickClock,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
#ifdef EXAMPLE132_TWO_LEVELS
                                         OtherAlarm,
#endif
                                         TickAlarm>;

namespace {
using Rtt = Fan::Rtt;

// rings of the RTT backend (Backend.hpp)
constexpr std::size_t infoThread = 0;
constexpr std::size_t warnThread = 2;

std::uint32_t lost(std::size_t ring) { return Rtt::lossLedger.rings[ring].lost; }

std::uint32_t reported(std::size_t ring) { return Rtt::lossLedger.rings[ring].reported; }

std::uint32_t threadRecords() { return Fan::Counter::records[0]; }

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    (good ? ok : fail) += 1;
    UC_LOG_I("FAN|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

void waitFor(std::chrono::milliseconds d) {
    auto const until = Clock::now() + d;
    while(Clock::now() < until) {}
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    // the burst below is meant to lose against a reading printer
    (void)Kvasir::AnnouncedReset::waitForPrinter(3s);
    waitFor(200ms);

    // 1: four levels, seven records: every one counted, the four from warn up in the black box
    {
        auto const c0 = threadRecords();
        auto const w0 = Fan::WarnBox::records;
        UC_LOG_I("FAN|LEVEL|info 1");
        UC_LOG_I("FAN|LEVEL|info 2");
        UC_LOG_I("FAN|LEVEL|info 3");
        UC_LOG_W("FAN|LEVEL|warn 1");
        UC_LOG_W("FAN|LEVEL|warn 2");
        UC_LOG_E("FAN|LEVEL|error 1");
        UC_LOG_C("FAN|LEVEL|crit 1 (on purpose)");
        auto const counted = threadRecords() - c0;
        auto const kept    = Fan::WarnBox::records - w0;
        UC_LOG_I("FAN|LEVEL|counter {} records|black box {} records", counted, kept);
        judge(counted == 7, "1|the level-blind counter got all 7 records");
        judge(kept == 4, "1|the black box kept the 4 from warn up, none below");
    }

    // 2: records from an interrupt reach every sink as well
    TickAlarm::arm(Clock::now() + 5ms);
    waitFor(isrRecords * 5ms + 50ms);
    UC_LOG_I("FAN|ISR|counter {} interrupt records", Fan::Counter::records[1]);
    judge(Fan::Counter::records[1] == isrRecords, "2|every interrupt record counted");

    // 3: a burst the 1 KiB info ring cannot hold
    {
        constexpr std::uint32_t burst     = 300;
        auto const              lostInfo0 = lost(infoThread);
        auto const              lostWarn0 = lost(warnThread);
        auto const              c0        = threadRecords();
        for(std::uint32_t i = 0; i < burst; ++i) { UC_LOG_I("FAN|BURST|{} of {}", i + 1, burst); }
        auto const counted     = threadRecords() - c0;
        auto const lostInBurst = lost(infoThread) - lostInfo0;
        // a warn record now: its ring has nothing pending, so it is not held back for a lost line
        auto const w0 = Fan::WarnBox::records;
        UC_LOG_W("FAN|BURST|warn after the burst");
        auto const warnKept = Fan::WarnBox::records - w0;
        waitFor(
          100ms);   // the printer empties the info ring: the next record and its lost line fit
        // the next info record: the lost line goes in front of it, to the RTT backend alone
        auto const c1 = threadRecords();
        UC_LOG_I("FAN|BURST|done: counter {} of {}, RTT info ring lost {}",
                 counted,
                 burst,
                 lostInBurst);
        auto const counted1 = threadRecords() - c1;
        judge(counted == burst,
              "3|the counter got every burst record, the RTT backend's losses aside");
        // how many depends on the reader alone: 240 with none in the burst, none at all with one fast enough
        judge(lostInBurst < burst,
              "3|the RTT info ring (1 KiB) kept what a reader took of the burst");
        judge(warnKept == 1 && lost(warnThread) == lostWarn0,
              "3|the warn ring lost nothing, its record kept");
        judge(counted1 == 1,
              "3|the lost line went to the RTT backend alone (counter: 1 record, not 2)");
        judge(reported(infoThread) == lost(infoThread), "3|every RTT loss announced");
    }

    // 4: the duplex channel through the fan-out, uc -> host: the greeting fits the empty 256-byte up ring
    {
        constexpr std::string_view greeting
          = "132_log_fan_out: the fan-out's duplex channel 'echo' - send text, it comes back "
            "upper-cased\n";
        auto const rest = Echo::write(std::as_bytes(std::span{greeting}));
        judge(rest.empty(), "4|the greeting went out whole on the fan-out's duplex channel");
    }

    UC_LOG_I("FAN|DONE|ok={}|fail={}", ok, fail);
    HW::Every<Clock>          blink{500ms};
    std::array<std::byte, 64> in{};
    std::uint32_t             echoes = 0;
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        // host -> uc: whatever arrived, back upper-cased (one reader, one writer: the loop)
        if(auto const got = Echo::read(in); !got.empty()) {
            for(auto& b : got) {
                if(b >= std::byte{'a'} && b <= std::byte{'z'}) { b = b ^ std::byte{0x20}; }
            }
            auto const rest = Echo::write(got);
            echoes          = echoes + 1;
            UC_LOG_I("FAN|DUPLEX|{}|echoed {} of {} bytes|{}",
                     echoes,
                     got.size() - rest.size(),
                     got.size(),
                     std::string_view{reinterpret_cast<char const*>(got.data()), got.size()});
        }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
