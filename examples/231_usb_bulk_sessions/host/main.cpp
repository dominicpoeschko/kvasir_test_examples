// usb_sessions_host: the PC's end of examples/231_usb_bulk_sessions - five sessions on the board's vendor bulk
// interface through libusb, each judged by what comes back. Built in the host test tree (tests/CMakeLists.txt) when
// libusb-1.0 is found.
//
//   usb_sessions_host [--serial S]
//
//   1. SET_INTERFACE, open, 200 Pings each answered by its Pong, close (200 read)
//   2. SET_INTERFACE, open, 50 Pings answered, then two Pings whose Pongs are never read
//   3. open alone (no SET_INTERFACE): the first Pong read is this session's first, not the one before's left-over -
//      the board's newSession() dropped it; 50 Pings, close (50 read)
//   4. SET_INTERFACE, open, 20 Pings, then quiet (no alive) for 1.5 unheard times: the board halts the interface, the
//      next write STALLs (LIBUSB_ERROR_PIPE)
//   5. SET_INTERFACE (ends the halt on both sides), open, 100 Pings, close (100 read); `done` with the failures
//
// Prints a line per step and USBSESS|HOST|PASS or USBSESS|HOST|FAIL; exit 0 on PASS, 1 on FAIL, 2 without a board.
#include "../Wire.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <libusb.h>
#include <span>
#include <string>
#include <string_view>
#include <thread>

namespace {
using namespace UsbSessions;
using SteadyClock = std::chrono::steady_clock;

constexpr unsigned int transferTimeoutMs = 500;

class Board {
public:
    Board()                        = default;
    Board(Board const&)            = delete;
    Board& operator=(Board const&) = delete;

    ~Board() {
        if(handle_ != nullptr) {
            libusb_release_interface(handle_, interfaceNumber);
            libusb_close(handle_);
        }
        if(context_ != nullptr) { libusb_exit(context_); }
    }

    /// The first device with the example's ids whose interface 0 speaks its protocol (and has `serial`, if given).
    bool open(std::string_view serial) {
        if(libusb_init(&context_) != 0) { return false; }
        libusb_device** list = nullptr;
        auto const      n    = libusb_get_device_list(context_, &list);
        for(ssize_t i = 0; i < n && handle_ == nullptr; ++i) {
            libusb_device_descriptor d{};
            if(libusb_get_device_descriptor(list[i], &d) != 0 || d.idVendor != vendorId
               || d.idProduct != productId)
            {
                continue;
            }
            if(!speaksProtocol(list[i])) { continue; }
            libusb_device_handle* h = nullptr;
            if(libusb_open(list[i], &h) != 0) {
                std::printf(
                  "USBSESS|HOST|a device %04x:%04x that this user may not open (udev rule?)\n",
                  vendorId,
                  productId);
                continue;
            }
            std::array<unsigned char, 64> text{};
            int const                     got
              = libusb_get_string_descriptor_ascii(h, d.iSerialNumber, text.data(), text.size());
            std::string const own{reinterpret_cast<char const*>(text.data()),
                                  got > 0 ? static_cast<std::size_t>(got) : 0U};
            if(!serial.empty() && own != serial) {
                libusb_close(h);
                continue;
            }
            libusb_set_auto_detach_kernel_driver(h, 1);
            if(libusb_claim_interface(h, interfaceNumber) != 0) {
                libusb_close(h);
                continue;
            }
            handle_ = h;
            std::printf("USBSESS|HOST|board %s on bus %d address %d\n",
                        own.c_str(),
                        libusb_get_bus_number(list[i]),
                        libusb_get_device_address(list[i]));
        }
        libusb_free_device_list(list, 1);
        return handle_ != nullptr;
    }

    int request(Request       r,
                std::uint16_t value) {
        lastAlive_ = SteadyClock::now();
        return libusb_control_transfer(handle_,
                                       requestType,
                                       static_cast<std::uint8_t>(r),
                                       value,
                                       interfaceNumber,
                                       nullptr,
                                       0,
                                       transferTimeoutMs);
    }

