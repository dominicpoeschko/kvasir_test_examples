// 83_shared_irq: one interrupt vector, four sources, three drivers - and no ISR written by hand.
// Two pins' edges come from the chip package's Kvasir::Io::GpioPinEdges, a third pin's from a
// sub-interrupt declared right here; Startup groups all of them on the io_bank0 vector into one
// generated ISR. The edges are made in software, so nothing has to be wired.
//
// What it shows
//   - kvasir/StartUp/SharedIsr.hpp: a peripheral that declares
//       using SubIsrs = brigand::list<Nvic::SubIsr<Vector, &handler, Status, Clear, Enable, Prio>>;
//     instead of an Isr. Startup collects every SubIsr of its list by vector and generates one
//     dispatcher per vector: read the status registers once, then clear + call each pending child
//     in list order; the children's enable bits are written at init, merged per register
//   - the four arguments a child names: Nvic::Status<f> (the core's masked status, INTS),
//     ClearFirst<f> / ClearLast<f> (write-one-to-clear, checked against the generated header),
//     Enable<f> (written at init), and the NVIC priority, on which all children of a vector agree
//   - why io_bank0: it is a vector both chips share between sources (every GPIO of the bank, both
//     edges of each), whereas the TIMER alarms each have their own line; GpioPinEdges is the chip
//     package's driver for it, and the third pin shows the same contract written out by hand
//   - an interrupt forced from software: IO_BANK0 GPIOn_CTRL.IRQOVER (bits 29:28; RP2350 data sheet
//     Table 683, RP2040 data sheet Table 286: 2 drives the pin's interrupt low, 3 high, 0 normal).
//     LOW then HIGH on a pulled-up pin is one falling and one rising edge in INTR; INOVER would
//     not do: the edge detector sits before it
//   - one entry, several children: with interrupts masked all three pins are pulsed, and on unmask
//     the one ISR entry serves all four pending children in list order
//
// Judged by the device itself: `SHIRQ|DONE|...|ok=5|fail=0`.
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <atomic>
#include <chip/rp_common/GpioIrq.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>
#include <type_traits>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace {
// Three pins nobody drives in this example: the encoder's A and B, and GPIO15 for the hand-written
// child (a fixed number, because its fields are named in the generated header).
using PinA      = HW::Pin::enc_a;
using PinB      = HW::Pin::enc_b;
using PinCustom = HW::Gpio<15>;

constexpr auto gpioA      = Kvasir::Io::pinNumber(PinA{});
constexpr auto gpioB      = Kvasir::Io::pinNumber(PinB{});
constexpr auto gpioCustom = Kvasir::Io::pinNumber(PinCustom{});
static_assert(gpioA != gpioCustom && gpioB != gpioCustom && gpioA != gpioB,
              "three different pins");
static_assert(gpioCustom / 8 == 1,
              "GPIO15's edges are in the INTR1 / PROC0_INTS1 / PROC0_INTE1 group");

using IoBank = Kvasir::Peripheral::IO_BANK0::Registers<>;
using IoIrq  = std::decay_t<decltype(Kvasir::Interrupt::io_bank0)>;

// What the handlers saw: a count per child and the order of the last few calls. Written by the
// ISR only (a load and a store: lock-free on the M0+ as well), read by the loop.
enum class Child : std::uint8_t { aFalling = 1, aRising, bRising, custom };

std::array<std::atomic<std::uint32_t>, 5> counts{};
std::array<std::atomic<std::uint8_t>, 8>  order{};
std::atomic<std::uint32_t>                orderLen{0};

void saw(Child c) {
    auto const i = static_cast<std::size_t>(c);
    counts[i].store(counts[i].load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    auto const n = orderLen.load(std::memory_order_relaxed);
    if(n < order.size()) {
        order[n].store(static_cast<std::uint8_t>(c), std::memory_order_relaxed);
        orderLen.store(n + 1, std::memory_order_release);
    }
}

std::uint32_t countOf(Child c) {
    return counts[static_cast<std::size_t>(c)].load(std::memory_order_relaxed);
}

void onAFalling() { saw(Child::aFalling); }

void onARising() { saw(Child::aRising); }

void onBRising() { saw(Child::bRising); }
}   // namespace

// The chip package's driver: both edges of A, the rising edge of B. Each edge is a child of its
// own on io_bank0 (GpioIrq.hpp).
using EdgesA = Kvasir::Io::GpioPinEdges<&onAFalling, &onARising, PinA>;
using EdgesB = Kvasir::Io::GpioPinEdges<nullptr, &onBRising, PinB>;

// The same contract written out: GPIO15's rising edge, with the generated header's own field
// names. ClearLast instead of GpioPinEdges' ClearFirst: the flag is cleared after the handler, so
// an edge that lands while it runs is merged into this one (fine for a "something happened" flag,
// wrong for a counter of edges - ClearFirst would serve it on the next entry instead).
struct CustomEdge {
    static void onEdge() { saw(Child::custom); }

    using SubIsrs = brigand::list<
      Kvasir::Nvic::SubIsr<IoIrq,
                           &onEdge,
                           Kvasir::Nvic::Status<IoBank::PROC0_INTS1::gpio15_edge_high>,
                           Kvasir::Nvic::ClearLast<IoBank::INTR1::gpio15_edge_high>,
                           Kvasir::Nvic::Enable<IoBank::PROC0_INTE1::gpio15_edge_high>,
                           3>>;   // GpioPinEdges' default priority
};

