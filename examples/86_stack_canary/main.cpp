// 86_stack_canary: the value every -fstack-protector function hides on its stack is new on every
// boot. The example reads it, keeps it across reboots in .noInit, reboots itself a few times and
// then says how many different values it saw.
//
// What it shows
//   - __stack_chk_guard (Kvasir_SDK StartUp.hpp): the canary the compiler's stack protector copies
//     into a protected frame and checks on return. It lives in .noInit and is seeded once per boot
//     by core 0, before the global constructors, from the chip's StackGuardEntropy
//   - the chip's entropy: the RP2350's boot ROM BOOT_RANDOM (get_sys_info flag 0x0010, "a 128-bit
//     random number generated on each boot", RP2350 data sheet 5.4.8.17, the four words XORed); the
//     RP2040's ROSC RANDOMBIT read 32 times (RP2040 data sheet 2.17.5 - not fit for security, enough
//     to make the canary differ between boots). A chip without a source gives the old constant
//     0xdeadc0de (0xdeadc000 after the low byte), which this example counts as a failure
//   - the low byte is always 0: a terminator, so an unbounded string copy cannot write a correct
//     canary back over the one it overran
//   - a tour across reboots (80_panic_reboot's pattern): the state lives in .noInit, a boot that is
//     not a watchdog reboot starts it over, Kvasir::Bootrom::reboot() makes the next boot
//
// Judged by the device itself: `CANARY|DONE|boots=6|distinct=6|lowbyte0=6|fallback=0|ok=3|fail=0`.
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/StartUp/StartUp.hpp>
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
constexpr std::uint32_t bootsValue = 6;

// What seedStackGuard() writes when the chip has no entropy: the default StackGuardEntropy's
// constant with the low byte cleared.
constexpr std::uint32_t fallback = 0xdeadc0deU & 0xFFFFFF00U;

// The tour, kept across the reboots it causes.
struct Tour {
    static constexpr std::uint32_t magicValue = 0xCA4A'7700U;
    // volatile, member by member: uninitialised and read back after a reset (LTO would narrow
    // them otherwise)
    std::uint32_t volatile magic;
    std::uint32_t volatile boots;                 // values recorded so far
    std::uint32_t volatile printerWasListening;   // when the last reboot was asked for
    std::array<std::uint32_t volatile, bootsValue> guards;
};

[[gnu::section(".noInit")]] Tour tour;

std::uint32_t distinctGuards() {
    std::uint32_t distinct = 0;
    for(std::uint32_t i = 0; i < tour.boots; ++i) {
        bool seen = false;
        for(std::uint32_t j = 0; j < i; ++j) {
            if(tour.guards[j] == tour.guards[i]) { seen = true; }
        }
        if(!seen) { ++distinct; }
    }
    return distinct;
}
}   // namespace

int main() {
    HW::logBoardBanner();

    // The guard of this boot: seeded before main(), the same for every protected function from
    // then on.
    std::uint32_t const guard = __stack_chk_guard;

    auto const cause    = Kvasir::PM::resetCause();
    bool const tourBoot = (cause == Kvasir::PM::ResetCause::watchdogForce
                           || cause == Kvasir::PM::ResetCause::watchdogTimer)
                       && tour.magic == Tour::magicValue && tour.boots != 0
                       && tour.boots < bootsValue;
    if(!tourBoot) {
        UC_LOG_I("86_stack_canary: reset cause {}: a tour of {} boots starts", cause, bootsValue);
        tour.magic               = Tour::magicValue;
        tour.boots               = 0;
        tour.printerWasListening = 0;
    }
    // A reboot right after a boot the printer started (a flash, a reset) or announced (the last
    // reboot) falls into the printer's reconnect, and on the RP2040 its DLL then "rescues" the chip
    // into the boot ROM's safe loop: wait until it listens again, or ~3 s (80_panic_reboot's way).
    if(!tourBoot || tour.printerWasListening == 1U) {
        (void)Kvasir::AnnouncedReset::waitForPrinter(3'000'000);
    }

    auto const k   = tour.boots;
    tour.guards[k] = guard;
    tour.boots     = k + 1;
    UC_LOG_I("CANARY|BOOT|{}|guard={:#010x}|low byte {:#04x}{}",
             k,
             guard,
             guard & 0xFFU,
             guard == fallback ? std::string_view{"|the fallback constant: no entropy"}
                               : std::string_view{});

    if(tour.boots < bootsValue) {
        // the line has to leave before the reboot
        Kvasir::Deadline<Clock> const flush{50ms};
        while(!flush.expired()) {}
        tour.printerWasListening = Kvasir::AnnouncedReset::printerListening() ? 1U : 0U;
        Kvasir::Bootrom::reboot();
    }

    std::uint32_t lowByteZero = 0;
    std::uint32_t fallbacks   = 0;
    for(std::uint32_t i = 0; i < tour.boots; ++i) {
        if((tour.guards[i] & 0xFFU) == 0) { ++lowByteZero; }
        if(tour.guards[i] == fallback) { ++fallbacks; }
    }
    auto const distinct = distinctGuards();

    std::uint32_t ok   = 0;
    std::uint32_t fail = 0;
    (distinct == bootsValue ? ok : fail) += 1;
    (lowByteZero == bootsValue ? ok : fail) += 1;
    (fallbacks == 0 ? ok : fail) += 1;
    UC_LOG_I("CANARY|DONE|boots={}|distinct={}|lowbyte0={}|fallback={}|ok={}|fail={}",
             tour.boots,
             distinct,
             lowByteZero,
             fallbacks,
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
