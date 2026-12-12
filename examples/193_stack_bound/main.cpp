// 193_stack_bound: the static worst-case stack bound of the image next to the high water measured on the board. The
// bound is computed after the link (Kvasir_SDK cmake/tools/stack_bound.py, every image's post-link: <target>_stack.txt
// and _stack.json), so the firmware cannot know it: it logs what it measured, `kvasir_bench.py stack` puts the two
// side by side.
//
// What it shows
//   - a path the normal run never takes counts in the bound: `request` 1 runs a deep call chain (deepPath -> mid ->
//     leaf, 256 + 512 B of locals), 2 the same chain through a function pointer, which this example's notes.txt
//     resolves (`calls`); without the note the bound would be a LOWER BOUND with that call named
//   - interrupts nest by priority level: alarm 0 at level 1 (a 1 KiB frame) preempts alarm 1 at level 2, which spins
//     300 us; the bound sums the deepest handler per level (the level table Startup leaves in .kvasir.isr_levels)
//   - STACK_BOUND_CHECK: the bound over MIN_STACK_SIZE would fail this image's link (README: how to see it fail)
//   - the bench's `stack`: "static bound N B (this ELF), measured M B"
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Runtime/StackUsage.hpp>
#include <kvasir/StartUp/StartUp.hpp>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;
using Timer = HW::TimerClock;

namespace Isrs {
void onBig();
void onSmall();
}   // namespace Isrs

// alarm 0 at NVIC level 1 preempts alarm 1 at level 2 (0 is the highest; SysTick stays at 0)
using BigAlarm   = Kvasir::Timer::Alarm<Timer, 0, &Isrs::onBig, 1>;
using SmallAlarm = Kvasir::Timer::Alarm<Timer, 1, &Isrs::onSmall, 2>;
using Stack      = Kvasir::StackHighWater<>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         Timer,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         Stack,
                                         BigAlarm,
                                         SmallAlarm>;

namespace {
// `kvasir_bench.py poke <tree> <target> request 1` (or 2): the loop takes the deep path once and clears it
std::uint32_t volatile request;

std::atomic<std::uint32_t> bigCount{0};
std::atomic<std::uint32_t> smallCount{0};
std::atomic<std::uint32_t> nested{0};
std::atomic<bool>          inSmall{false};

[[gnu::noinline]] std::uint32_t leaf(std::uint32_t x) {
    std::array<std::byte volatile, 512> b{};
    b[x % b.size()]   = std::byte{static_cast<unsigned char>(x)};
    std::byte const v = b[7];
    return std::to_integer<std::uint32_t>(v);
}

[[gnu::noinline]] std::uint32_t mid(std::uint32_t x) {
    std::array<std::byte volatile, 256> b{};
    b[x % b.size()]   = std::byte{static_cast<unsigned char>(x)};
    std::byte const v = b[1];
    return leaf(x) + std::to_integer<std::uint32_t>(v);
}

[[gnu::noinline]] std::uint32_t deepPath(std::uint32_t x) { return mid(x) + 1U; }

// the same chain through a pointer: notes.txt names its target (`calls`)
std::uint32_t (*volatile viaPointer)(std::uint32_t) = &deepPath;
}   // namespace

namespace Isrs {
void onBig() {
    std::array<std::byte volatile, 1024> b{};
    auto const                           n = bigCount.fetch_add(1, std::memory_order_relaxed);
    b[n % b.size()]                        = std::byte{1};
    if(inSmall.load(std::memory_order_relaxed)) { nested.fetch_add(1, std::memory_order_relaxed); }
    BigAlarm::armIn(10ms);
}

void onSmall() {
    inSmall.store(true, std::memory_order_relaxed);
    auto const t0 = Timer::now();
    while(Timer::now() - t0 < 300us) {}   // long enough for alarm 0 to come in on top
    inSmall.store(false, std::memory_order_relaxed);
    smallCount.fetch_add(1, std::memory_order_relaxed);
    SmallAlarm::armIn(7ms);
}
}   // namespace Isrs

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "STACK|BOOT|stack {} B|static bound: <target>_stack.txt next to the ELF, kvasir_bench.py "
      "stack",
      Stack::size());
    BigAlarm::armIn(10ms);
    SmallAlarm::armIn(7ms);
    HW::Every<Clock> second{1s};
    while(true) {
        Startup::run<Kvasir::Hook::MainLoop>();
        if(auto const r = request; r != 0) {
            request           = 0;
            auto const t      = static_cast<std::uint32_t>(Clock::now().time_since_epoch().count());
            auto const result = r == 2 ? viaPointer(t) : deepPath(t);
            UC_LOG_I("STACK|DEEP|request {}|{}", r, result);
        }
        if(second.due() && Stack::passes() != 0) {
            UC_LOG_I("STACK|USED|{}|big {}|small {}|nested {}",
                     Stack::size() - Stack::free(),
                     bigCount.load(std::memory_order_relaxed),
                     smallCount.load(std::memory_order_relaxed),
                     nested.load(std::memory_order_relaxed));
        }
    }
}

template struct Kvasir::Startup::Start<Startup>;
