// 116_aglio_wire: aglio (reflection-based binary serialization, reached through uc_log) on the board: a small
// command protocol made of plain aggregates, every kind of type aglio serializes, framed by aglio's packager with
// the SDK's CRC engine into a fixed-capacity buffer, and what a decoder does with a damaged byte stream. Judges
// itself: one line per check, then AGLIO|DONE|ok=..|fail=..
//
// What it shows
//   - structs as the schema: no macro, no description - glaze's reflection names the members; nested structs,
//     enums, bool, every integer width, float, double, std::array, std::tuple, std::pair, std::chrono
//     durations, std::optional, std::expected, std::variant (alternatives of the same type too), and Kvasir's
//     StaticVector, StaticString, StaticMap and StaticSet as length-prefixed ranges
//   - aglio::serialized_size_v: the size of a type whose encoding never varies, a compile-time constant
//   - the exact bytes of one value against a hand-written golden: little endian, a range's length in the
//     packager's Size_t, a variant's index in one byte, optional/expected as a bool and the value
//   - every value decoded back equal to what was sent, and every truncation of it rejected
//   - aglio::max_serialized_size_v / Packager::max_packed_size / requireAlwaysFits: every request and response has
//     a largest encoding (static capacities), proven at compile time to fit the frame
//   - aglio::Packager with a start marker, a length, a CRC from Kvasir::Crc::Calc and a MaxSize, packing into a
//     Kvasir::StaticVector<std::byte, N> (written in place, no resize per field; a package that does not fit
//     leaves the buffer as it was)
//   - unpack on a stream: junk before a package, a package with a flipped bit (skipped by its CRC), two
//     packages in one read, a package cut in half (NeedMoreData until the rest arrives)
//   - a decoded struct straight into the log: uc_log formats every reflected struct by its member names
//   - pack and unpack in constant evaluation: the frame of a canned request built by the compiler (start marker,
//     length and both CRCs from the SDK's CRC engine) as constant data in flash, its round trip a static_assert,
//     and on the board the same bytes as the frame packed at run time
//   - what one pack + unpack of a command costs, in cycles
#include "Board.hpp"
#include "Periodic.hpp"

#include <aglio/packager.hpp>
#include <aglio/serialization_buffers.hpp>
#include <aglio/serializer.hpp>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Crc.hpp>
#include <kvasir/Util/StaticMap.hpp>
#include <kvasir/Util/StaticSet.hpp>
#include <kvasir/Util/StaticString.hpp>
#include <kvasir/Util/StaticVector.hpp>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

// ---- the protocol: plain aggregates, nothing else ----------------------------------------------------------
namespace Wire {
enum class Mode : std::uint8_t { off, blink, breathe, solid };

enum class Fault : std::uint16_t { overTemperature = 0x10, underVoltage = 0x11, sensorLost = 0x20 };

struct Rgb {
    std::uint8_t r;
    std::uint8_t g;
    std::uint8_t b;
    bool         operator==(Rgb const&) const = default;
};

struct Ping {
    std::uint32_t sequence;
    bool          operator==(Ping const&) const = default;
};

struct SetLed {
    Mode                      mode;
    Rgb                       color;
    std::chrono::milliseconds period;
    bool                      operator==(SetLed const&) const = default;
};

struct ReadSensors {
    std::uint8_t channelMask;
    bool         operator==(ReadSensors const&) const = default;
};

struct SetName {
    Kvasir::StaticString<16> name;
    bool                     operator==(SetName const&) const = default;
};

// One request: the variant's index is the command.
using Request = std::variant<Ping, SetLed, ReadSensors, SetName>;

struct Sample {
    std::int16_t  centiCelsius;
    std::uint16_t millivolt;
    bool          operator==(Sample const&) const = default;
};

// Every number type in one place.
struct Numbers {
    std::int8_t   i8;
    std::uint8_t  u8;
    std::int16_t  i16;
    std::uint16_t u16;
    std::int32_t  i32;
    std::uint32_t u32;
    std::int64_t  i64;
    std::uint64_t u64;
    float         f;
    double        d;
    bool          flag;
    bool          operator==(Numbers const&) const = default;
};

struct SensorReport {
    std::chrono::microseconds       uptime;
    Kvasir::StaticVector<Sample, 8> samples;
    std::optional<std::uint16_t>    humidity;
    std::optional<std::uint16_t>    pressure;
    std::array<std::uint16_t, 4>    raw;
    std::tuple<std::int8_t, double> offsetAndGain;
    bool                            operator==(SensorReport const&) const = default;
};

struct Status {
    std::pair<std::uint8_t, std::uint8_t>             version;
    Kvasir::StaticMap<std::uint8_t, std::uint32_t, 4> counters;
    Kvasir::StaticSet<Fault, 4>                       faults;
    Numbers                                           numbers;
    bool                                              operator==(Status const&) const = default;
};

struct Ack {
    std::uint32_t sequence;
    bool          operator==(Ack const&) const = default;
};

// One response per command, in the request's order: Ping and SetLed answer with the same type, so the variant
// holds Ack twice (index 0 and 1); aglio sends the index, not the type.
using Answer = std::variant<Ack, Ack, SensorReport, Status>;

struct Response {
    std::uint32_t                sequence;
    std::expected<Answer, Fault> result;
    bool                         operator==(Response const&) const = default;
};
}   // namespace Wire

