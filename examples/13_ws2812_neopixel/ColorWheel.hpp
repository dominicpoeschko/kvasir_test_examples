#pragma once
// The colour wheel the two NeoPixel examples walk around (13_ws2812_neopixel on the
// board's pixel, 76_ws2812_gpio37 on GPIO 37): the pixel's wire format, the hue-to-colour
// function and the whole wheel as a table computed at build time. 76 includes this file by
// relative path; nothing in it depends on a board.
#include <array>
#include <cstdint>

namespace ws2812 {

/// A WS2812 pixel in wire order: green first, then red, then blue, MSB first. The driver
/// sends the bytes as they lie in memory, so the struct *is* the wire format.
struct Grb {
    std::uint8_t g{};
    std::uint8_t r{};
    std::uint8_t b{};

    constexpr bool operator==(Grb const&) const = default;
};

static_assert(sizeof(Grb) == 3,
              "the driver sends the struct as it lies in memory");

inline constexpr std::uint32_t hues       = 360;   // one frame per degree of hue
inline constexpr std::uint8_t  brightness = 40;    // of 255: a NeoPixel at full is painful

/// Hue 0..359 at full saturation and a given brightness (0..255): the six sectors of the
/// wheel.
constexpr Grb wheelColor(std::uint32_t hue,
                         std::uint8_t  brightnessArg) {
    hue %= hues;
    auto const sector   = hue / 60;
    auto const position = hue % 60;
    auto const rising   = static_cast<std::uint8_t>((position * brightnessArg) / 60);
    auto const falling  = static_cast<std::uint8_t>(brightnessArg - rising);
    switch(sector) {
    case 0:  return {.g = rising, .r = brightnessArg, .b = 0};
    case 1:  return {.g = brightnessArg, .r = falling, .b = 0};
    case 2:  return {.g = brightnessArg, .r = 0, .b = rising};
    case 3:  return {.g = falling, .r = 0, .b = brightnessArg};
    case 4:  return {.g = 0, .r = rising, .b = brightnessArg};
    default: return {.g = 0, .r = brightnessArg, .b = falling};
    }
}

/// The whole wheel at Brightness, computed at build time: 1080 bytes of flash instead of a
/// division and a switch every frame. The asserts pin the three primaries where they
/// belong, so an edit to wheelColor() that rotates the sectors is a build error.
inline constexpr auto wheel = [] {
    std::array<Grb, hues> w{};
    for(std::uint32_t hue = 0; hue < hues; ++hue) { w[hue] = wheelColor(hue, brightness); }
    return w;
}();

static_assert(wheel[0]
                == Grb{.g = 0,
                       .r = brightness,
                       .b = 0},
              "hue 0 is red");
static_assert(wheel[120]
                == Grb{.g = brightness,
                       .r = 0,
                       .b = 0},
              "hue 120 is green");
static_assert(wheel[240]
                == Grb{.g = 0,
                       .r = 0,
                       .b = brightness},
              "hue 240 is blue");
static_assert(sizeof(wheel) == hues * sizeof(Grb),
              "one pixel per degree");

}   // namespace ws2812