namespace HW {
// The pads: inputs with pull-ups, so a pin's interrupt input is high while IRQOVER is NORMAL and
// LOW / HIGH are a falling and a rising edge. GpioPinEdges claims its pins: leaving one out here is
// a build error.
struct PinConfig : PinConfigBase {
    static constexpr auto initStepPinConfig
      = list(makeOutput(Pin::led{}),
             action(Kvasir::Io::Action::inputPU, PinA{}),
             action(Kvasir::Io::Action::inputPU, PinB{}),
             action(Kvasir::Io::Action::inputPU, PinCustom{}));
};
}   // namespace HW

// List order is dispatch order: A's falling, A's rising, B's rising, then the custom child.
using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::PinConfig,
                                         EdgesA,
                                         EdgesB,
                                         CustomEdge>;

namespace {
// Long enough for the edge detector, which samples on clk_sys: the read-back makes sure the write
// has landed, the loop gives it a few dozen cycles more.
template<int Gpio>
void settle() {
    static_cast<void>(apply(read(IoBank::GPIO<Gpio>::CTRL::irqover)));
    for(unsigned i = 0; i < 64; ++i) { asm volatile("" ::: "memory"); }
}

// One forced pulse: LOW (a falling edge), HIGH (a rising edge), back to NORMAL (the pull-up keeps
// it high: no edge).
template<int Gpio>
void pulse() {
    using Ctrl = typename IoBank::GPIO<Gpio>::CTRL;
    apply(write(Ctrl::IRQOVERValC::low));
    settle<Gpio>();
    apply(write(Ctrl::IRQOVERValC::high));
    settle<Gpio>();
    apply(write(Ctrl::IRQOVERValC::normal));
    settle<Gpio>();
}

// Wait until `c` has been dispatched `n` times, with a deadline.
bool waitFor(Child         c,
             std::uint32_t n) {
    Kvasir::Deadline<Clock> const deadline{10ms};
    while(countOf(c) < n) {
        if(deadline.expired()) { return false; }
    }
    return true;
}

constexpr std::uint32_t rounds = 20;
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "83_shared_irq: GPIO{} (both edges) and GPIO{} (rising) through GpioPinEdges, GPIO{} "
      "(rising) through a hand-written SubIsr, all on io_bank0; {} rounds",
      gpioA,
      gpioB,
      gpioCustom,
      rounds);

    // The pull-ups were switched on at init: whatever edge that made is history.
    Kvasir::Deadline<Clock> const settleBoot{10ms};
    while(!settleBoot.expired()) {}
    for(auto& c : counts) { c.store(0, std::memory_order_relaxed); }

    std::uint32_t ok    = 0;
    std::uint32_t fail  = 0;
    auto const    check = [&](bool good, std::string_view what) {
        if(good) {
            ++ok;
        } else {
            ++fail;
            UC_LOG_E("SHIRQ|FAIL|{}", what);
        }
    };

    // ---- one pin at a time: each child once per pulse ----
    std::uint32_t lost = 0;
    for(std::uint32_t r = 1; r <= rounds; ++r) {
        pulse<gpioA>();
        if(!waitFor(Child::aRising, r)) { ++lost; }
        pulse<gpioB>();
        if(!waitFor(Child::bRising, r)) { ++lost; }
        pulse<gpioCustom>();
        if(!waitFor(Child::custom, r)) { ++lost; }
    }
    UC_LOG_I(
      "one at a time: A falling {} rising {}, B rising {}, custom {} (expected {} each), {} "
      "waits ran out",
      countOf(Child::aFalling),
      countOf(Child::aRising),
      countOf(Child::bRising),
      countOf(Child::custom),
      rounds,
      lost);
    check(countOf(Child::aFalling) == rounds && countOf(Child::aRising) == rounds,
          "pin A's two children");
    check(countOf(Child::bRising) == rounds, "pin B's child");
    check(countOf(Child::custom) == rounds, "the hand-written child");

    // ---- all at once: four children pending before the one ISR entry ----
    orderLen.store(0, std::memory_order_relaxed);
    {
        Kvasir::Core::IrqGuard const masked{};
        pulse<gpioCustom>();   // pulsed first, dispatched last: list order, not edge order
        pulse<gpioB>();
        pulse<gpioA>();
    }
    bool const                  allFour = waitFor(Child::custom, rounds + 1);
    auto const                  n       = orderLen.load(std::memory_order_acquire);
    std::array<std::uint8_t, 4> seen{};
    for(std::size_t i = 0; i < seen.size() && i < n; ++i) {
        seen[i] = order[i].load(std::memory_order_relaxed);
    }
    UC_LOG_I(
      "all at once: {} calls in the order {} {} {} {} (1 = A falling, 2 = A rising, 3 = B "
      "rising, 4 = custom)",
      n,
      seen[0],
      seen[1],
      seen[2],
      seen[3]);
    check(allFour && n == 4, "four calls after one masked burst");
    check(seen == std::array<std::uint8_t, 4>{1, 2, 3, 4}, "the children ran in list order");

    UC_LOG_I("SHIRQ|DONE|rounds={}|a_falling={}|a_rising={}|b_rising={}|custom={}|ok={}|fail={}",
             rounds,
             countOf(Child::aFalling),
             countOf(Child::aRising),
             countOf(Child::bRising),
             countOf(Child::custom),
             ok,
             fail);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