    /// SET_INTERFACE: the board's restart of the interface, and the host's toggles at DATA0, a halt ended.
    int restart() { return libusb_set_interface_alt_setting(handle_, interfaceNumber, 0); }

    /// An alive when one is due.
    void keepAlive() {
        if(SteadyClock::now() - lastAlive_ >= aliveEvery) { request(Request::alive, 0); }
    }

    int write(Ping const& p) {
        auto      bytes = bytesOf(p);
        int       done  = 0;
        int const rc    = libusb_bulk_transfer(handle_,
                                               outEndpoint,
                                               reinterpret_cast<unsigned char*>(bytes.data()),
                                               static_cast<int>(bytes.size()),
                                               &done,
                                               transferTimeoutMs);
        return rc != 0 ? rc : (done == static_cast<int>(bytes.size()) ? 0 : LIBUSB_ERROR_IO);
    }

    /// One Pong, or the error.
    int read(Pong& out) {
        std::array<std::byte, 64> buffer{};
        int                       done = 0;
        int const rc = libusb_bulk_transfer(handle_,
                                            inEndpoint,
                                            reinterpret_cast<unsigned char*>(buffer.data()),
                                            static_cast<int>(buffer.size()),
                                            &done,
                                            transferTimeoutMs);
        if(rc != 0) { return rc; }
        auto const pong
          = pongOf(std::span<std::byte const>{buffer}.first(static_cast<std::size_t>(done)));
        if(!pong) { return LIBUSB_ERROR_OVERFLOW; }
        out = *pong;
        return 0;
    }

private:
    static bool speaksProtocol(libusb_device* device) {
        libusb_config_descriptor* config = nullptr;
        if(libusb_get_active_config_descriptor(device, &config) != 0) { return false; }
        bool found = false;
        for(int i = 0; i < config->bNumInterfaces; ++i) {
            auto const& alt = config->interface[i].altsetting[0];
            found           = found
                           || (alt.bInterfaceNumber == interfaceNumber
                               && alt.bInterfaceProtocol == interfaceProtocol);
        }
        libusb_free_config_descriptor(config);
        return found;
    }

    libusb_context*         context_{};
    libusb_device_handle*   handle_{};
    SteadyClock::time_point lastAlive_{};
};

struct Run {
    Board&   board;
    unsigned failures{};

    void fail(char const*        step,
              std::string const& what) {
        ++failures;
        std::printf("USBSESS|HOST|FAIL|%s|%s\n", step, what.c_str());
    }

    /// `count` Pings from seq `first` on, each answered by its own Pong. The Pongs read.
    std::uint16_t roundTrips(char const*   step,
                             std::uint32_t session,
                             std::uint32_t first,
                             std::uint32_t count) {
        std::uint16_t read = 0;
        for(std::uint32_t seq = first; seq != first + count; ++seq) {
            board.keepAlive();
            Ping const ping{session, seq};
            if(int const rc = board.write(ping); rc != 0) {
                fail(step, "write of Ping " + std::to_string(seq) + ": " + libusb_error_name(rc));
                return read;
            }
            Pong pong{};
            if(int const rc = board.read(pong); rc != 0) {
                fail(step, "read of Pong " + std::to_string(seq) + ": " + libusb_error_name(rc));
                return read;
            }
            ++read;
            Pong const wanted = answer(ping);
            if(pong.session != wanted.session || pong.seq != wanted.seq
               || pong.check != wanted.check)
            {
                fail(step,
                     "Ping " + std::to_string(session) + "/" + std::to_string(seq)
                       + " answered by Pong " + std::to_string(pong.session) + "/"
                       + std::to_string(pong.seq));
                return read;
            }
        }
        return read;
    }

    void open(char const*   step,
              std::uint32_t session,
              bool          restart) {
        if(restart) {
            if(int const rc = board.restart(); rc != 0) {
                fail(step, std::string{"SET_INTERFACE: "} + libusb_error_name(rc));
            }
        }
        if(int const rc = board.request(Request::open, static_cast<std::uint16_t>(session));
           rc != 0)
        {
            fail(step, std::string{"open: "} + libusb_error_name(rc));
        }
    }

