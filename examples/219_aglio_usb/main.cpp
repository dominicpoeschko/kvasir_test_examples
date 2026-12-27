// 219_aglio_usb: aglio between two machines. The board is a USB serial port; a host tool (host/main.cpp, built in the
// host test tree as aglio_usb_host) asks for a run, and the board sends one frame per case - every kind of type aglio
// serializes - which the host decodes, compares with the value it builds itself and sends back in its own encoding
// for the board to compare with its value. Two compilers, two instruction sets, two container families (Kvasir's
// static ones here, std:: there), two CRC implementations, one wire. Judged at both ends: AGLIOUSB|DONE|ok=..|fail=..
// in the log, AGLIOUSB|HOST|PASS and exit code 0 from the tool.
//
// What it shows
//   - every type kind aglio serializes, on real hardware and against another machine: every integer width, the
//     character types, std::byte, float and double (a NaN, a negative zero, infinities, a denormal: compared by
//     their bits), enums (scoped, unscoped with an underlying type, 64-bit, over bool, a value without an
//     enumerator), bool, pair, tuple, nested structs, an empty struct, std::chrono durations of several reps and
//     periods, mp-units quantities (an offset unit too), std::optional (nested as well), std::expected (void value
//     too), std::variant (the same type twice), contiguous ranges of numbers (copied at once), ranges of structs,
//     strings, optionals and ranges, std::array of each, maps and sets
//   - the same bytes from Kvasir::StaticContainers (StaticVector / StaticString / StaticMap / StaticSet) here and
//     from std::vector / std::string / std::map / std::set on the host: the tool compares each frame byte for byte
//     with what it packs
//   - what comes back is read on the board: the host's encoding of each case, behind noise and a damaged copy of the
//     frame for some, and for the bool cases with bytes that are neither 0 nor 1 where a bool is read (each is true)
//   - aglio::Packager with the SDK's CRC here and a bit-by-bit CRC there; every case's largest frame proven at
//     compile time to fit (requireAlwaysFits)
//   - a Hello that says which wire it speaks: aglio::Constant<"AGLI"> (a frame with other bytes there does not read
//     as one) and aglio::shapeHashV of the whole wire, pinned in Wire.hpp, so a host built from another Wire.hpp or
//     another aglio is told apart before the first case
//   - the receive side on aglio::Inbox: bytes in at the back, frames out at the front, what is no frame dropped on the
//     way; the frame sizes from Packager::packedSize
//   - a protocol's logic kept free of the hardware (Device.hpp): the tool runs it against itself as a ctest
#include "Board.hpp"
#include "Device.hpp"
#include "Periodic.hpp"
#include "Wire.hpp"

#include <array>
#include <chip/rp_common/SerialNumber.hpp>
#include <chrono>
#include <cmake_git_version/version.hpp>
#include <cstddef>
#include <cstdint>
#include <kvasir/Devices/USB/CdcAcm.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/ContainerFamily.hpp>
#include <kvasir/Util/Crc.hpp>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

struct UsbConfig {
    static constexpr auto manufacturerString = "Kvasir examples";
    static constexpr auto productString
      = CMakeGitVersion::Target::Name;   // the host tool finds the port by it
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
                                         Usb>;

namespace {
/// The board's containers: the SDK's family (fixed capacity, no heap); the wire does not know the host's are std.
/// A type of this file's own, so every instantiation over it keeps internal linkage: naming Kvasir::StaticContainers
/// directly made them linkonce and cost 120-144 B of .text.
struct Containers : Kvasir::StaticContainers {};

using Crc      = Kvasir::Crc::Calc<Kvasir::Crc::Crc16Ccitt<>>;
using W        = AglioUsb::Wire<Containers>;
using Packager = aglio::Packager<AglioUsb::Protocol<Crc>>;

// The host computes the same CRC with a loop of its own; both are held to the catalogue's check value.
constexpr std::array<std::byte, 9> checkInput{std::byte{'1'},
                                              std::byte{'2'},
                                              std::byte{'3'},
                                              std::byte{'4'},
                                              std::byte{'5'},
                                              std::byte{'6'},
                                              std::byte{'7'},
                                              std::byte{'8'},
                                              std::byte{'9'}};
static_assert(Crc::calc(checkInput) == 0x29B1,
              "CRC-16/IBM-3740's check value");

/// The board's report of a run, as log lines.
struct Log {
    static void started(std::uint64_t shape) {
        UC_LOG_I("AGLIOUSB|START|{} cases|shape {:#x}", AglioUsb::caseCount, shape);
    }

