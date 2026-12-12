// 216_pin_level_once: a pin's level written once per list - the RP pin-order guard (chip_rp_common RegisterAlias.hpp
// on Kvasir_SDK's Register::SharedState). One apply(), and one Startup phase (every entry's initStepPinConfig), runs its
// writes by register address, highest first, not in the order written. The SIO's GPIO_OUT_CLR sits above GPIO_OUT_SET
// and GPIO_OUT_XOR above both, so `makeOutputInitHigh(p), clear(p)` in one list ended HIGH and `makeOutput(p),
// toggle(p)` LOW. Such a list is a compile error now that names the pin. Judges itself: PINS|DONE|ok=..|fail=..
//
// What it shows
//   - the level in the configuring action: makeOutputInitHigh(pin) high and makeOutput(pin) low from the first
//     instant - GPIO_OUT, GPIO_OE and the pad read back in main(), and IO_BANK0's raw edge latches (INTR, cleared by
//     the boot's block reset): the high pin never fell, the low one never rose
//   - the same on a line that idles high (an input with its pull-up: a chip select's shape): makeOutputInitHigh shows
//     no falling edge; makeOutput and then set() in an apply() of its own - legal, high in the end - dips low between
//     the two, and the latch sees that; makeOutput on a pulled-down input whose GPIO_OUT still holds 1 shows no rising
//     edge (the input's pad output disable is written after the SIO)
//   - the lists that still compile: several pins' levels in one list and in one Startup phase, makeOutput(p) with
//     clear(p) (one register twice), a pin's input configuration (GPIO_OE_CLR) beside its level (GPIO_OUT_CLR), the
//     level in an apply() of its own, a sequencePoint between configuration and level
//   - must-fail: -DEXAMPLE216_PIN_FAIL=1, 2 or 3 builds a refused list (ctests 216_pin_level_once_refused_1..3, label
//     must_fail)
#include "Board.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <peripherals/IO_BANK0.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace {
// four outputs of every board (40_pio_squarewave's PIO pins, GPIO10..13 on each); nothing is wired to them here
using High = HW::Pin::pio_out0;   // makeOutputInitHigh in the Startup list
using Low  = HW::Pin::pio_out1;   // makeOutput in the Startup list
using Both = HW::Pin::pio_out2;   // makeOutput and clear in one list
using Idle = HW::Pin::pio_out3;   // an input with its pull-up: a line that idles high

// One Startup phase is one apply(): five pins, each one's level given once (Both's twice through one register,
// GPIO_OUT_CLR), the LED's too.
struct PinConfig : HW::PinConfigBase {
    static constexpr auto initStepPinConfig = list(makeOutput(HW::Pin::led{}),
                                                   makeOutputInitHigh(High{}),
                                                   makeOutput(Low{}),
                                                   makeOutput(Both{}),
                                                   clear(Both{}),
                                                   action(Kvasir::Io::Action::inputPU, Idle{}));
};

#if defined(EXAMPLE216_PIN_FAIL) && EXAMPLE216_PIN_FAIL == 1
// the list that ended HIGH: clear's GPIO_OUT_CLR sits above makeOutputInitHigh's GPIO_OUT_SET, the set ran last
[[maybe_unused]] void refused() { apply(makeOutputInitHigh(High{}), clear(High{})); }
#elif defined(EXAMPLE216_PIN_FAIL) && EXAMPLE216_PIN_FAIL == 2
// the list that ended LOW: toggle's GPIO_OUT_XOR sits above makeOutput's GPIO_OUT_CLR, the toggle ran first
[[maybe_unused]] void refused() { apply(makeOutput(Low{}), toggle(Low{})); }
#elif defined(EXAMPLE216_PIN_FAIL) && EXAMPLE216_PIN_FAIL == 3
// a second entry giving High's level in the same phase: the phase is one apply() of both entries
struct AlsoLow {
    static constexpr auto initStepPinConfig = list(clear(High{}));
};
#endif
}   // namespace

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
#if defined(EXAMPLE216_PIN_FAIL) && EXAMPLE216_PIN_FAIL == 3
                                         AlsoLow,
#endif
                                         PinConfig>;

