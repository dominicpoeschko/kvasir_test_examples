// aglio_usb_host: the PC's end of 219_aglio_usb. Opens the board's USB serial port, says Hello, and for every case the
// board sends: decodes it, compares it with the value this end builds itself, compares the frame's bytes with the
// bytes this end packs for the same value, and sends that encoding back for the board to judge. Exit code 0 when
// both ends agree on every case and on every byte counted.
//
//   aglio_usb_host                 the first port whose name has "219_aglio_usb" in it (/dev/serial/by-id)
//   aglio_usb_host --port /dev/ttyACM0
//   aglio_usb_host --loopback      no board: the board's own logic (../Device.hpp) at the other end, fed a few bytes
//                                  at a time - the tool's ctest
//
// What it puts on the line on purpose: a few bytes of noise and a damaged copy of a frame in front of some echoes
// (the board has to find the good frame behind them), and the bools of the two bool cases as bytes that are neither
// 0 nor 1 (the board has to read each as true).
#include "../Device.hpp"
#include "../Wire.hpp"

#include <aglio/inbox.hpp>
#include <aglio/packager.hpp>
#include <aglio/serializer.hpp>
#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <format>
#include <map>
#include <optional>
#include <poll.h>
#include <print>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <termios.h>
#include <unistd.h>
#include <variant>
#include <vector>

namespace AglioUsbHost {
/// What sits where a Hello would, but starts with other magic bytes: a Hello's layout, so its frame is a Hello's but for
/// those four bytes (glaze reflects it: a named namespace).
struct ForeignHello {
    aglio::Constant<"AGLX"> magic{};
    std::uint64_t           shape{};
};

using ForeignFrame = std::variant<ForeignHello>;   // index 0, as the Hello's
}   // namespace AglioUsbHost

namespace {
using AglioUsbHost::ForeignFrame;
using AglioUsbHost::ForeignHello;

/// The host's containers: the wire does not know the difference to the board's static ones.
struct StdContainers {
    template<typename T, std::size_t>
    using Vector = std::vector<T>;
    template<std::size_t>
    using String = std::string;
    template<typename K, typename V, std::size_t>
    using Map = std::map<K, V>;
    template<typename K, std::size_t>
    using Set = std::set<K>;
};

/// CRC-16/IBM-3740 (polynomial 0x1021, start 0xFFFF, nothing reflected), bit by bit: not the board's table.
struct Crc16 {
    using type = std::uint16_t;

    static constexpr type calc(std::span<std::byte const> data) {
        std::uint16_t crc{0xFFFF};
        for(auto const b : data) {
            crc = static_cast<std::uint16_t>(crc ^ (std::to_integer<std::uint16_t>(b) << 8U));
            for(int bit = 0; bit != 8; ++bit) {
                bool const top = (crc & 0x8000U) != 0;
                crc            = static_cast<std::uint16_t>(crc << 1U);
                if(top) { crc ^= 0x1021U; }
            }
        }
        return crc;
    }
};

constexpr std::array<std::byte, 9> checkInput{std::byte{'1'},
                                              std::byte{'2'},
                                              std::byte{'3'},
                                              std::byte{'4'},
                                              std::byte{'5'},
                                              std::byte{'6'},
                                              std::byte{'7'},
                                              std::byte{'8'},
                                              std::byte{'9'}};
static_assert(Crc16::calc(checkInput) == 0x29B1,
              "the catalogue's check value of CRC-16/IBM-3740");

using W        = AglioUsb::Wire<StdContainers>;
using Hostile  = AglioUsb::Wire<StdContainers, std::uint8_t>;   // bools as bytes: the same wire
using Packager = aglio::Packager<AglioUsb::Protocol<Crc16>>;
using Bytes    = std::vector<std::byte>;
using Inbox    = aglio::Inbox<Packager, Bytes>;

// the board's static containers and this end's std ones: one shape (the board compiles against the same pin)
static_assert(W::shape == AglioUsb::wireShape,
              "the host's containers give the wire another shape");

/// Noise in front of every fifth echo.
constexpr bool noiseBefore(std::uint16_t number) { return number % 5 == 2; }

struct Host {
    bool verbose{};

    Inbox                     received{};
    std::uint16_t             next{};
    std::uint16_t             valuesRight{};
    std::uint16_t             bytesSame{};
    std::uint32_t             bytesReceived{};
    std::uint32_t             bytesSent{};
    std::uint32_t             noiseBytes{};
    std::optional<W::Summary> summary{};

