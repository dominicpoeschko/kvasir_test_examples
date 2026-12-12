// 100_named_diagnostics: what Kvasir's compile errors say (Kvasir_SDK Util/Diagnostic.hpp, Register/Diagnostic.hpp,
// the Startup reports). Built as is, it logs one line. Each mistake below compiles only
// with its macro (README "What does not compile": how to compile one, and the message it gives).
//
// What it shows
//   - a register write that may not be a read-modify-write names the register, the fields written and the key it
//     lacks: "write of powman::vreg (0x4010000C) field(s) vsel is a read-modify-write ..."
//   - a literal too wide for its field names the literal, the field and its range
//   - a Startup list that provides one pin twice names the pin and the providers; an entry listed twice names it
//   - two ISRs on one vector name the interrupt by its SVD name: "interrupt 21 (IO_IRQ_BANK0)"
//   - none of it costs flash: the release image is byte for byte the one without the names
//
// The mistakes, one macro each (RP2350 only - POWMAN):
//   EXAMPLE100_POWMAN_PARTIAL   write(POWMAN::VREG::vsel, ...) without the password
//   EXAMPLE100_LITERAL_WIDE     write(PWM CH<0>::DIV::_int, value<300>) - an 8-bit field
//   EXAMPLE100_SET_WIDE         set() on a 4-bit field
//   EXAMPLE100_PIN_TWICE        a second entry that drives the LED pin
//   EXAMPLE100_LISTED_TWICE     HW::LedPinConfig twice in the Startup list
//   EXAMPLE100_IRQ_TWICE        two entries with an Isr on IO_IRQ_BANK0
#include "Board.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <peripherals/PWM.hpp>   // the LITERAL_WIDE case's register set

namespace Example {
using Powman = Kvasir::Peripheral::POWMAN::Registers<>;
using Pwm    = Kvasir::Peripheral::PWM::Registers<>;

struct OtherLed : HW::PinConfigBase {   // a second owner of the LED pin
    static constexpr auto initStepPinConfig = list(makeOutput(HW::Pin::led{}));
};

inline void onBank0() {}

struct Bank0A {
    using Isr = brigand::list<Kvasir::Nvic::Isr<&onBank0, Kvasir::Nvic::Index<21>>>;
};

struct Bank0B {
    using Isr = brigand::list<Kvasir::Nvic::Isr<&onBank0, Kvasir::Nvic::Index<21>>>;
};

[[maybe_unused]] inline void mistakes() {
#ifdef EXAMPLE100_POWMAN_PARTIAL
    apply(write(Powman::VREG::vsel, Kvasir::Register::value<std::uint32_t, 5>()));
#endif
#ifdef EXAMPLE100_LITERAL_WIDE
    apply(write(Pwm::CH<0>::DIV::_int, Kvasir::Register::value<std::uint32_t, 300>()));
#endif
#ifdef EXAMPLE100_SET_WIDE
    apply(set(Powman::VREG::vsel));
#endif
}
}   // namespace Example

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         HW::SystickClock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig
#ifdef EXAMPLE100_PIN_TWICE
                                         ,
                                         Example::OtherLed
#endif
#ifdef EXAMPLE100_LISTED_TWICE
                                         ,
                                         HW::LedPinConfig
#endif
#ifdef EXAMPLE100_IRQ_TWICE
                                         ,
                                         Example::Bank0A,
                                         Example::Bank0B
#endif
                                         >;

int main() {
    HW::logBoardBanner();
    UC_LOG_I("100_named_diagnostics: built without a mistake - README shows the six diagnostics");
    Kvasir::Every<HW::SystickClock> blink{std::chrono::milliseconds{500}};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