namespace {
// The length prefix of a range and the packager's length field.
using Size_t     = std::uint16_t;
using Serializer = aglio::Serializer<Size_t>;

// ---- what is fixed at compile time ---------------------------------------------------------------------
// A type whose encoding never varies has a serialized_size: bytes, no padding, whatever the struct's layout.
static_assert(aglio::serializedSizeV<Wire::Rgb,
                                     Size_t>
              == 3);
static_assert(aglio::serializedSizeV<Wire::Ping,
                                     Size_t>
              == 4);
static_assert(aglio::serializedSizeV<Wire::SetLed,
                                     Size_t>
              == 1 + 3 + 8);   // milliseconds: its int64_t
static_assert(aglio::serializedSizeV<Wire::Numbers,
                                     Size_t>
              == 1 + 1 + 2 + 2 + 4 + 4 + 8 + 8 + 4 + 8 + 1);
static_assert(sizeof(Wire::Numbers) > aglio::serializedSizeV<Wire::Numbers,
                                                             Size_t>,
              "the struct has padding, the wire has none");
// an array is a range: its length goes first, even though it can only be 4
static_assert(aglio::serializedSizeV<std::array<std::uint16_t,
                                                4>,
                                     Size_t>
              == sizeof(Size_t) + 4 * 2);
// a variable-length type has none
static_assert(!aglio::HasFixedSerializedSize<Wire::SensorReport,
                                             Size_t>);
static_assert(!aglio::HasFixedSerializedSize<Wire::Request,
                                             Size_t>);

// ---- the framing: start marker, length, CRC ----------------------------------------------------------
struct Protocol {
    using Size_t                                = ::Size_t;
    using Crc                                   = Kvasir::Crc::Calc<Kvasir::Crc::Crc16Ccitt<>>;
    static constexpr std::uint16_t packageStart = 0x55AA;
    static constexpr Size_t        maxSize      = 200;
};

using Packager = aglio::Packager<Protocol>;

// ---- the worst case, also known at compile time ------------------------------------------------------
// A static capacity bounds a range (StaticString<16>: the length, then 16 characters; StaticVector<Sample, 8>: the
// length, then 8 samples), so every request and response has a largest encoding, and the packager proves that it
// fits one 200-byte frame - a response that grew past it would fail here, not as a refused pack on the board.
static_assert(aglio::maxSerializedSizeV<Kvasir::StaticString<16>,
                                        Size_t>
              == sizeof(Size_t) + 16);
static_assert(aglio::maxSerializedSizeV<Wire::Request,
                                        Size_t>
              == 1 + sizeof(Size_t) + 16);   // the index, then SetName at its longest
static_assert(aglio::maxSerializedSizeV<Kvasir::StaticVector<Wire::Sample,
                                                             8>,
                                        Size_t>
              == sizeof(Size_t) + 8 * 4);
static_assert(Packager::frameOverhead == 2 + 2 + 2 + 2);   // start, length, header CRC, body CRC
static_assert(Packager::requireAlwaysFits<Wire::Request>());
static_assert(Packager::requireAlwaysFits<Wire::Response>());
static_assert(Packager::maxPackedSize<Wire::Response> <= Packager::maxFrameSize);

// A fixed-capacity byte buffer: the packager writes into it in place (resize_and_overwrite), never past it.
template<std::size_t N>
using Bytes = Kvasir::StaticVector<std::byte, N>;

// ---- built by the compiler ---------------------------------------------------------------------------
// pack() and unpack() run in constant evaluation as they run on the board. A request that never changes is
// packed once, by the compiler: its frame - start marker, length, header CRC, body, body CRC - is constant data
// in flash, and that it unpacks to the request again is checked before there is an image.
constexpr Wire::Request cannedRequest{
  Wire::SetLed{Wire::Mode::solid, {0x10, 0x20, 0x30}, std::chrono::milliseconds{500}}
};

constexpr Bytes<32> cannedFrame = [] {
    Bytes<32> frame;
    static_cast<void>(Packager::pack(frame, cannedRequest));
    return frame;
}();

static_assert(cannedFrame.size() == Packager::frameOverhead + 1 + 1 + 3 + 8,
              "the frame was packed: overhead, the variant's index, Mode, Rgb, the period");
static_assert(cannedFrame[0] == std::byte{0xAA} && cannedFrame[1] == std::byte{0x55},
              "the start marker, little endian");
static_assert(
  [] {
      Bytes<32>     received{cannedFrame};
      Wire::Request back;
      auto const    result = Packager::unpack(received, back);
      return result && result->consumed == cannedFrame.size() && back == cannedRequest;
  }(),
  "the frame the compiler packed unpacks to the request");
// and a damaged one is refused there too
static_assert([] {
    Bytes<32> received{cannedFrame};
    received[cannedFrame.size() - 1] ^= std::byte{0x01};
    Wire::Request back;
    return !Packager::unpack(received, back);
}());

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool good) { (good ? ok : fail) += 1; }

