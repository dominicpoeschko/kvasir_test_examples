// 231_usb_bulk_sessions: a USB vendor bulk interface (kvasir_devices SimpleBulk) with a session protocol of its own -
// begun by a vendor request after the host restarted the interface, kept by the host's `alive`, ended by the host's
// `close` or by the board's halt of both endpoints when the host went quiet. A host tool (host/main.cpp, built in the
// host test tree as usb_sessions_host, libusb) runs five sessions and judges what it reads; the board judges what it
// saw: USBSESS|DONE|ok=..|fail=.. in the log, USBSESS|HOST|PASS and exit code 0 from the tool.
//
// What it shows
//   - SimpleBulk::newSession(): at the vendor `open`, inside the USB interrupt, what the session before left is gone -
//     the answers queued for the host and not read, the messages received and not yet served - while the OUT
//     endpoint stays armed with its toggle (the host writes the moment the request is acknowledged)
//   - SimpleBulk::halt(): both endpoints STALL every transfer of the host until it restarts the interface; the host's
//     SET_INTERFACE (SimpleBulk's restart: the toggles at DATA0, the halt ended, what was queued dropped) and a new
//     `open` bring it back - how a device tells a host that what it began is over
//   - a mixin without an interface of its own (SessionRequests): vendor requests to interface 0 answered in the
//     interrupt, counted in atomics the loop reads
//   - framed messages: each send() one transfer the host reads whole (12 B Pongs), the host's 8 B Pings out of the
//     receive queue
#include "Board.hpp"
#include "Periodic.hpp"
#include "Wire.hpp"

#include <array>
#include <atomic>
#include <chip/rp_common/SerialNumber.hpp>
#include <chrono>
#include <cmake_git_version/version.hpp>
#include <cstddef>
#include <cstdint>
#include <kvasir/Devices/USB/Device.hpp>
#include <kvasir/Devices/USB/Mixins.hpp>
#include <kvasir/Devices/USB/SimpleBulk.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <span>
#include <string_view>
#include <utility>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

struct UsbConfig {
    static constexpr auto manufacturerString = "Kvasir examples";
    static constexpr auto productString
      = CMakeGitVersion::Target::Name;   // the tool finds the device by it
    static constexpr auto serialNumberString = []() { return Kvasir::serialNumberString(); };
    static constexpr auto productVersionBcd  = 0x0100;
    static constexpr auto vendorId           = UsbSessions::vendorId;
    static constexpr auto productId          = UsbSessions::productId;
    // framed: the send buffer holds the largest message, the ring two of them; Pings wait in the receive queue
    static constexpr std::size_t sendBufferSize = UsbSessions::pongBytes;
    static constexpr std::size_t recvBufferSize = 256;
};

namespace {
/// The session's requests (Wire.hpp), as the interrupt sees them: the loop reads the counts. Every count is written in
/// the interrupt only.
template<typename ClockT,
         typename Config,
         typename Derived,
         std::size_t FirstInterfaceNumber,
         std::size_t FirstEndpointNumber>
struct SessionRequests {
private:
    friend Derived;
    friend struct Kvasir::USB::MixinTraits;

    using SetupPacket = Kvasir::USB::SetupPacket;

    static constexpr std::size_t              interfaceCount = 0;
    static constexpr std::size_t              endpointCount  = 0;
    static constexpr std::array<std::byte, 0> interfaceDescriptor{};

    static inline std::atomic<std::uint32_t> begun_{};   // opens since the start
    static inline std::atomic<std::uint32_t>
      name_{};   // the last open's wValue: the host's session number
    static inline std::atomic<std::uint32_t> closed_{};   // the open whose session the host closed
    static inline std::atomic<std::uint32_t> closedRead_{};   // the Pongs the host read in it
    static inline std::atomic<std::uint32_t> heard_{};
    static inline std::atomic<std::uint32_t> done_{};       // `done` requests since the start
    static inline std::atomic<std::uint32_t> failures_{};   // the last one's wValue

