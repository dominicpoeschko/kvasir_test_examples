// 219_aglio_usb, the wire: what the board and the host tool both speak. Every kind of type aglio serializes, as plain
// structs, and for each a few values both ends build for themselves - nothing but aglio and the standard library here,
// so the firmware (main.cpp) and the host tool (host/main.cpp) include the same file.
//
// The containers are a parameter: the board fills Kvasir's static ones, the host std::vector, std::string, std::map
// and std::set. The bytes are the same.
#pragma once

#ifndef AGLIO_USE_MP_UNITS
    #error "219_aglio_usb sends mp-units quantities: build with AGLIO_USE_MP_UNITS"
#endif

#include <aglio/packager.hpp>
#include <aglio/serializer.hpp>
#include <aglio/shape.hpp>
#include <array>
#include <bit>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <mp-units/systems/si.h>
#include <optional>
#include <ratio>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>

namespace AglioUsb {

// ---- numbers and enums ---------------------------------------------------------------------------------------------
// Only types that are the same size on both machines: no long, no std::size_t, no wchar_t.

enum class Mode : std::uint8_t { off, blink, breathe, solid };

// unscoped, its underlying type stated (without one aglio refuses an enum)
enum Level : std::int16_t { low = -300, mid = 0, high = 300 };

enum class Wide : std::uint64_t { none = 0, top = 0x8000'0000'0000'0001ULL };

enum class Answer : bool { no, yes };

struct Integers {
    std::int8_t   i8;
    std::uint8_t  u8;
    std::int16_t  i16;
    std::uint16_t u16;
    std::int32_t  i32;
    std::uint32_t u32;
    std::int64_t  i64;
    std::uint64_t u64;
    bool          operator==(Integers const&) const = default;
};

struct Characters {
    char      c;
    char8_t   c8;
    char16_t  c16;
    char32_t  c32;
    std::byte raw;
    bool      operator==(Characters const&) const = default;
};

// Compared by their bits: a NaN equals nothing, and it has to arrive as the NaN it was.
struct Floats {
    float  f32;
    double f64;
    float  smallest;
    double largest;