std::string_view verdict(bool good) {
    return good ? std::string_view{"ok"} : std::string_view{"MISMATCH"};
}

std::string_view refusal(bool refused) {
    return refused ? std::string_view{"refused"} : std::string_view{"ACCEPTED"};
}

template<std::size_t N>
std::span<std::uint8_t const> asU8(Bytes<N> const& b) {
    return {reinterpret_cast<std::uint8_t const*>(b.data()), b.size()};
}

// Serialize `v`, decode it again and compare; then cut the encoding at every length short of the whole and
// check each cut is refused (a decoder that reads past the end, or accepts half a value, fails here).
template<typename T>
void roundTrip(std::string_view name,
               T const&         v) {
    Bytes<256>                      bytes;
    aglio::DynamicSerializationView out{bytes};
    bool const                      packed = Serializer::serialize(out, v);

    aglio::DynamicDeserializationView in{bytes};
    std::optional<T> const            back  = Serializer::deserialize<T>(in);
    bool const                        equal = packed && back && *back == v && in.available() == 0;
    judge(equal);

    std::size_t refused = 0;
    for(std::size_t cut = 0; cut < bytes.size(); ++cut) {
        std::span<std::byte const>        part{bytes.data(), cut};
        aglio::DynamicDeserializationView partIn{part};
        if(!Serializer::deserialize<T>(partIn)) { ++refused; }
    }
    bool const allRefused = refused == bytes.size();
    judge(allRefused);
    UC_LOG_I("AGLIO|TYPE|{}|{} B|equal:{}|truncations refused:{}/{}|{}",
             name,
             bytes.size(),
             equal,
             refused,
             bytes.size(),
             verdict(equal && allRefused));
}

// The exact bytes of one value: the format, written out by hand.
void golden() {
    Wire::Request const request{
      Wire::SetLed{Wire::Mode::solid, {0x10, 0x20, 0x30}, std::chrono::milliseconds{500}}
    };
    Bytes<32>                       bytes;
    aglio::DynamicSerializationView out{bytes};
    static_cast<void>(Serializer::serialize(out, request));

    constexpr std::array<std::uint8_t, 13> expected{0x01,   // the variant's index: SetLed
                                                    0x03,   // Mode::solid
                                                    0x10,
                                                    0x20,
                                                    0x30,   // Rgb
                                                    0xF4,
                                                    0x01,
                                                    0x00,
                                                    0x00,
                                                    0x00,
                                                    0x00,
                                                    0x00,
                                                    0x00};   // 500 ms as int64_t, little endian
    bool const                             good = std::ranges::equal(asU8(bytes), expected);
    judge(good);
    UC_LOG_I("AGLIO|GOLDEN|SetLed|{::#04x}|{}", asU8(bytes), verdict(good));

    // A range is its length, then its elements; an optional a bool, then the value if there is one.
    Wire::SetName const                name{Kvasir::StaticString<16>{"lamp"}};
    std::optional<std::uint16_t> const humidity{0x1234};
    Bytes<32>                          more;
    aglio::DynamicSerializationView    moreOut{more};
    static_cast<void>(
      Serializer::serialize(moreOut, name, humidity, std::optional<std::uint16_t>{}));
    constexpr std::array<std::uint8_t, 11> moreExpected{0x04,
                                                        0x00,
                                                        'l',
                                                        'a',
                                                        'm',
                                                        'p',   // length (Size_t), the characters
                                                        0x01,
                                                        0x34,
                                                        0x12,    // engaged, the value
                                                        0x00};   // empty
    bool const moreGood = std::ranges::equal(asU8(more), std::span{moreExpected}.first(10));
    judge(moreGood);
    UC_LOG_I("AGLIO|GOLDEN|SetName+optionals|{::#04x}|{}", asU8(more), verdict(moreGood));
}

