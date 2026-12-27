// 238_usb_dev_loop: a board without a debug probe, loaded again and again over its USB cable. The
// image prints a line of text a second on a USB serial port and carries the reset interface
// picotool looks for, so one command reboots the running board into its boot ROM, loads the next
// image and starts it: no button (README.md has the command and what it needs).
//
// What it shows
//   - Kvasir::USB::Rp::ResetInterfaceWith (chip/rp_common/usb/resetInterface.hpp), one more mixin of
//     the CdcAcm device: a vendor interface whose two requests reboot the chip, into BOOTSEL or into
//     the application. The USB interrupt serves them, so they work while the main loop hangs
//   - its callbacks, here Guard::plannedReset(): on the RP2350 the boot ROM's reboot is a watchdog
//     timeout, and a reboot the PC asked for must not count as a hang at the boot guard
//   - the serial string picotool finds the board by after the reboot: it asks the device in BOOTSEL
//     for the same one, and that is what Kvasir::serialNumberString() returns
//   - Kvasir::Runtime::Standard, the runtime a product starts with (164_runtime_standard): a
//     firmware made from a template adds the Usb entry and what it is made of
//   - text for a reader that may not be there: a line that cannot go out is dropped, nothing waits
#include "Board.hpp"
#include "Periodic.hpp"

#include <chip/rp_common/SerialNumber.hpp>
#include <chrono>
#include <cmake_git_version/version.hpp>
#include <cstddef>
#include <cstdint>
#include <kvasir/Devices/USB/CdcAcm.hpp>
#include <kvasir/Runtime/Standard.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/StaticString.hpp>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

// Change this, build, load: the port shows the new text.
constexpr std::string_view greeting = "hello";

using Clock   = HW::SystickClock;
using Runtime = Kvasir::Runtime::Standard<Clock>;

// Raspberry Pi's vendor id with the Pico SDK's CDC product id: without --vid / --pid picotool asks
// only 2e8a:0009 and 2e8a:000a for a reset interface, and its udev rules cover both. 0009 is taken
// by the Kvasir debug probe.
struct UsbConfig {
    static constexpr auto manufacturerString = "Kvasir examples";
    static constexpr auto productString      = CMakeGitVersion::Target::Name;
    static constexpr auto serialNumberString = []() { return Kvasir::serialNumberString(); };
    static constexpr auto productVersionBcd  = 0x0100;
    static constexpr auto vendorId           = 0x2e8a;
    static constexpr auto productId          = 0x000a;
};

/// Runs in the USB interrupt, right before the reboot the PC asked for.
struct PlannedReset {
    void operator()() const { Runtime::Guard::plannedReset(); }
};

// The five parameters a device's mixin list hands over; the callbacks: before BOOTSEL, before a
// restart of the application.
template<typename C, typename Cfg, typename D, std::size_t I, std::size_t E>
using ResetInterface
  = Kvasir::USB::Rp::ResetInterfaceWith<C, Cfg, D, I, E, PlannedReset, PlannedReset>;

using Usb = Kvasir::USB::CdcAcm<HW::UsbBackend, Clock, UsbConfig, ResetInterface>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Runtime,   // fault handler, stack protector, boot guard,
                                                    // boot report
                                         HW::LedPinConfig,
                                         Usb>;

int main() {
    HW::logBoardBanner();
    UC_LOG_I("238_usb_dev_loop: VID {:#06x} PID {:#06x} serial {}",
             UsbConfig::vendorId,
             UsbConfig::productId,
             Kvasir::serialNumberView());

    HW::Every<Clock> second{1s};
    while(true) {
        if(second.due()) {
            apply(toggle(HW::Pin::led{}));

            auto const up
              = std::chrono::duration_cast<std::chrono::seconds>(Clock::now().time_since_epoch());
            Kvasir::StaticString<192> line{};
            line.put(greeting);
            line.put(" from ");
            line.put(CMakeGitVersion::fullVersion);
            line.put(", up ");
            line.putUint(static_cast<std::uint32_t>(up.count()));
            line.put(" s\r\n");
            // no reader, or one that stopped reading: this line is lost, the next one tries again
            if(Usb::isSendReady()) {
                (void)Usb::send(std::as_bytes(std::span{std::string_view{line}}));
            }
        }

        // What comes in is thrown away. A terminal in its default mode echoes every line back to the
        // board, and a full receive buffer would make the PC wait, on closing the port as well.
        std::byte in{};
        (void)Usb::getRecvBuffer().popInto(in);

        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