    template<typename Out>
    bool start(Out&& out) {
        Bytes          frame;
        W::Frame const hello{
          W::Hello{.magic = {}, .shape = W::shape}
        };
        if(!Packager::pack(frame, hello)) { return false; }
        bytesSent += static_cast<std::uint32_t>(frame.size());
        return out(std::span<std::byte const>{frame});
    }

    template<typename Out>
    bool feed(std::span<std::byte const> bytes,
              Out&&                      out) {
        bytesReceived += static_cast<std::uint32_t>(bytes.size());
        received.append(bytes);   // a std::vector: it takes them all

        while(true) {
            W::Frame   frame;
            auto const result = received.unpack(frame);
            if(!result) { return true; }   // what is no frame the inbox dropped already
            if(auto const* sent = std::get_if<W::Case>(&frame)) {
                if(!judgeAndEcho(*sent, received.pending().first(result->consumed), out)) {
                    return false;
                }
            } else if(auto const* verdict = std::get_if<W::Summary>(&frame)) {
                summary = *verdict;
            }
        }
    }

    [[nodiscard]] bool passed() const {
        return summary && summary->ok == AglioUsb::caseCount && summary->fail == 0
            && valuesRight == AglioUsb::caseCount && bytesSame == AglioUsb::caseCount
            && summary->bytesReceived == bytesSent && summary->bytesSent == bytesReceived;
    }

    void report() const {
        std::println(
          "host:  {} of {} values as built here, {} of {} frames byte for byte as packed here",
          valuesRight,
          AglioUsb::caseCount,
          bytesSame,
          AglioUsb::caseCount);
        std::println("host:  {} B sent ({} B of them noise), {} B received",
                     bytesSent,
                     noiseBytes,
                     bytesReceived);
        if(summary) {
            std::println("board: ok={} fail={}, {} B received, {} B sent",
                         summary->ok,
                         summary->fail,
                         summary->bytesReceived,
                         summary->bytesSent);
        } else {
            std::println("board: no summary - the run stopped at case {}", next);
            auto const left = received.pending();
            if(!left.empty()) {
                std::println(
                  "host:  {} B left that make no frame this end can read (a type whose size "
                  "differs "
                  "between the two machines looks like this):",
                  left.size());
                std::string hex;
                for(auto const byte : left.first(std::min<std::size_t>(left.size(), 96))) {
                    hex += std::format("{:02x} ", std::to_integer<unsigned>(byte));
                }
                std::println("       {}", hex);
            }
        }
        std::println("AGLIOUSB|HOST|{}", passed() ? "PASS" : "FAIL");
    }

private:
    template<typename Out>
    bool judgeAndEcho(W::Case const&             sent,
                      std::span<std::byte const> itsBytes,
                      Out&&                      out) {
        std::uint16_t const number = next;
        if(number >= AglioUsb::caseCount) { return false; }
        W::Message const expected = W::sample(number);

        // this end's encoding of the same case: what the board's frame has to be, byte for byte
        Bytes          mine;
        W::Frame const value{
          W::Case{.number = number, .message = expected}
        };
        if(!Packager::pack(mine, value)) { return false; }

        bool const right = sent.number == number && sent.message == expected;
        bool const same  = std::ranges::equal(itsBytes, mine);
        valuesRight      = static_cast<std::uint16_t>(valuesRight + (right ? 1 : 0));
        bytesSame        = static_cast<std::uint16_t>(bytesSame + (same ? 1 : 0));
        if(verbose || !right || !same) {
            std::println("{:2} {:<17} {:3} B  value {}  bytes {}",
                         number,
                         AglioUsb::caseNames[number],
                         itsBytes.size(),
                         right ? "ok" : "WRONG",
                         same ? "same" : "DIFFERENT");
        }

        Bytes echo;
        if(noiseBefore(number)) {
            // junk, half a start marker, and this frame with one bit of its last CRC byte flipped
            for(auto const b : {0x00, 0x13, 0xAA, 0x37}) {
                echo.push_back(static_cast<std::byte>(b));
            }
            echo.insert(echo.end(), mine.begin(), mine.end());
            echo.back() ^= std::byte{0x01};
            noiseBytes += static_cast<std::uint32_t>(echo.size());
        }
        if(AglioUsb::isBoolCase(number)) {
            // the same frame with its bools as bytes: 2, 0xFF and 0x80 where the board reads a bool
            Hostile::Frame const bytesForBools{
              Hostile::Case{.number = number, .message = Hostile::sample(number)}
            };
            if(!aglio::Packager<AglioUsb::Protocol<Crc16>>::pack(echo, bytesForBools)) {
                return false;
            }
        } else {
            echo.insert(echo.end(), mine.begin(), mine.end());
        }
        bytesSent += static_cast<std::uint32_t>(echo.size());
        ++next;
        return out(std::span<std::byte const>{echo});
    }
};

// ---- the port --------------------------------------------------------------------------------------------------------
struct Port {
    int fd{-1};