    bool operator==(Floats const& o) const {
        return std::bit_cast<std::uint32_t>(f32) == std::bit_cast<std::uint32_t>(o.f32)
            && std::bit_cast<std::uint64_t>(f64) == std::bit_cast<std::uint64_t>(o.f64)
            && std::bit_cast<std::uint32_t>(smallest) == std::bit_cast<std::uint32_t>(o.smallest)
            && std::bit_cast<std::uint64_t>(largest) == std::bit_cast<std::uint64_t>(o.largest);
    }
};

struct Enums {
    Mode   mode;
    Level  level;
    Wide   wide;
    Answer answer;
    Mode   unnamed;   // a value without an enumerator: the underlying type makes it one
    bool   operator==(Enums const&) const = default;
};

struct Sample {
    std::int16_t  centiCelsius;
    std::uint16_t millivolt;
    bool          operator==(Sample const&) const = default;
};

struct Tuples {
    std::pair<std::uint8_t, std::int64_t>       pair;
    std::tuple<std::int8_t, double, bool>       triple;
    std::tuple<Sample, Mode>                    record;
    std::pair<std::pair<bool, bool>, std::byte> nested;
    bool                                        operator==(Tuples const&) const = default;
};

// A duration travels as its count: the unit is in the type at both ends. std::chrono::minutes, hours and days count
// in a type the standard library chooses - `long` for minutes and hours in libc++, 4 bytes on the board and 8 on the
// host. The first run of this example found that: the board's frame was 4 bytes shorter than the host's and neither
// end could read the other. Since then aglio sends a duration of a minute or longer as 32 bits on every machine, and
// the standard's names are used here as they are.
struct Times {
    std::chrono::nanoseconds  ns;
    std::chrono::microseconds us;
    std::chrono::milliseconds ms;
    std::chrono::seconds      s;
    std::chrono::minutes      min;
    std::chrono::hours        h;
    std::chrono::days         d;
    std::chrono::duration<std::int64_t, std::ratio<3600>>
      wideHours;   // 64 bits in memory, 32 on the wire
    std::chrono::duration<std::int32_t, std::milli>         shortMs;
    std::chrono::duration<std::uint16_t, std::ratio<1, 50>> ticks;
    std::chrono::duration<float>                            realSeconds;
    bool operator==(Times const&) const = default;
};

// An mp-units quantity travels as its number in its own unit.
struct Quantities {
    mp_units::quantity<mp_units::si::milli<mp_units::si::volt>, std::int32_t>          supply;
    mp_units::quantity<mp_units::si::deci<mp_units::si::degree_Celsius>, std::int16_t> tip;
    mp_units::quantity<mp_units::si::metre, float>                                     reach;
    mp_units::quantity<mp_units::si::micro<mp_units::si::second>, std::uint32_t>       pulse;
    bool operator==(Quantities const&) const = default;
};

struct Empty {
    bool operator==(Empty const&) const = default;
};

struct Nested {
    Integers   integers;
    Characters characters;
    Enums      enums;
    Sample     sample;
    Empty      nothing;
    bool       operator==(Nested const&) const = default;
};

// What takes a fixed number of bytes takes it on both machines: a type whose size is the platform's (a `long`, a
// std::size_t) fails here on the machine where it differs, not as a frame the other end cannot read.
static_assert(aglio::serializedSizeV<Integers,
                                     std::uint16_t>
              == 30);
static_assert(aglio::serializedSizeV<Characters,
                                     std::uint16_t>
              == 9);
static_assert(aglio::serializedSizeV<Floats,
                                     std::uint16_t>
              == 24);
static_assert(aglio::serializedSizeV<Enums,
                                     std::uint16_t>
              == 13);
static_assert(aglio::serializedSizeV<Sample,
                                     std::uint16_t>
              == 4);
static_assert(aglio::serializedSizeV<Tuples,
                                     std::uint16_t>
              == 27);
static_assert(aglio::serializedSizeV<Times,
                                     std::uint16_t>
              == 4 * 8 + 4 * 4 + 4 + 2 + 4);
static_assert(aglio::serializedSizeV<Quantities,
                                     std::uint16_t>
              == 14);
static_assert(aglio::serializedSizeV<Nested,
                                     std::uint16_t>
              == 56);
static_assert(aglio::serializedSizeV<Empty,
                                     std::uint16_t>
              == 0);

// ---- the cases: what is sent, in this order ---------------------------------------------------------------------
inline constexpr std::array<std::string_view, 25> caseNames{
  "integers/zero",  "integers/lowest", "integers/highest", "characters",     "floats/plain",
  "floats/special", "enums",           "bools/false",      "bools/true",     "tuples",
  "durations",      "quantities",      "wrappers/full",    "wrappers/empty", "variant/first",
  "variant/struct", "variant/last",    "numbers/empty",    "numbers/full",   "ranges/empty",
  "ranges/full",    "maps/empty",      "maps/full",        "nested",         "empty"};

inline constexpr std::uint16_t caseCount{static_cast<std::uint16_t>(caseNames.size())};

/// The cases whose bools the host sends back as bytes that are neither 0 nor 1.
constexpr bool isBoolCase(std::uint16_t number) { return number == 7 || number == 8; }

/// Wire<...>::shape, the same from the board's containers and the host's, from libc++ on a Cortex-M and libstdc++ on
/// x86-64, with a signed and an unsigned plain char: both ends compile only with this value (Device.hpp checks it). A
/// change to a message changes it - set the value the compiler names.
inline constexpr std::uint64_t wireShape{0x27C3'AD28'3613'DDBC};

// ---- everything with a container or a bool in it ------------------------------------------------------------------
// C: the container family. Bool: `bool` - or, on the host only, std::uint8_t: the same bytes on the wire, but a byte
// that may be 2 or 0xFF where the board expects a bool.
template<typename C, typename Bool = bool>
struct Wire {
    template<typename T, std::size_t N>
    using Vector = typename C::template Vector<T, N>;
    template<std::size_t N>
    using String = typename C::template String<N>;
    template<typename K, typename V, std::size_t N>
    using Map = typename C::template Map<K, V, N>;
    template<typename K, std::size_t N>
    using Set = typename C::template Set<K, N>;

    struct Bools {
        Bool                          single;
        std::array<Bool, 4>           fixed;
        Vector<Bool, 8>               some;
        std::optional<Bool>           maybe;
        std::pair<Bool, std::uint8_t> withNumber;
        std::tuple<Bool, Bool, Bool>  three;
        bool                          operator==(Bools const&) const = default;
    };

    struct Wrappers {
        std::optional<std::uint32_t>               number;
        std::optional<Sample>                      record;
        std::optional<std::optional<std::uint8_t>> inner;
        std::optional<String<8>>                   text;
        std::expected<std::uint16_t, Mode>         result;
        std::expected<Sample, std::uint8_t>        recordOrCode;
        std::expected<void, std::uint8_t>          done;
        bool                                       operator==(Wrappers const&) const = default;
    };

    // the same type twice: the index says which
    using Choice = std::variant<std::uint8_t, float, Sample, String<8>, std::uint8_t>;

    struct Choices {
        Choice                    one;
        std::variant<Mode, Empty> small;
        std::optional<Choice>     maybe;
        bool                      operator==(Choices const&) const = default;
    };

    // contiguous ranges of numbers: one copy each way
    struct Numbers {
        Vector<std::uint8_t, 64>                   bytes;
        Vector<std::byte, 16>                      raw;
        String<24>                                 text;
        Vector<std::uint16_t, 8>                   shorts;
        Vector<std::uint32_t, 8>                   words;
        Vector<std::int64_t, 4>                    wide;
        Vector<float, 4>                           reals;
        Vector<Mode, 4>                            modes;
        std::array<std::uint16_t, 4>               fixed;
        std::array<std::array<std::uint8_t, 3>, 2> grid;
        bool                                       operator==(Numbers const&) const = default;
    };

    // ranges that go element by element
    struct Ranges {
        Vector<Sample, 4>                      samples;
        Vector<String<8>, 3>                   names;
        Vector<std::optional<std::int16_t>, 4> gaps;
        Vector<Vector<std::uint8_t, 4>, 3>     rows;
        std::array<Sample, 2>                  fixed;
        std::array<Level, 3>                   levels;
        bool                                   operator==(Ranges const&) const = default;
    };

    // Written in the order they are walked: a std::map walks by key, a static map by insertion. The values are
    // inserted by rising key at both ends, so both write the same bytes.
    struct Maps {
        Map<std::uint8_t, std::uint32_t, 4> counters;
        Set<std::int16_t, 4>                marks;
        Map<std::uint16_t, Sample, 2>       table;
        Set<Mode, 4>                        modes;
        bool                                operator==(Maps const&) const = default;
    };

    using Message = std::variant<Integers,
                                 Characters,
                                 Floats,
                                 Enums,
                                 Bools,
                                 Tuples,
                                 Times,
                                 Quantities,
                                 Wrappers,
                                 Choices,
                                 Numbers,
                                 Ranges,
                                 Maps,
                                 Nested,
                                 Empty>;

    /// The host asks for a run: "AGLI" (a frame that starts otherwise is no Hello - aglio refuses to read it), then
    /// the shape of the wire it speaks (`shape` below). The board starts a run only for its own shape.
    struct Hello {
        aglio::Constant<"AGLI"> magic{};
        std::uint64_t           shape{};
        bool                    operator==(Hello const&) const = default;
    };

    /// One value, with its place in the run: board to host, and the host's own encoding of it back.
    struct Case {
        std::uint16_t number;
        Message       message;
        bool          operator==(Case const&) const = default;
    };

    /// The board's verdict at the end of a run.
    struct Summary {
        std::uint16_t ok;
        std::uint16_t fail;
        std::uint32_t bytesReceived;
        std::uint32_t bytesSent;
        bool          operator==(Summary const&) const = default;
    };

    using Frame = std::variant<Hello, Case, Summary>;

    /// The wire as aglio sees it (aglio/shape.hpp): every type's kind, width and field names, the order of every
    /// variant and struct, aglio's encoding rules - not the container family (a static vector and a std::vector hash
    /// alike), not the values. Equal at both ends, or they cannot read each other; `wireShape` pins it.
    static constexpr std::uint64_t shape = aglio::shapeHashV<std::uint16_t, Frame>;

    /// `true`, in the forms a byte can take: for a real bool there is one, for the host's byte four.
    static constexpr Bool yes(unsigned form) {
        if constexpr(std::same_as<Bool, bool>) {
            static_cast<void>(form);
            return true;
        } else {
            constexpr std::array<std::uint8_t, 4> forms{1, 2, 0xFF, 0x80};
            return forms[form % forms.size()];
        }
    }

    static constexpr Bool no() { return Bool{}; }

    /// The value of case `number`. Both ends call this; neither is told what the other built.
    static Message sample(std::uint16_t number);
};

template<typename C,
         typename Bool>
auto Wire<C,
          Bool>::sample(std::uint16_t number) -> Message {
    using namespace std::chrono_literals;
    namespace si = mp_units::si;
    constexpr Sample warm{.centiCelsius = 2150, .millivolt = 3300};
    constexpr Sample cold{.centiCelsius = -4000, .millivolt = 1};

    switch(number) {
    case 0: return Integers{0, 0, 0, 0, 0, 0, 0, 0};
    case 1:
        return Integers{std::numeric_limits<std::int8_t>::min(),
                        0,
                        std::numeric_limits<std::int16_t>::min(),
                        0,
                        std::numeric_limits<std::int32_t>::min(),
                        0,
                        std::numeric_limits<std::int64_t>::min(),
                        0};
    case 2:
        return Integers{std::numeric_limits<std::int8_t>::max(),
                        std::numeric_limits<std::uint8_t>::max(),
                        std::numeric_limits<std::int16_t>::max(),
                        std::numeric_limits<std::uint16_t>::max(),
                        std::numeric_limits<std::int32_t>::max(),
                        std::numeric_limits<std::uint32_t>::max(),
                        std::numeric_limits<std::int64_t>::max(),
                        std::numeric_limits<std::uint64_t>::max()};
    case 3: return Characters{'k', u8'\x7F', u'€', U'\U0001F600', std::byte{0xA5}};
    case 4:
        return Floats{.f32      = 3.25F,
                      .f64      = -1.0e-300,
                      .smallest = std::numeric_limits<float>::denorm_min(),
                      .largest  = std::numeric_limits<double>::max()};
    case 5:
        return Floats{.f32      = std::numeric_limits<float>::quiet_NaN(),
                      .f64      = -0.0,
                      .smallest = -std::numeric_limits<float>::infinity(),
                      .largest  = std::numeric_limits<double>::infinity()};
    case 6:
        return Enums{.mode    = Mode::breathe,
                     .level   = high,
                     .wide    = Wide::top,
                     .answer  = Answer::yes,
                     .unnamed = static_cast<Mode>(200)};
    case 7:
        {
            Bools b{
              .single     = no(),
              .fixed      = {no(), no(), no(), no()},
              .some       = {},
              .maybe      = no(),
              .withNumber = {no(), 0},
              .three      = {no(), no(), no()}
            };
            b.some.push_back(no());
            return b;
        }
    case 8:
        {
            Bools b{
              .single     = yes(1),
              .fixed      = {no(), yes(0), yes(1), yes(2)},
              .some       = {},
              .maybe      = yes(3),
              .withNumber = {yes(2), 255},
              .three      = {yes(1), no(), yes(3)}
            };
            for(unsigned i = 0; i != 8; ++i) { b.some.push_back((i % 3) == 0 ? no() : yes(i)); }
            return b;
        }
    case 9:
        return Tuples{
          .pair   = {200, -5'000'000'000LL},
          .triple = {-7, 1.0625, true},
          .record = {cold, Mode::solid},
          .nested = {{true, false}, std::byte{0x5A}}
        };
    case 10:
        return Times{.ns  = 123'456'789ns,
                     .us  = -5us,
                     .ms  = 86'400'000ms,
                     .s   = 3600s,
                     .min = -90min,
                     .h   = 48h,
                     .d   = std::chrono::days{-365},
                     .wideHours
                     = std::chrono::duration<std::int64_t, std::ratio<3600>>{-2'000'000'000},
                     .shortMs     = std::chrono::duration<std::int32_t, std::milli>{-250},
                     .ticks       = std::chrono::duration<std::uint16_t, std::ratio<1, 50>>{50'000},
                     .realSeconds = std::chrono::duration<float>{0.125F}};
    case 11:
        return Quantities{
          .supply = {              3300,          si::milli<si::volt>},
          .tip    = {std::int16_t{-125}, si::deci<si::degree_Celsius>},
          .reach  = {              1.5F,                    si::metre},
          .pulse  = {    4'000'000'000U,        si::micro<si::second>}
        };
    case 12:
        return Wrappers{.number       = 0xDEADBEEFU,
                        .record       = warm,
                        .inner        = std::optional<std::uint8_t>{7},
                        .text         = String<8>{"aglio"},
                        .result       = std::uint16_t{4512},
                        .recordOrCode = cold,
                        .done         = {}};
    case 13:
        return Wrappers{.number       = std::nullopt,
                        .record       = std::nullopt,
                        .inner        = std::optional<std::uint8_t>{},   // there, and empty inside
                        .text         = std::nullopt,
                        .result       = std::unexpected{Mode::blink},
                        .recordOrCode = std::unexpected{std::uint8_t{17}},
                        .done         = std::unexpected{std::uint8_t{3}}};
    case 14:
        return Choices{
          .one   = Choice{std::in_place_index<0>, std::uint8_t{9}},
          .small = Mode::off,
          .maybe = std::nullopt
        };
    case 15:
        return Choices{
          .one   = Choice{std::in_place_index<2>, warm},
          .small = Empty{},
          .maybe = Choice{std::in_place_index<3>, String<8>{"index 3"}}
        };
    case 16:
        return Choices{
          .one   = Choice{std::in_place_index<4>,
                          std::uint8_t{9}              }, // the same value as case 14, the other index
          .small = Mode::solid,
          .maybe = Choice{std::in_place_index<1>, -0.5F}
        };
    case 17: return Numbers{};
    case 18:
        {
            Numbers n{};
            for(unsigned i = 0; i != 64; ++i) {
                n.bytes.push_back(static_cast<std::uint8_t>(i * 5U));
            }
            for(unsigned i = 0; i != 16; ++i) {
                n.raw.push_back(static_cast<std::byte>(0xF0U + i));
            }
            n.text = String<24>{"every byte of this text!"};
            for(unsigned i = 0; i != 8; ++i) {
                n.shorts.push_back(static_cast<std::uint16_t>(0x0101U * i + 0x8000U));
                n.words.push_back(0x0102'0304U * (i + 1U));
            }
            n.wide.push_back(std::numeric_limits<std::int64_t>::min());
            n.wide.push_back(-1);
            n.wide.push_back(0);
            n.wide.push_back(std::numeric_limits<std::int64_t>::max());
            n.reals.push_back(0.0F);
            n.reals.push_back(-1.5F);
            n.reals.push_back(1.0e30F);
            n.reals.push_back(3.0e-30F);
            n.modes.push_back(Mode::solid);
            n.modes.push_back(Mode::off);
            n.modes.push_back(static_cast<Mode>(99));
            n.fixed = {1, 2, 0x7FFF, 0xFFFF};
            n.grid  = {
              {{1, 2, 3}, {253, 254, 255}}
            };
            return n;
        }
    case 19:
        return Ranges{
          .samples = {},
          .names   = {},
          .gaps    = {},
          .rows    = {},
          .fixed   = {},
          .levels  = {mid, mid, mid}
        };
    case 20:
        {
            Ranges r{
              .samples = {},
              .names   = {},
              .gaps    = {},
              .rows    = {},
              .fixed   = {warm, cold},
              .levels  = {low, mid, high}
            };
            r.samples.push_back(warm);
            r.samples.push_back(cold);
            r.samples.push_back(Sample{.centiCelsius = 0, .millivolt = 65535});
            r.names.push_back(String<8>{"one"});
            r.names.push_back(String<8>{""});
            r.names.push_back(String<8>{"eight ch"});
            r.gaps.push_back(std::int16_t{-1});
            r.gaps.push_back(std::nullopt);
            r.gaps.push_back(std::int16_t{32767});
            for(unsigned row = 0; row != 3; ++row) {
                Vector<std::uint8_t, 4> cells{};
                for(unsigned i = 0; i != row + 1; ++i) {
                    cells.push_back(static_cast<std::uint8_t>(row * 16U + i));
                }
                r.rows.push_back(cells);
            }
            return r;
        }
    case 21: return Maps{};
    case 22:
        {
            Maps m{};
            m.counters.insert({1, 100U});
            m.counters.insert({7, 0xFFFF'FFFFU});
            m.counters.insert({200, 0U});
            m.marks.insert(-300);
            m.marks.insert(-1);
            m.marks.insert(0);
            m.marks.insert(300);
            m.table.insert({10, warm});
            m.table.insert({20, cold});
            m.modes.insert(Mode::off);
            m.modes.insert(Mode::breathe);
            return m;
        }
    case 23:
        return Nested{
          .integers   = Integers{-1, 2, -3, 4, -5, 6, -7, 8},
          .characters = Characters{'z', u8'0', u'ß', U'世', std::byte{0}},
          .enums      = Enums{.mode    = Mode::off,
                                 .level   = low,
                                 .wide    = Wide::none,
                                 .answer  = Answer::no,
                                 .unnamed = Mode::blink},
          .sample     = warm,
          .nothing    = Empty{}
        };
    default: return Empty{};
    }
}

// ---- the framing ----------------------------------------------------------------------------------------------------
/// Start marker, length, CRC-16/IBM-3740 over the header and over the body. The CRC is each end's own: the board's
/// from the SDK's engine, the host's from the loop in its tool.
template<typename CrcCalc>
struct Protocol {
    using Size_t                                = std::uint16_t;
    using Crc                                   = CrcCalc;
    static constexpr std::uint16_t packageStart = 0x55AA;
    static constexpr Size_t        maxSize      = 1024;
};

}   // namespace AglioUsb