    static void otherShape(std::uint64_t theirs,
                           std::uint64_t own) {
        UC_LOG_W("AGLIOUSB|HELLO|the host speaks shape {:#x}, this board {:#x}: no run",
                 theirs,
                 own);
    }

    static void caseDone(std::uint16_t    number,
                         std::string_view name,
                         std::size_t      bytesSent,
                         bool             good) {
        UC_LOG_I("AGLIOUSB|CASE|{}|{}|{} B sent|the host's encoding read back: {}",
                 number,
                 name,
                 bytesSent,
                 good ? std::string_view{"ok"} : std::string_view{"MISMATCH"});
    }

    static void done(W::Summary const& summary) {
        UC_LOG_I("AGLIOUSB|DONE|ok={}|fail={}|received={} B|sent={} B",
                 summary.ok,
                 summary.fail,
                 summary.bytesReceived,
                 summary.bytesSent);
    }

    static void aborted(std::uint16_t atCase) {
        UC_LOG_W("AGLIOUSB|ABORT|at case {}: the host went quiet or did not take the bytes",
                 atCase);
    }

    static void dropped(std::size_t bytes) {
        UC_LOG_W("AGLIOUSB|DROP|{} B that made no frame", bytes);
    }
};

using Device = AglioUsb::Device<Containers, Crc, Log>;

// Every case at its largest - every static vector full, every optional there, the widest alternative - fits one
// frame, and one frame fits the buffers: a type that grew past either fails here, not as a refused pack on the board.
static_assert(Packager::requireAlwaysFits<W::Frame>());
static_assert(Packager::maxPackedSize<W::Frame> <= Device::frameBytes);

/// What the host has to take within: a host that stops reading must not hang the board.
constexpr auto sendTimeout = 500ms;
/// A run the host does not go on with is given up after this.
constexpr auto quietTimeout = 3s;

bool writeAll(std::span<std::byte const> data) {
    auto const deadline = Clock::now() + sendTimeout;
    while(!data.empty()) {
        if(!Usb::isConnected()) { return false; }
        if(Usb::isSendReady() && Usb::send(data)) { return true; }
        if(Clock::now() > deadline) { return false; }
    }
    return true;
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I("219_aglio_usb: {} cases for a host on the USB serial port (aglio_usb_host)",
             AglioUsb::caseCount);

    Device           device{};
    std::uint32_t    wipes        = 0;
    std::uint32_t    wipesRefused = 0;
    auto             lastBytes    = Clock::now();
    HW::Every<Clock> blink{500ms};
    while(true) {
        std::array<std::byte, 64> chunk{};
        std::size_t               count = 0;
        std::byte                 in{};
        while(count != chunk.size() && Usb::getRecvBuffer().popInto(in)) { chunk[count++] = in; }

        if(count != 0) {
            lastBytes = Clock::now();
            device.feed(std::span<std::byte const>{chunk}.first(count), writeAll);
            // what was read is zeroed where it lay - the receive queue, the controller's buffers - as a protocol whose
            // requests carry secrets does; refused while a packet waits in the controller (the next chunk wipes it)
            (Usb::wipeReceived() ? wipes : wipesRefused) += 1;
            if(!device.active() && wipes + wipesRefused != 0) {
                UC_LOG_I("AGLIOUSB|WIPE|{} wipes of what was read|{} refused, a packet waiting",
                         wipes,
                         wipesRefused);
                wipes        = 0;
                wipesRefused = 0;
            }
        } else if(device.active() && Clock::now() - lastBytes > quietTimeout) {
            device.abort();
        }

        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