    Port()                       = default;
    Port(Port const&)            = delete;
    Port& operator=(Port const&) = delete;
    Port(Port&&)                 = delete;
    Port& operator=(Port&&)      = delete;

    ~Port() {
        if(fd >= 0) { ::close(fd); }
    }

    bool open(std::string const& path) {
        fd = ::open(path.c_str(), O_RDWR | O_NOCTTY | O_CLOEXEC);
        if(fd < 0) {
            std::println(stderr, "cannot open {}: {}", path, std::strerror(errno));
            return false;
        }
        termios tio{};
        if(::tcgetattr(fd, &tio) != 0) { return false; }
        ::cfmakeraw(&tio);   // bytes as they are: no echo, no line discipline, no translation
        tio.c_cc[VMIN]  = 0;
        tio.c_cc[VTIME] = 0;
        if(::tcsetattr(fd, TCSANOW, &tio) != 0) { return false; }
        return ::tcflush(fd, TCIOFLUSH) == 0;
    }

    [[nodiscard]] bool write(std::span<std::byte const> bytes) const {
        while(!bytes.empty()) {
            auto const n = ::write(fd, bytes.data(), bytes.size());
            if(n < 0) {
                if(errno == EINTR || errno == EAGAIN) { continue; }
                std::println(stderr, "write: {}", std::strerror(errno));
                return false;
            }
            bytes = bytes.subspan(static_cast<std::size_t>(n));
        }
        return true;
    }

    /// What arrived within `wait`, possibly nothing.
    [[nodiscard]] std::optional<Bytes> read(std::chrono::milliseconds wait) const {
        pollfd p{.fd = fd, .events = POLLIN, .revents = 0};
        if(::poll(&p, 1, static_cast<int>(wait.count())) < 0) { return std::nullopt; }
        Bytes bytes(4096);
        if((p.revents & POLLIN) == 0) {
            bytes.clear();
            return bytes;
        }
        auto const n = ::read(fd, bytes.data(), bytes.size());
        if(n < 0) { return std::nullopt; }
        bytes.resize(static_cast<std::size_t>(n));
        return bytes;
    }
};

std::optional<std::string> findPort() {
    std::filesystem::path const byId{"/dev/serial/by-id"};
    std::error_code             ec;
    for(auto const& entry : std::filesystem::directory_iterator{byId, ec}) {
        if(entry.path().filename().string().contains("219_aglio_usb")) {
            return entry.path().string();
        }
    }
    return std::nullopt;
}

int runOnPort(std::string const& path,
              bool               verbose) {
    using namespace std::chrono_literals;
    Port port;
    if(!port.open(path)) { return 2; }
    std::println("port {}, wire shape {:#x}", path, W::shape);

    Host       host{.verbose = verbose};
    auto const send = [&port](std::span<std::byte const> bytes) { return port.write(bytes); };
    if(!host.start(send)) { return 2; }

    auto const deadline = std::chrono::steady_clock::now() + 20s;
    while(!host.summary && std::chrono::steady_clock::now() < deadline) {
        auto const bytes = port.read(100ms);
        if(!bytes) {
            std::println(stderr, "read: {}", std::strerror(errno));
            return 2;
        }
        if(!bytes->empty() && !host.feed(*bytes, send)) { return 2; }
    }
    host.report();
    return host.passed() ? 0 : 1;
}

// ---- no board: its logic at the other end -------------------------------------------------------------------------
struct Quiet {
    static inline unsigned starts{};        // runs the board started
    static inline unsigned otherShapes{};   // Hellos of another shape it refused

    static void started(std::uint64_t) { ++starts; }

    static void otherShape(std::uint64_t,
                           std::uint64_t) {
        ++otherShapes;
    }

    static void caseDone(std::uint16_t,
                         std::string_view,
                         std::size_t,
                         bool) {}

    static void done(AglioUsb::Wire<StdContainers>::Summary const&) {}