// What a decoder must refuse beyond a short buffer: values that are not in the protocol.
void malformed() {
    // a variant index past the last alternative
    std::array<std::byte, 5>          badIndex{std::byte{7},
                                               std::byte{1},
                                               std::byte{0},
                                               std::byte{0},
                                               std::byte{0}};
    aglio::DynamicDeserializationView badIndexIn{badIndex};
    bool const indexRefused = !Serializer::deserialize<Wire::Request>(badIndexIn);

    // nine samples into a StaticVector of eight: the length is checked against max_size() before anything
    Bytes<64>                                   bytes;
    aglio::DynamicSerializationView             out{bytes};
    Kvasir::StaticVector<Wire::Sample, 9> const nine(9, Wire::Sample{1, 2});
    static_cast<void>(Serializer::serialize(out, nine));
    aglio::DynamicDeserializationView in{bytes};
    bool const tooLongRefused = !Serializer::deserialize<Kvasir::StaticVector<Wire::Sample, 8>>(in);

    // seventeen characters into a StaticString<16>
    Bytes<64>                       name;
    aglio::DynamicSerializationView nameOut{name};
    static_cast<void>(
      Serializer::serialize(nameOut, Kvasir::StaticString<17>{"seventeen-chars!!"}));
    aglio::DynamicDeserializationView nameIn{name};
    bool const nameRefused = !Serializer::deserialize<Kvasir::StaticString<16>>(nameIn);

    bool const good = indexRefused && tooLongRefused && nameRefused;
    judge(good);
    UC_LOG_I("AGLIO|MALFORMED|variant index 7:{}|9 into 8 samples:{}|17 into 16 chars:{}|{}",
             refusal(indexRefused),
             refusal(tooLongRefused),
             refusal(nameRefused),
             verdict(good));
}

// Pack three requests into one stream with junk in front and a flipped bit in the middle one, then unpack
// what arrives, the way a UART receive loop does: unpack, drop what it consumed, repeat.
void stream() {
    Bytes<256> wire;
    for(auto const b :
        {0x00, 0x13, 0xAA, 0x55}) {   // junk, then a start marker with nothing behind it
        wire.push_back(static_cast<std::byte>(b));
    }
    Wire::Request const first{Wire::Ping{1}};
    Wire::Request const second{Wire::ReadSensors{0b0101}};
    Wire::Request const third{
      Wire::SetLed{Wire::Mode::breathe, {1, 2, 3}, std::chrono::milliseconds{2000}}
    };
    bool packed               = Packager::pack(wire, first);
    packed                    = Packager::pack(wire, second) && packed;
    std::size_t const thirdAt = wire.size();
    packed                    = Packager::pack(wire, third) && packed;
    std::size_t const total   = wire.size();
    // a bit flipped in the second package's last byte (its CRC): it no longer matches its body
    wire[thirdAt - 1] ^= std::byte{0x04};

    // the stream arrives in two reads, the cut in the middle of the third package
    std::size_t const cut = total - 5;
    Bytes<256>        rx;
    rx.insert(rx.end(), wire.begin(), std::next(wire.begin(), static_cast<std::ptrdiff_t>(cut)));

    std::array<Wire::Request, 4> got{};
    std::size_t                  count    = 0;
    std::size_t                  needMore = 0;
    auto const                   drain    = [&] {
        while(count < got.size()) {
            Wire::Request request;
            auto const    result = Packager::unpack(rx, request);
            if(!result) {
                needMore += result.error().kind == aglio::UnpackErrorKind::needMoreData ? 1U : 0U;
                rx.erase(
                  rx.begin(),
                  std::next(rx.begin(), static_cast<std::ptrdiff_t>(result.error().consumed)));
                return;
            }
            got[count++] = request;
            rx.erase(rx.begin(),
                     std::next(rx.begin(), static_cast<std::ptrdiff_t>(result->consumed)));
        }
    };
    drain();
    std::size_t const afterFirstRead = count;
    rx.insert(rx.end(), std::next(wire.begin(), static_cast<std::ptrdiff_t>(cut)), wire.end());
    drain();

    bool const good = packed && afterFirstRead == 1 && count == 2 && got[0] == first
                   && got[1] == third && needMore == 2 && rx.empty();
    judge(good);
    UC_LOG_I(
      "AGLIO|STREAM|{} B in 2 reads|packages:{} (1 after the first read)|NeedMoreData:{}|left:{} "
      "B|{}",
      total,
      count,
      needMore,
      rx.size(),
      verdict(good));
    if(count == 2) { UC_LOG_I("AGLIO|DECODED|{}", std::get<Wire::SetLed>(got[1])); }
}

