// 137_queue_fifo_peek: Kvasir::Atomic::Queue named by what it holds (Fifo<T, Capacity>, capacity()), peek() - the
// oldest element or nullptr, without front()'s "not empty" precondition - and a full Queue<T, 255>. Each check logs
// FIFO|CHECK|<name>|ok|..; the last line is FIFO|DONE|ok=..|failed=..
//
// What it shows
//   - Kvasir::Atomic::Fifo<T, N>: a queue that takes N elements (it is a Queue<T, N + 1>: the ring keeps one slot
//     free to tell full from empty); capacity() says how many fit, for Queue and Fifo alike
//   - peek(): nullptr on an empty queue, else the oldest element, which stays queued; a consumer that looks before it
//     takes (here: a command whose time has not come stays at the head)
//   - front(): the same element, but only after an empty() check - on an empty queue it calls the overflow policy
//   - Queue<std::uint8_t, 255>: one-byte indices, 254 elements, filled to the brim and wrapped
#include "Board.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Atomic/Queue.hpp>
#include <kvasir/StartUp/StartUp.hpp>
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

namespace {
// an overflow policy that counts instead of asserting, so the example can show a full queue refusing a push
struct CountOverflows {
    static inline std::uint32_t count{};

    void operator()() { ++count; }
};

// a command with the tick it may run at, the shape a scheduler's hand-over has
struct Command {
    std::uint8_t  id{};
    std::uint32_t dueTick{};
};

constexpr std::size_t commandSlots = 4;

// "four commands at once": the Fifo spells the capacity, the Queue spells the ring
using Commands = Kvasir::Atomic::Fifo<Command, commandSlots, CountOverflows>;
static_assert(std::is_same_v<Commands,
                             Kvasir::Atomic::Queue<Command,
                                                   commandSlots + 1,
                                                   CountOverflows>>);
static_assert(Commands::capacity() == commandSlots);
static_assert(Kvasir::Atomic::Queue<Command,
                                    commandSlots>::capacity()
              == commandSlots - 1);

Commands commands{};

// the largest queue with one-byte indices
using Bytes = Kvasir::Atomic::Queue<std::uint8_t, 255, CountOverflows>;
static_assert(std::is_same_v<Bytes::IndexType,
                             std::uint8_t>);
static_assert(Bytes::capacity() == 254);

Bytes bytes{};

std::uint32_t ok{};
std::uint32_t failed{};

void check(std::string_view name,
           bool             pass) {
    if(pass) {
        ++ok;
        UC_LOG_I("FIFO|CHECK|{}|ok", name);
    } else {
        ++failed;
        UC_LOG_E("FIFO|CHECK|{}|FAILED", name);
    }
}

void fifoTakesItsCapacity() {
    CountOverflows::count = 0;
    for(std::uint8_t i = 0; i != commandSlots; ++i) { commands.push(Command{i, i}); }
    std::size_t const filled = commands.size();
    commands.push(Command{99, 0});   // the fifth: refused, counted
    UC_LOG_I(
      "FIFO|capacity|Fifo<Command, {}> holds {}, a Queue<Command, {}> {}; pushed {} + 1, overflows "
      "{}",
      commandSlots,
      commands.capacity(),
      commandSlots,
      Kvasir::Atomic::Queue<Command, commandSlots>::capacity(),
      filled,
      CountOverflows::count);
    check("fifo_capacity", filled == commandSlots && CountOverflows::count == 1);
    commands.clear();
}

void peekBeforeTaking() {
    CountOverflows::count     = 0;
    Command const* const none = commands.peek();
    UC_LOG_I("FIFO|peek|empty queue: {}",
             none == nullptr ? std::string_view{"nullptr"} : "an element");
    check("peek_empty", none == nullptr && CountOverflows::count == 0);

    commands.push(Command{1, 3});
    commands.push(Command{2, 5});
    commands.push(Command{3, 5});

    // the consumer: run the oldest command once its tick has come; until then it stays at the head
    std::array<std::uint8_t, 3> ranAt{};
    std::size_t                 ran = 0;
    for(std::uint32_t tick = 0; tick != 8; ++tick) {
        while(Command const* const next = commands.peek()) {
            if(next->dueTick > tick) { break; }
            UC_LOG_I("FIFO|peek|tick {}: command {} due at {} runs, {} left",
                     tick,
                     next->id,
                     next->dueTick,
                     commands.size() - 1);
            if(ran < ranAt.size()) { ranAt[ran] = static_cast<std::uint8_t>(tick); }
            ++ran;
            commands.pop();
        }
    }
    check("peek_order",
          ran == 3 && ranAt == std::array<std::uint8_t, 3>{3, 5, 5} && commands.empty());

    // front() is the same slot, after an empty() check (its precondition)
    commands.push(Command{7, 0});
    bool const same
      = !commands.empty() && &commands.front() == commands.peek() && commands.front().id == 7;
    check("front_is_peek", same);
    commands.pop();
}

void fullQueueOf255() {
    CountOverflows::count = 0;
    for(std::size_t i = 0; i != Bytes::capacity(); ++i) {
        bytes.push(static_cast<std::uint8_t>(i));
    }
    std::size_t const filled = bytes.size();
    bytes.push(std::uint8_t{0xFF});   // full: counted, not stored

    bool inOrder = true;
    for(std::size_t i = 0; i != Bytes::capacity(); ++i) {
        std::uint8_t b{};
        inOrder = bytes.popInto(b) && b == static_cast<std::uint8_t>(i) && inOrder;
    }
    // round the ring a few times: the index wraps at 255
    for(std::size_t i = 0; i != 1000; ++i) {
        bytes.push(static_cast<std::uint8_t>(i));
        std::uint8_t b{};
        inOrder = bytes.popInto(b) && b == static_cast<std::uint8_t>(i) && inOrder;
    }
    UC_LOG_I(
      "FIFO|size255|Queue<uint8_t, 255>: {}-byte indices, held {} of {}, overflows {}, in order: "
      "{}",
      sizeof(Bytes::IndexType),
      filled,
      Bytes::capacity(),
      CountOverflows::count,
      inOrder);
    check("queue_255", filled == 254 && CountOverflows::count == 1 && inOrder && bytes.empty());
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("137_queue_fifo_peek: Fifo<T, Capacity>, capacity(), peek(), a Queue of 255");

    fifoTakesItsCapacity();
    peekBeforeTaking();
    fullQueueOf255();

    UC_LOG_I("FIFO|DONE|ok={}|failed={}", ok, failed);

    // asm volatile: a side effect, or the loop may be assumed to end - and its only exit is the guard's panic
    while(true) {
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
        asm volatile("" ::: "memory");
    }
}

template struct Kvasir::Startup::Start<Startup>;
