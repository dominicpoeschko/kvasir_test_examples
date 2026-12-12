// 119_log_level_floor: a log backend of its own that treats every level from warn up alike - a "black box"
// that sends every record to RTT and keeps a RAM copy of the warn, error and crit ones - and what declaring
// that with `kLevelFloor` buys: one backend instantiation for the three levels instead of three. Judges itself:
// one line per check, then FLOOR|DONE|ok=..|fail=..; then the black box replays what it kept, and those
// records arrive a second time with their own levels and timestamps.
//
// What it shows
//   - a second log backend next to the RTT one: `uc_log::ComBackend<Tag>` + `uc_log::LogClock<Tag>` for a tag of
//     the firmware's own, chosen for a scope with UC_LOG_SCOPE_BACKEND(Tag) - every UC_LOG_* in that scope goes
//     through it
//   - a level-aware backend: initTransfer<Level>() / write<Level>(span) / finalizeTransfer<Level>(), so the
//     black box can keep only warn and up; without the floor that is a Printer, a record frame and a set of
//     formatters per level (uc_log's LevelBoundBackend)
//   - `static constexpr uc_log::LogLevel kLevelFloor = uc_log::LogLevel::warn;` on the backend
//     (uc_log/detail/LevelBoundBackend.hpp canonicalLevel): warn, error and crit resolve to ONE backend type,
//     levels below it stay apart. The record's level travels in its format string, not in the backend: the
//     printer still shows each line with its own level - the replay proves it from the bytes alone.
//     -DEXAMPLE119_NO_FLOOR builds the same firmware without the floor (README: the size difference).
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <span>
#include <string_view>
#include <type_traits>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

// ---- the black box: a RAM copy of every record from warn up ------------------------------------------------
namespace { namespace BlackBox {
    constexpr std::size_t bytes      = 2048;
    constexpr std::size_t maxRecords = 32;

    std::array<std::byte, bytes> data{};
    std::array<std::size_t, maxRecords + 1>
                starts{};   // record i is data[starts[i], starts[i + 1])
    std::size_t records = 0;
    std::size_t used    = 0;
    bool        open    = false;
    bool        dropped = false;

    // [[maybe_unused]]: the backend's hooks only; the `release` variant logs nothing
    [[maybe_unused]] void begin() {
        open = records < maxRecords;
        if(open) { starts[records] = used; }
    }

    [[maybe_unused]] void append(std::span<std::byte const> s) {
        if(!open) { return; }
        if(s.size() > bytes - used) {   // the record does not fit: drop it whole
            open    = false;
            dropped = true;
            used    = starts[records];
            return;
        }
        for(auto const b : s) { data[used++] = b; }
    }

    [[maybe_unused]] void end() {
        if(!open) { return; }
        open = false;
        ++records;
        starts[records] = used;
    }

    std::span<std::byte const> record(std::size_t i) {
        return std::span{data}.subspan(starts[i], starts[i + 1] - starts[i]);
    }
}}   // namespace ::BlackBox

struct BlackBoxTag {};

namespace uc_log {
template<>
struct ComBackend<BlackBoxTag> {
#ifndef EXAMPLE119_NO_FLOOR
    // warn, error and crit are handled alike: one instantiation for the three
    static constexpr LogLevel kLevelFloor = LogLevel::warn;
#endif
    // The RTT backend, which ignores the level: every record goes there as well.
    using Rtt         = ResolveBackend<Tag::User, LogLevel::info>;
    using RecordGuard = typename Rtt::RecordGuard;

    template<LogLevel Level>
    static constexpr bool kept = Level >= LogLevel::warn;

    template<LogLevel Level>
    static void initTransfer() {
        Rtt::initTransfer();
        if constexpr(kept<Level>) { BlackBox::begin(); }
    }

    template<LogLevel Level>
    static void write(std::span<std::byte const> span) {
        Rtt::write(span);
        if constexpr(kept<Level>) { BlackBox::append(span); }
    }

    template<LogLevel Level>
    static void finalizeTransfer() {
        Rtt::finalizeTransfer();
        if constexpr(kept<Level>) { BlackBox::end(); }
    }
};

template<>
struct LogClock<BlackBoxTag> : public HW::LogClock {};
}   // namespace uc_log