namespace {
namespace Reg = Kvasir::Register;
using Sio     = Kvasir::Peripheral::SIO::Registers<0>;
using Bank    = Kvasir::Peripheral::IO_BANK0::Registers<>;
using Us      = std::chrono::microseconds;

int ok{};
int fail{};

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("PINS|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

template<typename Pin>
constexpr unsigned gpioOf = static_cast<unsigned>(Kvasir::Io::pinNumber(Pin{}));

// A pin's edge latches in IO_BANK0's raw interrupt status: INTR0..3 hold GPIO0..31, eight a register, four bits a pin
// from 4 * (n % 8): LEVEL_LOW, LEVEL_HIGH, EDGE_LOW, EDGE_HIGH (RP2040 datasheet Table 287, RP2350 Table 790). An edge
// stays latched until a 1 is written to it (WC), whatever the pin's function: "the input is always connected" (RP2040
// 2.19.2, RP2350 9.4).
template<typename Pin>
struct Edges {
    static constexpr unsigned n = gpioOf<Pin>;
    static_assert(n < 32,
                  "a GPIO of INTR0..3");
    using Intr
      = brigand::at_c<brigand::list<Bank::INTR0, Bank::INTR1, Bank::INTR2, Bank::INTR3>, n / 8>;
    using Fell = Reg::FieldAt<Intr, (4 * (n % 8)) + 2>;
    using Rose = Reg::FieldAt<Intr, (4 * (n % 8)) + 3>;

    static void clear() { apply(reset(Fell{}), reset(Rose{})); }
};

// what the SIO drives and what the pad reads
struct Level {
    bool out;    // GPIO_OUT: the level the SIO drives
    bool oe;     // GPIO_OE: whether it drives the pin
    bool pad;    // GPIO_IN: the pad, through the input synchroniser
    bool rose;   // INTR EDGE_HIGH since the latches were cleared
    bool fell;   // INTR EDGE_LOW since then
};

// A GPIO read right after a write sees the old level (the input synchroniser: kvasir-chip-rp peripherals.md), and an
// edge needs those cycles to reach the latch: every read below waits first.
void settle() { Clock::ShortInterval::wait(Us{20}); }

template<typename Pin>
Level levelOf() {
    constexpr unsigned n = gpioOf<Pin>;
    using E              = Edges<Pin>;
    settle();
    return Level{.out  = get<0>(apply(read(Reg::bit<n, bool>(Sio::GPIO_OUT::gpio_out)))),
                 .oe   = get<0>(apply(read(Reg::bit<n, bool>(Sio::GPIO_OE::gpio_oe)))),
                 .pad  = get<0>(apply(read(Pin{}))),
                 .rose = get<0>(apply(read(typename E::Rose{}))) != 0,
                 .fell = get<0>(apply(read(typename E::Fell{}))) != 0};
}

template<typename Pin>
Level logged(std::string_view what) {
    Level const l = levelOf<Pin>();
    UC_LOG_I("PINS|GPIO{}|{}|OUT {}|OE {}|pad {}|rose {}|fell {}",
             gpioOf<Pin>,
             what,
             unsigned{l.out},
             unsigned{l.oe},
             unsigned{l.pad},
             unsigned{l.rose},
             unsigned{l.fell});
    return l;
}

// The Startup list, from the block reset at boot (BootSequence.hpp holds IO_BANK0 and PADS_BANK0 in reset): the SIO's
// level and enable go out first, then the pad, then GPIOn_CTRL.FUNCSEL (SIO 0xd0000000 above PADS_BANK0 and IO_BANK0),
// so the pin is connected with its level already there.
void atBoot() {
    auto const h = logged<High>("makeOutputInitHigh at boot");
    judge(h.out && h.oe && h.pad && !h.fell,
          "makeOutputInitHigh at boot: OUT 1, OE 1, the pad high, never fell");
    auto const l = logged<Low>("makeOutput at boot");
    judge(!l.out && l.oe && !l.pad && !l.rose,
          "makeOutput at boot: OUT 0, OE 1, the pad low, never rose");
    auto const b = logged<Both>("makeOutput, clear at boot");
    judge(!b.out && b.oe && !b.pad && !b.rose,
          "makeOutput(p), clear(p) in one list (GPIO_OUT_CLR twice): low, never rose");
    auto const i = logged<Idle>("input, pull-up at boot");
    judge(i.pad && !i.oe, "an input with its pull-up reads high (nothing wired to it)");
}

// A line that idles high, reconfigured at run time.
void fromIdleHigh() {
    using E = Edges<Idle>;
    // its GPIO_OUT is 0: makeOutputInitHigh's GPIO_OE_SET (above GPIO_OUT_SET) goes out first, but the input's pad
    // output disable holds the pin until the pad's store, after both
    E::clear();
    apply(makeOutputInitHigh(Idle{}));
    auto const a = logged<Idle>("pulled up -> makeOutputInitHigh");
    judge(a.out && a.oe && a.pad && !a.fell,
          "makeOutputInitHigh on a pulled-up input: high, no falling edge");

    // back to the pulled-up input, GPIO_OUT 0 again: the input's GPIO_OE_CLR and the level's GPIO_OUT_CLR are two
    // states, so one list may have both
    apply(action(Kvasir::Io::Action::inputPU, Idle{}), clear(Idle{}));
    settle();
    E::clear();
    apply(makeOutput(Idle{}));
    apply(set(Idle{}));
    auto const b = logged<Idle>("pulled up -> makeOutput; set");
    judge(b.out && b.pad && b.fell,
          "makeOutput, then set() in an apply() of its own: high in the end, low in between (the "
          "latch saw it)");

    // A pulled-down input whose GPIO_OUT holds 1. Driven low first: on an RP2350 A2 a pad left between V_IL and V_IH
    // with its input enabled sources ~120 uA and sits at ~2.2 V, which the pull-down cannot overcome (RP2350-E9,
    // datasheet appendix "Errata", fixed in A3; a pad pulled low stays low). The 1 goes to GPIO_OUT while the input's
    // pad output disable holds the pin: nothing on the pin.
    apply(clear(Idle{}));
    settle();
    apply(action(Kvasir::Io::Action::inputPD, Idle{}));
    apply(set(Idle{}));
    settle();
    E::clear();
    apply(makeOutput(Idle{}));
    auto const c = logged<Idle>("pulled down, OUT 1 -> makeOutput");
    judge(!c.out && c.oe && !c.pad && !c.rose && !c.fell,
          "makeOutput on a pulled-down input whose GPIO_OUT held 1: low, no edge at all");
}

// Lists that compile, each read back, each pin's edge latches cleared before: a pin that changes once has one edge.
void legalForms() {
    // three pins' levels through three registers (GPIO_OUT_CLR, _SET, _XOR): the written bits differ. High 1, Low 0,
    // Both 0 before.
    Edges<High>::clear();
    Edges<Low>::clear();
    Edges<Both>::clear();
    apply(clear(High{}), set(Low{}), toggle(Both{}));
    auto const h = logged<High>("clear(High), set(Low), toggle(Both)");
    auto const l = logged<Low>("clear(High), set(Low), toggle(Both)");
    auto const b = logged<Both>("clear(High), set(Low), toggle(Both)");
    judge(!h.pad && h.fell && !h.rose && l.pad && l.rose && !l.fell && b.pad && b.rose && !b.fell,
          "three pins' levels in one list: each as written, one edge each");

    // the same register twice (GPIO_OUT_CLR) on a high pin
    Edges<Low>::clear();
    apply(makeOutput(Low{}), clear(Low{}));
    auto const l2 = logged<Low>("makeOutput(Low), clear(Low)");
    judge(!l2.out && !l2.pad && l2.fell && !l2.rose, "makeOutput(p), clear(p) in one list: low");

    // the toggle after the configured level, from low: what `makeOutput(p), toggle(p)` meant (that list ran the
    // toggle first and ended low)
    Edges<High>::clear();
    apply(makeOutput(High{}), Reg::sequencePoint, toggle(High{}));
    auto const h2 = logged<High>("makeOutput(High), sequencePoint, toggle(High)");
    judge(h2.out && h2.pad && h2.rose && !h2.fell,
          "makeOutput, sequencePoint, toggle: high (the toggle after the level)");

    // what `makeOutputInitHigh(p), clear(p)` meant (that list ran the set last and ended high), in two apply() calls,
    // from high
    Edges<Both>::clear();
    apply(makeOutputInitHigh(Both{}));
    apply(clear(Both{}));
    auto const b2 = logged<Both>("makeOutputInitHigh(Both); clear(Both)");
    judge(!b2.out && !b2.pad && b2.fell && !b2.rose,
          "makeOutputInitHigh, then clear() in an apply() of its own: low");
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "216_pin_level_once: GPIO{} makeOutputInitHigh, GPIO{} makeOutput, GPIO{} makeOutput + "
      "clear, GPIO{} "
      "input with pull-up",
      gpioOf<High>,
      gpioOf<Low>,
      gpioOf<Both>,
      gpioOf<Idle>);
    atBoot();
    fromIdleHigh();
    legalForms();
    UC_LOG_I("PINS|DONE|ok={}|fail={}", ok, fail);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