    void close(char const*   step,
               std::uint16_t read) {
        if(int const rc = board.request(Request::close, read); rc != 0) {
            fail(step, std::string{"close: "} + libusb_error_name(rc));
        }
    }
};
}   // namespace

int main(int    argc,
         char** argv) {
    std::string_view serial{};
    for(int i = 1; i < argc; ++i) {
        if(std::string_view{argv[i]} == "--serial" && i + 1 < argc) {
            serial = argv[++i];
        } else {
            std::printf("usage: %s [--serial S]\n", argv[0]);
            return 2;
        }
    }
    Board board{};
    if(!board.open(serial)) {
        std::printf("USBSESS|HOST|no board: %04x:%04x with interface %u protocol 0x%02x\n",
                    vendorId,
                    productId,
                    interfaceNumber,
                    interfaceProtocol);
        return 2;
    }
    Run run{board};
    // this run's session numbers: another run's leftovers never carry them
    auto const base = static_cast<std::uint32_t>(
      (std::chrono::duration_cast<std::chrono::seconds>(SteadyClock::now().time_since_epoch())
         .count()
       % 6000)
      * 10);
    std::uint32_t const s1 = base + 1;
    std::uint32_t const s2 = base + 2;
    std::uint32_t const s3 = base + 3;
    std::uint32_t const s4 = base + 4;
    std::uint32_t const s5 = base + 5;

    run.open("1", s1, true);
    run.close("1", run.roundTrips("1", s1, 0, 200));
    std::printf("USBSESS|HOST|1|session %u|200 Pings answered and closed\n", s1);

    run.open("2", s2, true);
    run.roundTrips("2", s2, 0, 50);
    for(std::uint32_t seq : {50U, 51U}) {
        if(int const rc = board.write(Ping{s2, seq}); rc != 0) {
            run.fail("2", std::string{"write of an unread Ping: "} + libusb_error_name(rc));
        }
    }
    std::this_thread::sleep_for(
      std::chrono::milliseconds{50});   // the board has answered both: its Pongs wait
    std::printf("USBSESS|HOST|2|session %u|50 Pings answered, 2 answers left unread\n", s2);

    run.open("3", s3, false);
    std::uint16_t const read3 = run.roundTrips("3", s3, 0, 50);
    run.close("3", read3);
    if(read3 == 50) {
        std::printf("USBSESS|HOST|3|session %u|no left-over of session %u: 50 Pings answered\n",
                    s3,
                    s2);
    }

    run.open("4", s4, true);
    run.roundTrips("4", s4, 0, 20);
    std::this_thread::sleep_for(unheardEnds + unheardEnds / 2);
    int const stalled = board.write(Ping{s4, 20});
    if(stalled == LIBUSB_ERROR_PIPE) {
        std::printf(
          "USBSESS|HOST|4|session %u|quiet for %lld ms: the next write STALLed (halted)\n",
          s4,
          static_cast<long long>((unheardEnds + unheardEnds / 2).count()));
    } else {
        run.fail("4",
                 std::string{"a write after the quiet: "}
                   + (stalled == 0 ? "accepted" : libusb_error_name(stalled)));
    }
    Pong ignored{};
    if(int const rc = board.read(ignored); rc != LIBUSB_ERROR_PIPE) {
        run.fail("4",
                 std::string{"a read after the quiet: "}
                   + (rc == 0 ? "a Pong" : libusb_error_name(rc)));
    }

    run.open("5", s5, true);
    std::uint16_t const read5 = run.roundTrips("5", s5, 0, 100);
    run.close("5", read5);
    if(read5 == 100) {
        std::printf("USBSESS|HOST|5|session %u|after SET_INTERFACE: 100 Pings answered\n", s5);
    }

    board.request(Request::done, static_cast<std::uint16_t>(run.failures));
    if(run.failures != 0) {
        std::printf("USBSESS|HOST|FAIL|%u failed checks\n", run.failures);
        return 1;
    }
    std::printf("USBSESS|HOST|PASS\n");
    return 0;
}
