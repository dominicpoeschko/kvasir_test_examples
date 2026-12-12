// 25_usb_serial: the board as a USB serial port (CDC-ACM) with a small command line on it:
// `help`, `id`, `led on|off|toggle`, `temp`, `uptime`, `reboot`, `bootsel`. The Kvasir take
// on pico-examples' hello_usb, plus what a real device does with the port.
//
// What it shows
//   - Kvasir::USB::CdcAcm<HW::UsbBackend, Clock, Config>: kvasir_devices' USB device with the
//     CDC-ACM class on the chip's controller (the board header names the backend), one
//     Startup-list entry; the host binds its stock driver (Raspberry Pi's VID and the Pico
//     SDK's CDC PID), no driver file needed
//   - the receive queue (getRecvBuffer().popInto) and bounded sends (isSendReady, send);
//     one place, say(), states what happens to a reply the host does not take
//   - the chip's serial number as the USB serial string, so two boards are told apart
//   - Kvasir::Bootrom::resetToUsbBoot(): into the bootrom's mass-storage mode from software, the way
//     a firmware update usually starts; Kvasir::Bootrom::reboot() for a plain restart
//   - a reply assembled in a Kvasir::StaticString (put, putUint), the die temperature as
//     signed tenths of a degree (HW::Adc::toDeciCelsius) so a cold board prints "-3.2"
#include "AdcChannels.hpp"
#include "Board.hpp"
#include "Buses.hpp"
#include "Units.hpp"

#include <array>
#include <chip/rp_common/BootromReboot.hpp>
#include <chip/rp_common/SerialNumber.hpp>
#include <chrono>
#include <cmake_git_version/version.hpp>
#include <cstddef>
#include <cstdint>
#include <kvasir/Devices/USB/CdcAcm.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/StaticString.hpp>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;
using Adc   = Kvasir::ADC::ADCBase<HW::AdcConfig<true>>;   // the temperature sensor only

struct UsbConfig {
    static constexpr auto manufacturerString = "Kvasir examples";
    static constexpr auto productString      = CMakeGitVersion::Target::Name;
    static constexpr auto serialNumberString = []() { return Kvasir::serialNumberString(); };
    static constexpr auto productVersionBcd  = 0x0100;
    static constexpr auto vendorId           = 0x2e8a;   // Raspberry Pi
    static constexpr auto productId          = 0x000a;   // Pico SDK CDC: the stock driver binds
};

using Usb = Kvasir::USB::CdcAcm<HW::UsbBackend, Clock, UsbConfig>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Adc,
                                         Usb>;

namespace {
/// Bounded sends: a host that stops reading leaves isSendReady() false for ever, and every
/// wait has to end. 500 ms is two orders of magnitude above a full-speed frame. The chunk
/// is what one send() call hands the driver at most.
constexpr auto        sendTimeout = 500ms;
constexpr std::size_t sendChunk   = 4096;

/// What a reply that precedes a reboot gets to leave the port: a few full-speed frames.
constexpr auto replyFlushTime = 20ms;

bool writeAll(std::span<std::byte const> data) {
    auto const deadline = Clock::now() + sendTimeout;
    while(!data.empty()) {
        if(!Usb::isConnected()) { return false; }
        if(Usb::isSendReady()) {
            auto const chunk = data.first(std::min(data.size(), sendChunk));
            if(Usb::send(chunk)) {
                data = data.subspan(chunk.size());
                continue;
            }
        }
        if(Clock::now() > deadline) { return false; }
    }
    return true;
}

bool writeLine(std::string_view s) {
    if(!writeAll(std::as_bytes(std::span{s}))) { return false; }
    static constexpr std::array<std::byte, 2> crlf{std::byte{'\r'}, std::byte{'\n'}};
    return writeAll(crlf);
}

/// Every reply goes out through this. writeLine() says whether the host took the line;
/// the console has no use for the answer: a host that stopped reading must never hang
/// the firmware (writeAll's timeout sees to that), and the only party that could be told
/// about the lost reply is that host. So the result is discarded here, once, on purpose,
/// rather than at nine call sites.
void say(std::string_view line) { (void)writeLine(line); }

/// The console's own state. `writeAll`/`writeLine`/`say` above are stateless -- they go
/// through the Usb static driver -- so only the LED flag and the command handling that
/// reads it live here.
struct Console {
    bool ledOn = false;