    static bool setupPacketRequestCallback(SetupPacket const& pkt) {
        if(pkt.bmRequestType != UsbSessions::requestType
           || pkt.wIndex != UsbSessions::interfaceNumber || pkt.wLength != 0)
        {
            return false;
        }
        switch(static_cast<UsbSessions::Request>(std::to_underlying(pkt.bRequest))) {
        case UsbSessions::Request::open:
            // the session before ends here: nothing it left reaches the next one (SimpleBulk.hpp newSession)
            Derived::template Function<1>::newSession();
            name_.store(pkt.wValue, std::memory_order_relaxed);
            begun_.store(begun_.load(std::memory_order_relaxed) + 1, std::memory_order_release);
            break;
        case UsbSessions::Request::close:
            closedRead_.store(pkt.wValue, std::memory_order_relaxed);
            closed_.store(begun_.load(std::memory_order_relaxed), std::memory_order_release);
            break;
        case UsbSessions::Request::alive:
            heard_.store(heard_.load(std::memory_order_relaxed) + 1, std::memory_order_release);
            break;
        case UsbSessions::Request::done:
            failures_.store(pkt.wValue, std::memory_order_relaxed);
            done_.store(done_.load(std::memory_order_relaxed) + 1, std::memory_order_release);
            break;
        default: return false;
        }
        Derived::acknowledgeSetupRequest();
        return true;
    }

public:
    [[nodiscard]] static std::uint32_t begun() { return begun_.load(std::memory_order_acquire); }

    /// The host's number of the session the last open began (read behind begun()).
    [[nodiscard]] static std::uint32_t name() { return name_.load(std::memory_order_relaxed); }

    [[nodiscard]] static std::uint32_t closed() { return closed_.load(std::memory_order_acquire); }

    [[nodiscard]] static std::uint32_t closedRead() {
        return closedRead_.load(std::memory_order_acquire);
    }

    [[nodiscard]] static std::uint32_t heard() { return heard_.load(std::memory_order_acquire); }

    [[nodiscard]] static std::uint32_t done() { return done_.load(std::memory_order_acquire); }

    [[nodiscard]] static std::uint32_t failures() {
        return failures_.load(std::memory_order_relaxed);
    }
};

template<typename ClockT, typename Config, typename Derived, std::size_t I, std::size_t E>
using Data = Kvasir::USB::SimpleBulk::
  Mixin<ClockT, Config, Derived, I, E, true, true, UsbSessions::interfaceProtocol>;
}   // namespace

using Usb      = Kvasir::USB::Device<HW::UsbBackend,
                                     Clock,
                                     UsbConfig,
                                     Kvasir::USB::DeviceClass::miscellaneous,
                                     Kvasir::USB::DeviceClass::commonClass,
                                     UsbSessions::interfaceNumber,
                                     1,
                                     SessionRequests,
                                     Data>;
using Requests = Usb::Function<0>;
using Bulk     = Usb::Function<1>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Usb>;