// A package that does not fit leaves the buffer as it was; one over MaxSize is refused even with room.
void packLimits() {
    Bytes<12> small;
    small.push_back(std::byte{0xEE});
    bool const refused
      = !Packager::pack(small,
                        Wire::Request{Wire::SetName{Kvasir::StaticString<16>{"twelve bytes?"}}});
    bool const untouched = small.size() == 1 && small[0] == std::byte{0xEE};

    Wire::Status big{};
    Bytes<512>   room;
    // a Response holding a Status fits MaxSize 200 and the 512 B buffer
    bool const fits = Packager::pack(room,
                                     Wire::Response{
                                       1,
                                       Wire::Answer{std::in_place_index<3>, big}
    });

    bool const good = refused && untouched && fits;
    judge(good);
    UC_LOG_I("AGLIO|PACK|too small refused:{}|buffer untouched:{}|status packed:{} B|{}",
             refused,
             untouched,
             room.size(),
             verdict(good));
}

// A SensorReport at its largest (8 samples, both optionals there) is exactly its bound, and its Response frame is
// within the Response's.
void worstCase() {
    Wire::SensorReport full{
      .uptime        = std::chrono::microseconds{1},
      .samples       = {},
      .humidity      = 1,
      .pressure      = 2,
      .raw           = {1, 2, 3, 4},
      .offsetAndGain = {1, 2.0}
    };
    for(std::int16_t i = 0; i < 8; ++i) { full.samples.push_back(Wire::Sample{i, 1}); }
    Bytes<128>                      bytes;
    aglio::DynamicSerializationView out{bytes};
    bool const                      serialized = Serializer::serialize(out, full);
    Bytes<256>                      frame;
    bool const     packed = Packager::pack(frame,
                                           Wire::Response{
                                             1,
                                             Wire::Answer{std::in_place_index<2>, full}
    });
    constexpr auto bound  = aglio::maxSerializedSizeV<Wire::SensorReport, Size_t>;
    bool const     good   = serialized && bytes.size() == bound && packed
                         && frame.size() == Packager::frameOverhead + 4 + 1 + 1 + bound
                         && frame.size() <= Packager::maxPackedSize<Wire::Response>;
    judge(good);
    UC_LOG_I(
      "AGLIO|WORST|SensorReport {} B of {} B bound, its frame {} B of the Response's {} B (MaxSize "
      "{})|{}",
      bytes.size(),
      bound,
      frame.size(),
      Packager::maxPackedSize<Wire::Response>,
      Packager::maxFrameSize,
      verdict(good));
}

// The frame the compiler packed against the one packed here, and unpacked here.
void builtByTheCompiler() {
    Bytes<32>  now;
    bool const packed = Packager::pack(now, cannedRequest);
    bool const same   = packed && std::ranges::equal(now, cannedFrame);

    Bytes<32>     received{cannedFrame};
    Wire::Request back;
    auto const    result = Packager::unpack(received, back);
    bool const unpacked = result && result->consumed == cannedFrame.size() && back == cannedRequest;

    bool const good = same && unpacked;
    judge(good);
    UC_LOG_I(
      "AGLIO|CONSTEXPR|{} B frame packed by the compiler|same as packed here:{}|unpacks:{}|{}",
      cannedFrame.size(),
      same,
      unpacked,
      verdict(good));
}