    void setLed(bool on) {
        ledOn = on;
        if(on) {
            apply(set(HW::Pin::led{}));
        } else {
            apply(clear(HW::Pin::led{}));
        }
    }

    void handleLine(std::string_view line);
};

void Console::handleLine(std::string_view line) {
    auto const sp  = line.find(' ');
    auto const cmd = line.substr(0, sp);
    auto const arg = sp == std::string_view::npos ? std::string_view{} : line.substr(sp + 1);

    if(cmd == "help") {
        say("help | id | led on|off|toggle | temp | uptime | reboot | bootsel");
    } else if(cmd == "id") {
        Kvasir::StaticString<160> r{};
        r.put("id ");
        r.put(CMakeGitVersion::fullVersion);
        r.put(" serial ");
        r.put(Kvasir::serialNumberView());
        say(std::string_view{r});
    } else if(cmd == "led") {
        if(arg == "on") {
            setLed(true);
        } else if(arg == "off") {
            setLed(false);
        } else if(arg == "toggle") {
            setLed(!ledOn);
        } else {
            say("err led on|off|toggle");
            return;
        }
        say(ledOn ? "led on" : "led off");
    } else if(cmd == "temp") {
        // The sensor's channel is the chip's to say (4 on the A variants, 8 on the RP2350B)
        // and the datasheet's formula lives in common/Units.hpp, in quantities; the reply
        // has no float formatting, so the degrees leave the type system as signed tenths,
        // rounded, and the sign is written on its own: the digits are the magnitude's.
        auto const deci   = HW::Adc::toDeciCelsius(Adc::readOnce<HW::Adc::tempChannel>());
        auto const tenths = static_cast<std::uint32_t>(deci < 0 ? -deci : deci);
        Kvasir::StaticString<48> r{};
        r.put(deci < 0 ? "temp -" : "temp ");
        r.putUint(tenths / 10);
        r.put(".");
        r.putUint(tenths % 10);
        r.put(" C");
        say(std::string_view{r});
    } else if(cmd == "uptime") {
        auto const uptime
          = std::chrono::duration_cast<std::chrono::seconds>(Clock::now().time_since_epoch());
        Kvasir::StaticString<32> r{};
        r.put("uptime ");
        r.putUint(static_cast<std::uint32_t>(uptime.count()));
        r.put(" s");
        say(std::string_view{r});
    } else if(cmd == "reboot") {
        say("rebooting");
        Clock::delay(replyFlushTime);   // let the reply leave
        Kvasir::Bootrom::reboot();
    } else if(cmd == "bootsel") {
        say("entering BOOTSEL: the board reappears as a USB drive");
        Clock::delay(replyFlushTime);
        Kvasir::Bootrom::resetToUsbBoot();
    } else if(!cmd.empty()) {
        say("err unknown command (try help)");
    }
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("25_usb_serial: VID {:#06x} PID {:#06x} serial {}",
             UsbConfig::vendorId,
             UsbConfig::productId,
             Kvasir::serialNumberView());

    Console console{};

    std::array<char, 128> line{};
    std::size_t           len       = 0;
    bool                  overflow  = false;
    bool                  connected = false;

    while(true) {
        bool const nowConnected = Usb::isConnected();
        if(nowConnected != connected) {
            connected = nowConnected;
            UC_LOG_I("usb: host {} the port", connected ? "opened" : "closed");
            if(connected) { say("Kvasir 25_usb_serial: type help"); }
        }

        // Line assembly out of the receive queue. A line that overruns the buffer is
        // dropped whole rather than split into two half-commands.
        std::byte in{};
        if(Usb::getRecvBuffer().popInto(in)) {
            auto const ch = static_cast<char>(in);
            if(ch == '\n' || ch == '\r') {
                if(!overflow && len > 0) {
                    UC_LOG_D("command: {}", std::string_view{line.data(), len});
                    console.handleLine(std::string_view{line.data(), len});
                }
                len      = 0;
                overflow = false;
            } else if(len < line.size()) {
                line[len++] = ch;
            } else {
                overflow = true;
            }
        }

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
