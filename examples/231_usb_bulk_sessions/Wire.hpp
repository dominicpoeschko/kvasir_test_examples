// 231_usb_bulk_sessions: what the board and the host tool (host/main.cpp) both know - no USB stack, no log, the
// standard library only, so the host compiles it as it is.
//
// A session protocol of its own on one vendor bulk interface (kvasir_devices SimpleBulk, framed, both ways):
//   - the host restarts the interface (SET_INTERFACE: both sides' data toggles to DATA0, a halt ended) and sends the
//     vendor request `open`: a session begins, and nothing the one before left - an answer queued and not read, a
//     message received and not yet served - reaches it (SimpleBulk::newSession);
//   - the host sends Pings, the board answers each with a Pong of the session it belongs to;
//   - the host says it is there (`alive`) every `aliveEvery`; a session the board has not heard of for `unheardEnds`
//     ends by the board's halt of both endpoints (SimpleBulk::halt: every transfer of the host STALLs until it
//     restarts the interface);
//   - `close` ends a session with the answers the host read in wValue; `done` ends the run with the host's failures in
//     wValue, and the board judges.
#pragma once

#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace UsbSessions {

inline constexpr std::uint16_t vendorId = 0x2e8a;   // Raspberry Pi
inline constexpr std::uint16_t productId
  = 0x000a;   // a vendor class device: no stock driver binds it
inline constexpr std::uint8_t interfaceNumber = 0;
inline constexpr std::uint8_t outEndpoint     = 0x01;
inline constexpr std::uint8_t inEndpoint      = 0x81;
/// bInterfaceProtocol of the interface: the tool takes no other device's interface for it.
inline constexpr std::uint8_t interfaceProtocol = 0x31;

/// bmRequestType of every request: host to device, vendor, interface (USB 2.0 Table 9-2); wIndex the interface.
inline constexpr std::uint8_t requestType = 0x41;

enum class Request : std::uint8_t {
    open  = 1,   // wValue: the host's number for the session, which every Ping names
    close = 2,   // wValue: the Pongs of this session the host read
    alive = 3,   // wValue 0
    done  = 4    // wValue: the host's failed checks
};

inline constexpr std::chrono::milliseconds aliveEvery{200};
inline constexpr std::chrono::milliseconds unheardEnds{1000};
static_assert(unheardEnds >= 4 * aliveEvery,
              "a late alive or two does not end a session");

/// The host's plan: the board checks it saw this many sessions and that exactly one of them ended by its own halt.
inline constexpr std::uint32_t plannedSessions = 5;

struct Ping {
    std::uint32_t session;
    std::uint32_t seq;
};

struct Pong {
    std::uint32_t session;
    std::uint32_t seq;
    std::uint32_t check;   // seq mixed with the session: a Pong of another session never checks
};

inline constexpr std::size_t pingBytes = sizeof(Ping);
inline constexpr std::size_t pongBytes = sizeof(Pong);
static_assert(pingBytes == 8 && pongBytes == 12,
              "no padding: the bytes are the fields, little endian at both ends");
static_assert(std::endian::native == std::endian::little);

constexpr std::uint32_t checkOf(std::uint32_t session,
                                std::uint32_t seq) {
    return (seq * 2'654'435'761U) ^ (session * 40'503U) ^ 0x5E55'1011U;
}

constexpr Pong answer(Ping const& ping) {
    return Pong{ping.session, ping.seq, checkOf(ping.session, ping.seq)};
}

inline std::array<std::byte,
                  pingBytes>
bytesOf(Ping const& p) {
    return std::bit_cast<std::array<std::byte, pingBytes>>(p);
}

inline std::array<std::byte,
                  pongBytes>
bytesOf(Pong const& p) {
    return std::bit_cast<std::array<std::byte, pongBytes>>(p);
}

inline std::optional<Pong> pongOf(std::span<std::byte const> bytes) {
    if(bytes.size() != pongBytes) { return std::nullopt; }
    std::array<std::byte, pongBytes> b{};
    for(std::size_t i = 0; i != pongBytes; ++i) { b[i] = bytes[i]; }
    return std::bit_cast<Pong>(b);
}

inline Ping pingOf(std::array<std::byte,
                              pingBytes> const& bytes) {
    return std::bit_cast<Ping>(bytes);
}

}   // namespace UsbSessions