// One command through pack and unpack, timed.
void cost() {
    constexpr std::uint32_t rounds = 1000;
    Wire::Request const     request{
      Wire::SetLed{Wire::Mode::blink, {0xFF, 0x80, 0x00}, std::chrono::milliseconds{250}}
    };
    Bytes<64>     wire;
    Wire::Request back;
    std::uint32_t good = 0;
    auto const    t0   = Clock::now();
    for(std::uint32_t i = 0; i < rounds; ++i) {
        wire.clear();
        static_cast<void>(Packager::pack(wire, request));
        asm volatile("" ::: "memory");
        if(Packager::unpack(wire, back) && back == request) { ++good; }
    }
    auto const us = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0);
    auto const cycles
      = static_cast<std::uint64_t>(us.count()) * (HW::clockSpeedValue / 1'000'000U) / rounds;
    judge(good == rounds);
    UC_LOG_I("AGLIO|COST|SetLed pack+unpack ({} B package)|{} for {}|{} cycles each|{}",
             wire.size(),
             us,
             rounds,
             cycles,
             verdict(good == rounds));
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I("116_aglio_wire: aglio's serializer and packager, CRC-16/IBM-3740 framing");

    using namespace std::chrono_literals;
    using Wire::Fault;

    Wire::Numbers const numbers{-128,
                                255,
                                -32768,
                                65535,
                                -2147483647 - 1,
                                0xDEADBEEF,
                                -1234567890123LL,
                                0xFEDCBA9876543210ULL,
                                3.25F,
                                -1.0e-300,
                                true};

    Wire::SensorReport report{};
    report.uptime = 123456789us;
    for(std::int16_t i = 0; i < 8; ++i) {
        report.samples.push_back(Wire::Sample{static_cast<std::int16_t>(2150 - i * 7),
                                              static_cast<std::uint16_t>(3300 + i)});
    }
    report.humidity      = 4512;
    report.raw           = {1, 2, 0x7FFF, 0xFFFF};
    report.offsetAndGain = {-3, 1.0625};

    Wire::Status status{};
    status.version = {2, 7};
    status.counters.insert({1, 100});
    status.counters.insert({7, 0xFFFFFFFF});
    status.faults.insert(Fault::underVoltage);
    status.faults.insert(Fault::sensorLost);
    status.numbers = numbers;

    roundTrip("Numbers", numbers);
    roundTrip("Rgb", Wire::Rgb{1, 2, 3});
    roundTrip("Request/Ping", Wire::Request{Wire::Ping{0x01020304}});
    roundTrip("Request/SetLed",
              Wire::Request{
                Wire::SetLed{Wire::Mode::blink, {9, 8, 7}, 1500ms}
    });
    roundTrip("Request/ReadSensors", Wire::Request{Wire::ReadSensors{0xF0}});
    roundTrip("Request/SetName", Wire::Request{Wire::SetName{Kvasir::StaticString<16>{"kitchen"}}});
    roundTrip("SensorReport", report);
    roundTrip("Status", status);
    roundTrip("Response/Ack#0",
              Wire::Response{
                1,
                Wire::Answer{std::in_place_index<0>, Wire::Ack{1}}
    });
    roundTrip("Response/Ack#1",
              Wire::Response{
                2,
                Wire::Answer{std::in_place_index<1>, Wire::Ack{2}}
    });
    roundTrip("Response/SensorReport",
              Wire::Response{
                3,
                Wire::Answer{std::in_place_index<2>, report}
    });
    roundTrip("Response/Fault", Wire::Response{4, std::unexpected{Fault::overTemperature}});

    // Ack#0 and Ack#1 hold equal values and still decode to their own index: the index is the command
    {
        Bytes<16>                       bytes;
        aglio::DynamicSerializationView out{bytes};
        static_cast<void>(
          Serializer::serialize(out, Wire::Answer{std::in_place_index<1>, Wire::Ack{5}}));
        aglio::DynamicDeserializationView in{bytes};
        auto const                        back = Serializer::deserialize<Wire::Answer>(in);
        bool const good = back && back->index() == 1 && std::get<1>(*back) == Wire::Ack{5};
        judge(good);
        UC_LOG_I("AGLIO|INDEX|Ack as alternative 1 decodes as alternative {}|{}",
                 back ? back->index() : 99U,
                 verdict(good));
    }

    golden();
    malformed();
    stream();
    packLimits();
    worstCase();
    builtByTheCompiler();
    cost();

    UC_LOG_I("AGLIO|REPORT|{}", report);
    UC_LOG_I("AGLIO|DONE|ok={}|fail={}", ok, fail);

    // A loop with work in it: `while(true) { StackProtector::turn(); }` alone has no side effect while the
    // stack is intact, so the compiler may take it to end.
    HW::Every<Clock> blink{std::chrono::milliseconds{500}};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