namespace {
template<uc_log::LogLevel Level>
using Resolved = uc_log::ResolveBackend<BlackBoxTag, Level>;

using uc_log::LogLevel;

#ifndef EXAMPLE119_NO_FLOOR
static_assert(std::is_same_v<Resolved<LogLevel::warn>,
                             Resolved<LogLevel::error>>
                && std::is_same_v<Resolved<LogLevel::warn>,
                                  Resolved<LogLevel::crit>>,
              "from the floor up every level is one backend");
static_assert(!std::is_same_v<Resolved<LogLevel::info>,
                              Resolved<LogLevel::warn>>,
              "below the floor the levels stay apart");
#else
static_assert(!std::is_same_v<Resolved<LogLevel::warn>,
                              Resolved<LogLevel::crit>>);
#endif

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool good) { (good ? ok : fail) += 1; }

std::string_view verdict(bool good) {
    return good ? std::string_view{"ok"} : std::string_view{"MISMATCH"};
}

// The address of each level's write function: one function for warn..crit with the floor.
template<LogLevel Level>
std::uintptr_t writeOf() {
    return reinterpret_cast<std::uintptr_t>(&Resolved<Level>::write);
}
}   // namespace

// Everything logged in here goes through the black box backend.
namespace Monitored {
UC_LOG_SCOPE_BACKEND(BlackBoxTag);

namespace {
    void logEveryLevel(std::uint32_t round) {
        UC_LOG_D("round {}: debug, not kept", round);
        UC_LOG_I("round {}: info, not kept", round);
        UC_LOG_W("round {}: warn, kept", round);
        UC_LOG_E("round {}: error, kept", round);
        UC_LOG_C("round {}: crit, kept", round);
    }
}   // namespace
}   // namespace Monitored

int main() {
    HW::logBoardBanner();
#ifdef EXAMPLE119_NO_FLOOR
    UC_LOG_I("119_log_level_floor: a black-box log backend, WITHOUT kLevelFloor");
#else
    UC_LOG_I("119_log_level_floor: a black-box log backend with kLevelFloor = warn");
#endif

    auto const w = writeOf<LogLevel::warn>();
    auto const e = writeOf<LogLevel::error>();
    auto const c = writeOf<LogLevel::crit>();
    auto const i = writeOf<LogLevel::info>();
#ifdef EXAMPLE119_NO_FLOOR
    bool const shared = w != e && e != c && i != w;
#else
    bool const shared = w == e && e == c && i != w;
#endif
    judge(shared);
    UC_LOG_I("FLOOR|WRITE|info {:#x}|warn {:#x}|error {:#x}|crit {:#x}|{}",
             i,
             w,
             e,
             c,
             verdict(shared));

    constexpr std::uint32_t rounds = 3;
    for(std::uint32_t round = 1; round <= rounds; ++round) { Monitored::logEveryLevel(round); }

    // three kept records a round, none of the debug / info ones
    bool const kept = BlackBox::records == 3 * rounds && !BlackBox::dropped;
    judge(kept);
    UC_LOG_I("FLOOR|KEPT|{} records, {} B in the black box (warn, error, crit of {} rounds)|{}",
             BlackBox::records,
             BlackBox::used,
             rounds,
             verdict(kept));
    UC_LOG_I("FLOOR|DONE|ok={}|fail={}", ok, fail);

    // The replay: the kept records, byte for byte, into the RTT channel again. The printer decodes them a
    // second time - with the level each was logged at and the time it was logged.
    UC_LOG_I("FLOOR|REPLAY|the black box's {} records follow", BlackBox::records);
    using Rtt = uc_log::ComBackend<BlackBoxTag>::Rtt;
    for(std::size_t r = 0; r < BlackBox::records; ++r) {
        typename Rtt::RecordGuard const guard{};
        Rtt::initTransfer();
        Rtt::write(BlackBox::record(r));
        Rtt::finalizeTransfer();
    }
    UC_LOG_I("FLOOR|REPLAY|end");

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
