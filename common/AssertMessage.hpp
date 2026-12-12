#pragma once
// A static_assert message that carries the numbers it complains about.
//
// C++26 (P2741, __cpp_static_assert >= 202306L) lets the message of a static_assert be any
// constant expression whose type has `data()` and `size()`. So a board check no longer says
// "A0 is ADC channel 0" and leaves the reader to find out what it is instead:
//
//     static_assert(channelOf(Pin::a0{}) == 0,
//                   HW::msg("Pin::a0 is ADC channel ", channelOf(Pin::a0{}), ", expected 0"));
//
//     error: static assertion failed: Pin::a0 is ADC channel 3, expected 0
//
// `msg()` is consteval: nothing of it exists at run time. The parts are string_views, string
// literals (char arrays) and integers (decimal, signed or unsigned, bool as 0/1). A message
// that outgrows the buffer is a compile error at the call that outgrew it - writing past the
// end of the array is not a constant expression - not a truncation.
//
// This file has no dependency beyond the standard library, so Units.hpp (host-compilable) and
// Board.hpp can both use it. net/AssertMessage.hpp is the same idea for the stack's traits.
#include <concepts>
#include <cstddef>
#include <string_view>

namespace HW {

/// The message: a fixed buffer and how much of it is used. Only `data()` and `size()` are
/// ever read, by the compiler's diagnostic machinery.
template<std::size_t N>
struct Message {
    char        text[N]{};
    std::size_t used{0};

    [[nodiscard]] constexpr std::size_t size() const { return used; }

    [[nodiscard]] constexpr char const* data() const { return text; }

    constexpr void append(std::string_view part) {
        for(char const c : part) { text[used++] = c; }
    }

    /// A string literal. Its own overload: without it a `char const[N]` decays and the
    /// pointer-to-bool conversion (standard) outranks the one to string_view (user-defined).
    template<std::size_t M>
    constexpr void append(char const (&literal)[M]) {
        append(std::string_view{literal, M - 1});
    }

    constexpr void append(std::signed_integral auto value) {
        if(value < 0) {
            text[used++] = '-';
            // -(min) overflows; digits of the magnitude from the negative side instead.
            appendMagnitude(0ULL - static_cast<unsigned long long>(value));
        } else {
            appendMagnitude(static_cast<unsigned long long>(value));
        }
    }

    /// Unsigned, and bool as 0 / 1 (it is an unsigned integral type to the concept).
    constexpr void append(std::unsigned_integral auto value) {
        appendMagnitude(static_cast<unsigned long long>(value));
    }

private:
    constexpr void appendMagnitude(unsigned long long value) {
        char        digits[20]{};
        std::size_t n = 0;
        do {
            digits[n++] = static_cast<char>('0' + value % 10);
            value /= 10;
        } while(value != 0);
        while(n != 0) { text[used++] = digits[--n]; }
    }
};

/// Capacity of the messages `msg()` builds: enough for a sentence with a few numbers in it.
inline constexpr std::size_t messageCapacity = 256;

/// One message out of prose and numbers, in order.
[[nodiscard]] consteval Message<messageCapacity> msg(auto const&... parts) {
    Message<messageCapacity> m{};
    (m.append(parts), ...);
    return m;
}

namespace Detail {
    consteval std::string_view view(auto const& m) { return {m.data(), m.size()}; }
}   // namespace Detail

static_assert(Detail::view(msg("a",
                               1,
                               "b"))
                == "a1b",
              "text and a positive number");
static_assert(Detail::view(msg(-42,
                               " ",
                               0U,
                               " ",
                               true))
                == "-42 0 1",
              "negative, unsigned, bool");
static_assert(Detail::view(msg(std::string_view{"sv"},
                               18446744073709551615ULL))
                == "sv18446744073709551615",
              "a string_view and the largest unsigned");
static_assert(Detail::view(msg(static_cast<long long>(-9223372036854775807LL - 1)))
                == "-9223372036854775808",
              "the most negative signed value");

}   // namespace HW