namespace {
/// What the host has to take an answer within: a host that stops reading must not hang the board.
constexpr auto sendTimeout = 200ms;

/// One session as the board saw it.
struct Session {
    std::uint32_t open{};     // which open began it (Requests::begun())
    std::uint32_t number{};   // the host's number for it (the open's wValue): every Ping names it
    std::uint32_t answered{};
    std::uint32_t
      foreign{};   // Pings that named another session: what newSession() must make impossible
    std::uint32_t unsent{};
    bool          halted{};
};

bool sendPong(UsbSessions::Pong const& pong) {
    auto const bytes    = UsbSessions::bytesOf(pong);
    auto const deadline = Clock::now() + sendTimeout;
    while(Clock::now() < deadline) {
        if(!Usb::isConfigured()) { return false; }
        if(Bulk::isSendReady() && Bulk::send(std::span<std::byte const>{bytes})) { return true; }
    }
    return false;
}

struct Judge {
    std::uint32_t sessions{};
    std::uint32_t endedByHost{};
    std::uint32_t endedByBoard{};
    std::uint32_t
      superseded{};   // a new open while the session ran: what it left must not reach the next
    std::uint32_t foreign{};
    std::uint32_t countsWrong{};
};

void ended(Session const&   s,
           std::string_view how,
           Judge&           judge) {
    UC_LOG_I("USBSESS|END|session {}|{}|{} answered|{} Pings of another session|{} not sent",
             s.number,
             how,
             s.answered,
             s.foreign,
             s.unsent);
    judge.foreign += s.foreign;
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I(
      "USBSESS|START|vendor bulk interface {}, {} sessions planned, alive every {}, a session "
      "unheard for {} "
      "ends by a halt",
      UsbSessions::interfaceNumber,
      UsbSessions::plannedSessions,
      UsbSessions::aliveEvery,
      UsbSessions::unheardEnds);

    Session                                       session{};
    Judge                                         judge{};
    std::uint32_t                                 closedSeen = 0;
    std::uint32_t                                 heardSeen  = 0;
    std::uint32_t                                 doneSeen   = 0;
    auto                                          lastHeard  = Clock::now();
    std::array<std::byte, UsbSessions::pingBytes> ping{};
    std::size_t                                   pingFill = 0;
    HW::Every<Clock>                              blink{500ms};

    while(true) {
        // a new open: the session before is over (closed by the host, halted by the board, or superseded)
        if(std::uint32_t const begun = Requests::begun(); begun != session.open) {
            if(session.open != 0 && closedSeen != session.open && !session.halted) {
                ended(session, "superseded by a new open", judge);
                ++judge.superseded;
            }
            session = Session{.open = begun, .number = Requests::name()};
            pingFill
              = 0;   // newSession() dropped the queue: a half Ping of the session before is gone with it
            ++judge.sessions;
            lastHeard = Clock::now();
            UC_LOG_I("USBSESS|OPEN|session {}", session.number);
        }
        if(std::uint32_t const closed = Requests::closed(); closed != closedSeen) {
            closedSeen        = closed;
            auto const read   = Requests::closedRead();
            bool const counts = closed == session.open && read == session.answered;
            if(!counts) { ++judge.countsWrong; }
            ended(session,
                  counts ? "closed by the host, every answer read"
                         : "closed by the host, COUNTS DIFFER",
                  judge);
            ++judge.endedByHost;
        }
        if(std::uint32_t const heard = Requests::heard(); heard != heardSeen) {
            heardSeen = heard;
            lastHeard = Clock::now();
        }

        bool const open = session.open != 0 && closedSeen != session.open && !session.halted;
        std::byte  in{};
        while(open && Bulk::getRecvBuffer().popInto(in)) {
            ping[pingFill++] = in;
            lastHeard        = Clock::now();
            if(pingFill != ping.size()) { continue; }
            pingFill       = 0;
            auto const got = UsbSessions::pingOf(ping);
            if(got.session != session.number) {
                ++session.foreign;
                continue;
            }
            if(sendPong(UsbSessions::answer(got))) {
                ++session.answered;
            } else {
                ++session.unsent;
            }
        }

        if(open && Clock::now() - lastHeard > UsbSessions::unheardEnds) {
            Bulk::halt();
            session.halted = true;
            ++judge.endedByBoard;
            ended(session, "the host went quiet: both endpoints halted", judge);
        }

        if(std::uint32_t const done = Requests::done(); done != doneSeen) {
            doneSeen                         = done;
            std::uint32_t const hostFailures = Requests::failures();
            bool const          planned      = judge.sessions == UsbSessions::plannedSessions;
            bool const          oneHalt      = judge.endedByBoard == 1;
            bool const          clean        = judge.foreign == 0 && judge.countsWrong == 0;
            bool const          hostOk       = hostFailures == 0;
            unsigned const      ok
              = (planned ? 1U : 0U) + (oneHalt ? 1U : 0U) + (clean ? 1U : 0U) + (hostOk ? 1U : 0U);
            UC_LOG_I(
              "USBSESS|JUDGE|{} sessions ({} planned)|{} closed by the host|{} halted by the "
              "board|{} superseded|"
              "{} foreign Pings|{} counts differ|the host's failures {}",
              judge.sessions,
              UsbSessions::plannedSessions,
              judge.endedByHost,
              judge.endedByBoard,
              judge.superseded,
              judge.foreign,
              judge.countsWrong,
              hostFailures);
            UC_LOG_I("USBSESS|DONE|ok={}|fail={}", ok, 4U - ok);
            judge = Judge{};   // the tool's next run is judged on its own
        }

        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
