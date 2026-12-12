// 108_runtime_cost: what the operations every firmware leans on cost in processor cycles -
// the C library's memory functions, std::atomic, division, floating point, the clock, a
// periodic timer, a byte queue and a log line.
//
// What it shows
//   - a cycle count without a debugger or a timer of its own: the SysTick clock ticks at the
//     processor clock, so Clock::now() around a loop is that loop in cycles, on the Cortex-M0+
//     as on the Cortex-M33
//   - the fastest of five runs, each of some hundred calls: an interrupt or a cold XIP cache
//     line makes a run slower, never faster, so the minimum is the cost of the code itself
//   - a matching loop without the operation is taken off (the same volatile reads and the same
//     store), so a line is the operation alone; one that the core does inline comes out near 0
//   - which of these are library calls on which core: every atomic load and store on the
//     Cortex-M0+, every float operation there, double on both, 64-bit division on both
//
// The lines are the instrument for a change to compiler flags or to the runtime libraries: run
// it before and after, on both cores, in release_log.
//
// `COST|<what>|cycles=<n>.<tenth>` per measurement, `COST|DONE|lines=<n>` at the end.
#include "Board.hpp"
#include "Periodic.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <kvasir/Atomic/Queue.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <limits>
#include <span>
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
// Operands read through these and results stored into these: the optimiser knows neither, so
// every operation really runs, with run-time operands.
std::uint32_t volatile u32A{1'000'000'007U};
std::uint32_t volatile u32B{1'000U};
std::uint64_t volatile u64A{123'456'789'012'345'678ULL};
std::uint64_t volatile u64B{1'000'003ULL};
float volatile floatA{3.25F};
float volatile floatB{1.7F};
double volatile doubleA{3.25};
double volatile doubleB{1.7};
std::size_t volatile length{};

std::uint32_t volatile sink32{};
std::uint64_t volatile sink64{};
float volatile sinkFloat{};
double volatile sinkDouble{};

constexpr std::size_t bufferBytes = 1024;
// 8 bytes more than the largest copy: room for the offsets of the unaligned and overlapping runs
alignas(8) std::array<std::byte,
                      bufferBytes + 8> source{};
alignas(8) std::array<std::byte,
                      bufferBytes + 8> destination{};

std::atomic<std::uint32_t>            atomic32{};
std::atomic<std::uint8_t>             atomic8{};
Kvasir::Atomic::Queue<std::byte, 256> queue{};
// not a power of two: the index wrap is a compare, not a mask (a request queue's usual size)
Kvasir::Atomic::Queue<std::uint32_t, 100> queue100{};

std::uint32_t lines{};

// "memory was read and may have been written": keeps a copy into a buffer nobody reads from
// being removed, without costing an instruction.
[[gnu::always_inline]] inline void touched(void const* p) {
    asm volatile("" : : "r"(p) : "memory");
}

void pause(Clock::duration time) {
    auto const end = Clock::now() + time;
    while(Clock::now() < end) {}
}

template<typename F>
[[gnu::noinline]] std::uint32_t ticksFor(std::uint32_t callsArg,
                                         F const&      f) {
    auto const start = Clock::now();
    for(std::uint32_t i{}; i != callsArg; ++i) { f(); }
    return static_cast<std::uint32_t>((Clock::now() - start).count());
}

// The fastest of five runs. The pause before each lets the log printer empty the RTT buffer:
// a log line that finds it full is dropped, which is cheaper than writing it.
template<typename F>
std::uint32_t fastest(std::uint32_t callsArg,
                      F const&      f) {
    std::uint32_t best{std::numeric_limits<std::uint32_t>::max()};
    for(std::uint32_t run{}; run != 5; ++run) {
        pause(10ms);
        best = std::min(best, ticksFor(callsArg, f));
    }
    return best;
}

// cycles per call in tenths, without the cycles of the loop it ran in
template<typename F,
         typename Base>
std::uint32_t tenths(std::uint32_t callsArg,
                     F const&      f,
                     Base const&   base) {
    std::uint32_t const with    = fastest(callsArg, f);
    std::uint32_t const without = fastest(callsArg, base);
    return with > without ? ((with - without) * 10U) / callsArg : 0U;
}

void report(std::string_view what,
            std::uint32_t    costTenths) {
    UC_LOG_I("COST|{}|cycles={}.{}", what, costTenths / 10U, costTenths % 10U);
    ++lines;
}

void reportBytes(std::string_view what,
                 std::size_t      bytes,
                 std::uint32_t    costTenths) {
    UC_LOG_I("COST|{}|bytes={}|cycles={}.{}", what, bytes, costTenths / 10U, costTenths % 10U);
    ++lines;
}

constexpr std::uint32_t calls    = 500;
constexpr std::uint32_t logCalls = 50;

// A call the optimiser must keep although it does nothing: what a call with these three
// arguments costs before the callee does any work.
[[gnu::noinline]] void nothing(void*       to,
                               void const* from,
                               std::size_t count) {
    asm volatile("" : : "r"(to), "r"(from), "r"(count) : "memory");
}

constexpr std::array<std::size_t, 6> sizes{1, 4, 16, 64, 256, bufferBytes};

void memoryFunctions() {
    for(std::size_t const size : sizes) {
        length = size;

        struct Run {
            std::string_view name;
            std::size_t      toOffset;
            std::size_t      fromOffset;
        };

        // "unaligned": the two pointers are 1 and 2 past a word boundary, so no prologue can
        // bring both onto one
        for(Run const run :
            {
              Run{  "memcpy aligned", 0, 0},
              Run{"memcpy unaligned", 1, 2}
        })
        {
            void* const       to   = std::span{destination}.subspan(run.toOffset).data();
            void const* const from = std::span{source}.subspan(run.fromOffset).data();
            reportBytes(run.name,
                        size,
                        tenths(
                          calls,
                          [&] {
                              std::memcpy(to, from, length);
                              touched(to);
                          },
                          [&] { nothing(to, from, length); }));
        }

        void* const to = destination.data();
        reportBytes("memset aligned",
                    size,
                    tenths(
                      calls,
                      [&] {
                          std::memset(to, 0x5A, length);
                          touched(to);
                      },
                      [&] { nothing(to, to, length); }));

        // overlapping, the destination 4 bytes above the source: a forward copy would overwrite
        // what it still has to read, so memmove must go backwards
        void* const       up    = std::span{destination}.subspan(4).data();
        void const* const below = destination.data();
        reportBytes("memmove overlapping",
                    size,
                    tenths(
                      calls,
                      [&] {
                          std::memmove(up, below, length);
                          touched(up);
                      },
                      [&] { nothing(up, below, length); }));
    }
}

void atomics() {
    // written once with a value nobody knows: an atomic that is only ever read is a constant
    atomic8.store(static_cast<std::uint8_t>(u32A), std::memory_order_relaxed);

    auto const read32  = [] { sink32 = u32A; };
    auto const write32 = [] {
        std::uint32_t const value = u32A;
        asm volatile("" : : "r"(value));
    };

    report("atomic<u32> load",
           tenths(calls, [] { sink32 = atomic32.load(std::memory_order_relaxed); }, read32));
    report("atomic<u8> load",
           tenths(calls, [] { sink32 = atomic8.load(std::memory_order_relaxed); }, read32));
    report("atomic<u32> store",
           tenths(calls, [] { atomic32.store(u32A, std::memory_order_relaxed); }, write32));
    report(
      "atomic<u32> fetch_add",
      tenths(calls, [] { sink32 = atomic32.fetch_add(1, std::memory_order_relaxed); }, read32));
}

void arithmetic() {
    auto const base32    = [] { sink32 = u32A ^ u32B; };
    auto const base64    = [] { sink64 = u64A ^ u64B; };
    auto const base64One = [] { sink64 = u64A; };
    auto const baseFloat = [] {
        float const a = floatA;
        float const b = floatB;
        sinkFloat     = a;
        static_cast<void>(b);
    };
    auto const baseDouble = [] {
        double const a = doubleA;
        double const b = doubleB;
        sinkDouble     = a;
        static_cast<void>(b);
    };

    report("u32 / u32", tenths(calls, [] { sink32 = u32A / u32B; }, base32));
    report("u64 / u64", tenths(calls, [] { sink64 = u64A / u64B; }, base64));
    report("u64 / 1000", tenths(calls, [] { sink64 = u64A / 1000U; }, base64One));

    report("float +", tenths(calls, [] { sinkFloat = floatA + floatB; }, baseFloat));
    report("float *", tenths(calls, [] { sinkFloat = floatA * floatB; }, baseFloat));
    report("float /", tenths(calls, [] { sinkFloat = floatA / floatB; }, baseFloat));
    report("double +", tenths(calls, [] { sinkDouble = doubleA + doubleB; }, baseDouble));
    report("double *", tenths(calls, [] { sinkDouble = doubleA * doubleB; }, baseDouble));
    report("double /", tenths(calls, [] { sinkDouble = doubleA / doubleB; }, baseDouble));
}

void clockAndQueue() {
    auto const empty  = [] { asm volatile(""); };
    auto const read32 = [] { sink32 = u32A; };
    auto const base64 = [] { sink64 = u64A; };

    report("Clock::now()",
           tenths(
             calls,
             [] { sink64 = static_cast<std::uint64_t>(Clock::now().time_since_epoch().count()); },
             base64));

    // not due for an hour: the poll every main loop makes, the answer "no"
    HW::Every<Clock> every{1h, Clock::now() + 1h};
    report("Every::due() not due", tenths(calls, [&] { sink32 = every.due() ? 1U : 0U; }, read32));

    // the same poll in the 8-byte form: in its default unit (a shift of the clock's ticks), and
    // in milliseconds, which converts the clock's time with a 64-bit division
    Kvasir::Every32<Clock> every32{10min, Clock::now() + 10min};
    report("Every32::due() not due",
           tenths(calls, [&] { sink32 = every32.due() ? 1U : 0U; }, read32));
    Kvasir::Every32<Clock, std::milli> every32Ms{1h, Clock::now() + 1h};
    report("Every32<milli>::due() not due",
           tenths(calls, [&] { sink32 = every32Ms.due() ? 1U : 0U; }, read32));

    std::span<std::byte const> const in{std::span{source}.first(64)};
    std::span<std::byte>             out{std::span{destination}.first(64)};
    report("Queue push 64 + pop 64",
           tenths(
             calls,
             [&] {
                 queue.push(in);
                 static_cast<void>(queue.popInto(out));
                 touched(out.data());
             },
             empty));
    report("Queue<100> push 1 + pop 1",
           tenths(
             calls,
             [&] {
                 std::uint32_t v{};
                 queue100.push(u32A);
                 static_cast<void>(queue100.popInto(v));
                 sink32 = v;
             },
             empty));
}

void logLines() {
    auto const empty = [] { asm volatile(""); };
    auto const two   = [] { sink32 = u32A ^ u32B; };

    report("log line, no argument", tenths(logCalls, [] { UC_LOG_D("cost probe"); }, empty));
    report("log line, one u32", tenths(logCalls, [] { UC_LOG_D("cost probe {}", u32A); }, two));
    report("log line, three u32",
           tenths(logCalls, [] { UC_LOG_D("cost probe {} {} {}", u32A, u32B, u32A); }, two));
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "108_runtime_cost: cycles per call, the fastest of 5 runs of {} calls ({} for a log "
      "line), the empty loop taken off",
      calls,
      logCalls);

    memoryFunctions();
    atomics();
    arithmetic();
    clockAndQueue();
    logLines();

    UC_LOG_I("COST|DONE|lines={}", lines);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