    static void aborted(std::uint16_t atCase) {
        std::println("board (loopback): aborted at case {}", atCase);
    }

    static void dropped(std::size_t bytes) {
        std::println("board (loopback): dropped {} B", bytes);
    }
};

/// What is no Hello of this wire starts no run: a frame like a Hello with other magic bytes (aglio does not read it as
/// one) and a Hello of another shape (the board reads it and says no). Then the run starts on the right one.
bool refusesForeignHellos(AglioUsb::Device<StdContainers,
                                           Crc16,
                                           Quiet>& board) {
    auto const ignore = [](std::span<std::byte const>) { return true; };
    Bytes      frame;
    if(!Packager::pack(frame,
                       ForeignFrame{
                         ForeignHello{.magic = {}, .shape = W::shape}
    }))
    {
        return false;
    }
    board.feed(frame, ignore);
    bool const foreignIgnored = Quiet::starts == 0 && Quiet::otherShapes == 0 && !board.active();

    frame.clear();
    if(!Packager::pack(frame,
                       W::Frame{
                         W::Hello{.magic = {}, .shape = W::shape ^ 1U}
    }))
    {
        return false;
    }
    board.feed(frame, ignore);
    bool const otherShapeRefused = Quiet::starts == 0 && Quiet::otherShapes == 1 && !board.active();

    std::println("board (loopback): a Hello with other magic bytes {}, one of another shape {}",
                 foreignIgnored ? "ignored" : "STARTED A RUN",
                 otherShapeRefused ? "refused" : "NOT REFUSED");
    return foreignIgnored && otherShapeRefused;
}

int runLoopback(bool verbose) {
    Host                                          host{.verbose = verbose};
    AglioUsb::Device<StdContainers, Crc16, Quiet> board{};
    if(!refusesForeignHellos(board)) { return 1; }
    Bytes      toBoard;
    Bytes      toHost;
    auto const queueForBoard = [&toBoard](std::span<std::byte const> bytes) {
        toBoard.insert(toBoard.end(), bytes.begin(), bytes.end());
        return true;
    };
    auto const queueForHost = [&toHost](std::span<std::byte const> bytes) {
        toHost.insert(toHost.end(), bytes.begin(), bytes.end());
        return true;
    };
    // a few bytes at a time, and never a whole frame: both ends have to put frames together
    auto const deliver = [](Bytes& queue, std::size_t most, auto&& take) {
        std::size_t const count = std::min(queue.size(), most);
        Bytes const       part(queue.begin(),
                               std::next(queue.begin(), static_cast<std::ptrdiff_t>(count)));
        queue.erase(queue.begin(), std::next(queue.begin(), static_cast<std::ptrdiff_t>(count)));
        return take(std::span<std::byte const>{part});
    };

    if(!host.start(queueForBoard)) { return 2; }
    for(unsigned turn = 0;
        turn != 100'000 && !host.summary && (!toBoard.empty() || !toHost.empty());
        ++turn)
    {
        if(!toBoard.empty()) {
            deliver(toBoard, 7, [&](std::span<std::byte const> part) {
                board.feed(part, queueForHost);
                return true;
            });
        }
        if(!toHost.empty()
           && !deliver(
             toHost,
             5,
             [&](std::span<std::byte const> part) { return host.feed(part, queueForBoard); }))
        {
            return 2;
        }
    }
    host.report();
    return host.passed() && Quiet::starts == 1 ? 0 : 1;
}

}   // namespace

int main(int    argc,
         char** argv) {
    std::vector<std::string_view> const args(argv, std::next(argv, argc));
    bool                                verbose  = false;
    bool                                loopback = false;
    std::optional<std::string>          path;
    for(std::size_t i = 1; i < args.size(); ++i) {
        if(args[i] == "--verbose") {
            verbose = true;
        } else if(args[i] == "--loopback") {
            loopback = true;
        } else if(args[i] == "--port" && i + 1 < args.size()) {
            path = std::string{args[++i]};
        } else {
            std::println(stderr, "usage: {} [--port <tty>] [--loopback] [--verbose]", args[0]);
            return 2;
        }
    }

    if(loopback) { return runLoopback(verbose); }
    if(!path) { path = findPort(); }
    if(!path) {
        std::println(stderr,
                     "no port with \"219_aglio_usb\" in its name under /dev/serial/by-id: is the "
                     "board running "
                     "the example, and its USB connector plugged in? (--port <tty> names one)");
        return 2;
    }
    return runOnPort(*path, verbose);
}
