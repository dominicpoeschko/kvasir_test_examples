// 93_soft_float_check: the floating-point runtime - compiler-rt's soft-float routines and their
// __aeabi_* wrappers - checked bit for bit against the compiler's own constant evaluation.
//
// What it shows
//   - every double (and on the RP2040 every float) operation the core has no instruction for is a
//     call into compiler-rt: __aeabi_dadd/dsub/dmul/ddiv, the compares __aeabi_dcmp{eq,lt,le,gt,ge}
//     (which call __nedf2/__gtdf2), the conversions __aeabi_d2f/f2d/i2d/d2iz/l2d/d2lz ... The
//     Cortex-M33 has a single-precision FPU only, so every double op is one of these there too
//   - the same expression evaluated twice: once by the compiler (a constant expression, IEEE
//     round-to-nearest, the reference) and once at run time with operands read through `volatile`,
//     so it is really a call; the two results must have the same bits (a NaN: both NaN)
//   - the operand matrix: 16 finite doubles, every pair through + - * /; the compares over 22
//     values with -0.0, the infinities and a NaN; conversions in both directions; and a hand table
//     of what a constant expression cannot compute (inf and NaN results, overflow, division by 0)
//
// Why: a compiler-rt built without COMPILER_RT_ARMHF_TARGET passes __aeabi_dcmplt's operands in
// core registers to a __nedf2 that reads d0/d1 - `2.0 == 2.0` is false on the RP2350. This catches
// that class of break on both cores.
//
// Judged by the device itself: `SOFTFP|DONE|ok=N|fail=0`.
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <limits>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
constexpr double inf  = std::numeric_limits<double>::infinity();
constexpr double naN  = std::numeric_limits<double>::quiet_NaN();
constexpr float  infF = std::numeric_limits<float>::infinity();

// Finite, non-zero, between 1e-100 and 1e100 in magnitude: every sum, difference, product and
// quotient of two of them is finite, so the compiler can compute all of them.
constexpr std::array<double, 16> mid{1.0,
                                     -1.0,
                                     0.5,
                                     2.0,
                                     3.0,
                                     -3.25,
                                     1.0 / 3.0,
                                     0.1,
                                     1e16,
                                     -1e-10,
                                     123456789.125,
                                     9007199254740993.0,   // 2^53 + 1: not representable
                                     1e100,
                                     -1e-100,
                                     6.02214076e23,
                                     -0.7};

// For the compares: the specials too (comparing them is a constant expression).
constexpr std::array<double, 22> cmp{0.0,
                                     -0.0,
                                     1.0,
                                     -1.0,
                                     2.0,
                                     0.5,
                                     1.0 / 3.0,
                                     1e300,
                                     -1e300,
                                     std::numeric_limits<double>::denorm_min(),
                                     -std::numeric_limits<double>::denorm_min(),
                                     std::numeric_limits<double>::min(),
                                     std::numeric_limits<double>::max(),
                                     -std::numeric_limits<double>::max(),
                                     inf,
                                     -inf,
                                     naN,
                                     1.0000000000000002,   // 1 + one ulp
                                     0.9999999999999999,
                                     4294967296.0,
                                     -2147483648.0,
                                     123456789.125};

enum class Op : std::uint8_t { add, sub, mul, div };

constexpr double compute(Op     op,
                         double a,
                         double b) {
    switch(op) {
    case Op::add: return a + b;
    case Op::sub: return a - b;
    case Op::mul: return a * b;
    case Op::div: return a / b;
    }
    return 0;
}

constexpr std::array<std::string_view, 4> opNames{"+", "-", "*", "/"};

// What a constant expression refuses to compute: results that are infinite or NaN, and the
// operands around zero. Written down instead.
struct Edge {
    Op     op;
    double a;
    double b;
    double expected;   // a NaN here: any NaN
};

constexpr std::array<Edge, 18> edges{
  {
   {Op::div, 1.0, 0.0, inf},
   {Op::div, -1.0, 0.0, -inf},
   {Op::div, 1.0, -0.0, -inf},
   {Op::div, 0.0, 0.0, naN},
   {Op::sub, inf, inf, naN},
   {Op::add, inf, -inf, naN},
   {Op::mul, inf, 0.0, naN},
   {Op::mul, 1e300, 1e300, inf},
   {Op::mul, -1e300, 1e300, -inf},
   {Op::add, std::numeric_limits<double>::max(), std::numeric_limits<double>::max(), inf},
   {Op::add, naN, 1.0, naN},
   {Op::mul, naN, 0.0, naN},
   {Op::add, 0.0, -0.0, 0.0},
   {Op::add, -0.0, -0.0, -0.0},
   {Op::sub, 0.0, 0.0, 0.0},
   {Op::mul, -1.0, 0.0, -0.0},
   {Op::div, 1.0, inf, 0.0},
   {Op::div, -1.0, inf, -0.0},
   }
};

// Operands read through these: the optimiser cannot know them, so every operation is a call.
double volatile operandA{};
double volatile operandB{};
float volatile operandF{};

std::uint32_t ok{};
std::uint32_t failed{};
std::uint32_t logged{};

constexpr std::uint32_t maxLogged = 12;

bool sameDouble(double got,
                double expectedArg) {
    if(std::isnan(expectedArg)) { return std::isnan(got); }
    return std::bit_cast<std::uint64_t>(got) == std::bit_cast<std::uint64_t>(expectedArg);
}

void count(bool             pass,
           std::string_view what,
           double           a,
           double           b,
           std::uint64_t    got,
           std::uint64_t    expectedArg) {
    if(pass) {
        ++ok;
        return;
    }
    ++failed;
    if(logged++ < maxLogged) {
        UC_LOG_E("SOFTFP|FAIL|{}|a={:#018x}|b={:#018x}|got {:#018x}|expected {:#018x}",
                 what,
                 std::bit_cast<std::uint64_t>(a),
                 std::bit_cast<std::uint64_t>(b),
                 got,
                 expectedArg);
    }
}

// arithmetic

template<Op O>
constexpr std::array<double, mid.size() * mid.size()> expected = [] {
    std::array<double, mid.size() * mid.size()> r{};
    for(std::size_t i = 0; i < mid.size(); ++i) {
        for(std::size_t j = 0; j < mid.size(); ++j) {
            r[i * mid.size() + j] = compute(O, mid[i], mid[j]);
        }
    }
    return r;
}();

template<Op O>
void checkArithmetic() {
    for(std::size_t i = 0; i < mid.size(); ++i) {
        for(std::size_t j = 0; j < mid.size(); ++j) {
            operandA         = mid[i];
            operandB         = mid[j];
            double const got = compute(O, operandA, operandB);
            auto const   exp = expected<O>[i * mid.size() + j];
            count(sameDouble(got, exp),
                  opNames[static_cast<std::size_t>(O)],
                  mid[i],
                  mid[j],
                  std::bit_cast<std::uint64_t>(got),
                  std::bit_cast<std::uint64_t>(exp));
        }
    }
}

// 1/0 and 0/0 are the IEEE results the runtime has to give, and undefined behaviour to C++: UBSan's
// float-divide-by-zero check is off for this function. Its own body: the sanitizer instruments
// each function as it is emitted, so the attribute would not reach an inlined compute().
[[gnu::no_sanitize("float-divide-by-zero")]] double computeIeee(Op     op,
                                                                double a,
                                                                double b) {
    switch(op) {
    case Op::add: return a + b;
    case Op::sub: return a - b;
    case Op::mul: return a * b;
    case Op::div: return a / b;
    }
    return 0;
}

void checkEdges() {
    for(auto const& e : edges) {
        operandA         = e.a;
        operandB         = e.b;
        double const got = computeIeee(e.op, operandA, operandB);
        count(sameDouble(got, e.expected),
              opNames[static_cast<std::size_t>(e.op)],
              e.a,
              e.b,
              std::bit_cast<std::uint64_t>(got),
              std::bit_cast<std::uint64_t>(e.expected));
    }
}

// compares

// One bit per relation: < <= == != > >=, as the compiler sees them.
constexpr std::uint8_t relations(double a,
                                 double b) {
    return static_cast<std::uint8_t>((a < b ? 1U : 0U) | (a <= b ? 2U : 0U) | (a == b ? 4U : 0U)
                                     | (a != b ? 8U : 0U) | (a > b ? 16U : 0U)
                                     | (a >= b ? 32U : 0U));
}

// On the RP2350 the double compares run on the DCP (chip_rp2350 dcp_double.S, KVASIR_RP2350_DCP), which flushes a
// subnormal operand to zero (RP2350 datasheet 3.6.2, md l.5918): denorm_min compares equal to 0.0 there. 133_dcp_double
// holds the DCP against compiler-rt's own routines.
#if defined(KVASIR_RP2350_DCP) && KVASIR_RP2350_DCP
constexpr bool flushesSubnormals = true;
#else
constexpr bool flushesSubnormals = false;
#endif

constexpr double flushed(double d) {
    if constexpr(flushesSubnormals) {
        if(d != 0.0 && d > -std::numeric_limits<double>::min()
           && d < std::numeric_limits<double>::min())
        {
            return (std::bit_cast<std::uint64_t>(d) >> 63U) != 0 ? -0.0 : 0.0;
        }
    }
    return d;
}

constexpr std::array<std::uint8_t, cmp.size() * cmp.size()> expectedRelations = [] {
    std::array<std::uint8_t, cmp.size() * cmp.size()> r{};
    for(std::size_t i = 0; i < cmp.size(); ++i) {
        for(std::size_t j = 0; j < cmp.size(); ++j) {
            r[i * cmp.size() + j] = relations(flushed(cmp[i]), flushed(cmp[j]));
        }
    }
    return r;
}();

// The spot checks the RP2350 failed: if these are wrong, nothing else in the log can be trusted.
static_assert(relations(2.0,
                        2.0)
              == (2U | 4U | 32U));
static_assert(relations(naN,
                        naN)
                == 8U,
              "a NaN is unordered: only != holds");

void checkCompares() {
    for(std::size_t i = 0; i < cmp.size(); ++i) {
        for(std::size_t j = 0; j < cmp.size(); ++j) {
            operandA       = cmp[i];
            operandB       = cmp[j];
            auto const got = relations(operandA, operandB);
            auto const exp = expectedRelations[i * cmp.size() + j];
            count(got == exp, "compare", cmp[i], cmp[j], got, exp);
        }
    }
}

// conversions

// double -> float rounds to nearest; past float's range it is an infinity, which a constant
// expression will not produce by a cast - said here instead.
constexpr float toFloat(double d) {
    if(d != d) { return std::numeric_limits<float>::quiet_NaN(); }
    if(d > static_cast<double>(std::numeric_limits<float>::max())) { return infF; }
    if(d < -static_cast<double>(std::numeric_limits<float>::max())) { return -infF; }
    return static_cast<float>(d);
}

constexpr auto expectedFloats = [] {
    std::array<float, cmp.size()> r{};
    for(std::size_t i = 0; i < cmp.size(); ++i) { r[i] = toFloat(cmp[i]); }
    return r;
}();

constexpr auto expectedWidened = [] {
    std::array<double, cmp.size()> r{};
    for(std::size_t i = 0; i < cmp.size(); ++i) { r[i] = static_cast<double>(expectedFloats[i]); }
    return r;
}();

constexpr std::array<std::int64_t, 10> ints{0,
                                            1,
                                            -1,
                                            2147483647,
                                            -2147483647 - 1,
                                            9007199254740993,   // 2^53 + 1: rounds
                                            -9007199254740993,
                                            1LL << 62,
                                            -(1LL << 62),
                                            123456789};

constexpr auto expectedFromInts = [] {
    std::array<double, ints.size()> r{};
    for(std::size_t i = 0; i < ints.size(); ++i) { r[i] = static_cast<double>(ints[i]); }
    return r;
}();

// Truncation toward zero; every one fits 64 bits, the marked ones 32 bits too.
constexpr std::array<double, 8>
  truncate{0.9, -0.9, 2147483647.5, -2147483648.75, 1e15 + 0.5, -3.99, 4294967295.0, 0.0};

constexpr bool fits32(double d) { return d > -2147483649.0 && d < 2147483648.0; }

constexpr auto expectedTruncated = [] {
    std::array<std::int64_t, truncate.size()> r{};
    for(std::size_t i = 0; i < truncate.size(); ++i) {
        r[i] = static_cast<std::int64_t>(truncate[i]);
    }
    return r;
}();

constexpr auto expectedTruncated32 = [] {
    std::array<std::int32_t, truncate.size()> r{};
    for(std::size_t i = 0; i < truncate.size(); ++i) {
        r[i] = fits32(truncate[i]) ? static_cast<std::int32_t>(truncate[i]) : 0;
    }
    return r;
}();

void checkConversions() {
    for(std::size_t i = 0; i < cmp.size(); ++i) {
        operandA         = cmp[i];
        float const got  = static_cast<float>(operandA);
        float const exp  = expectedFloats[i];
        bool const  pass = exp != exp
                           ? got != got
                           : std::bit_cast<std::uint32_t>(got) == std::bit_cast<std::uint32_t>(exp);
        count(pass,
              "d2f",
              cmp[i],
              0,
              std::bit_cast<std::uint32_t>(got),
              std::bit_cast<std::uint32_t>(exp));
        operandF        = exp;
        double const up = static_cast<double>(operandF);
        count(sameDouble(up, expectedWidened[i]),
              "f2d",
              expectedWidened[i],
              0,
              std::bit_cast<std::uint64_t>(up),
              std::bit_cast<std::uint64_t>(expectedWidened[i]));
    }

    for(std::size_t i = 0; i < ints.size(); ++i) {
        std::int64_t volatile source = ints[i];
        double const got             = static_cast<double>(source);
        auto const   exp             = expectedFromInts[i];
        count(sameDouble(got, exp),
              "l2d",
              exp,
              0,
              std::bit_cast<std::uint64_t>(got),
              std::bit_cast<std::uint64_t>(exp));
        if(ints[i] >= std::numeric_limits<std::int32_t>::min()
           && ints[i] <= std::numeric_limits<std::int32_t>::max())
        {
            std::int32_t volatile small = static_cast<std::int32_t>(ints[i]);
            double const d              = static_cast<double>(small);
            count(sameDouble(d, exp),
                  "i2d",
                  exp,
                  0,
                  std::bit_cast<std::uint64_t>(d),
                  std::bit_cast<std::uint64_t>(exp));
        }
    }

    for(std::size_t i = 0; i < truncate.size(); ++i) {
        operandA               = truncate[i];
        std::int64_t const got = static_cast<std::int64_t>(operandA);
        count(got == expectedTruncated[i],
              "d2lz",
              truncate[i],
              0,
              static_cast<std::uint64_t>(got),
              static_cast<std::uint64_t>(expectedTruncated[i]));
        if(fits32(truncate[i])) {
            std::int32_t const got32 = static_cast<std::int32_t>(operandA);
            count(got32 == expectedTruncated32[i],
                  "d2iz",
                  truncate[i],
                  0,
                  static_cast<std::uint32_t>(got32),
                  static_cast<std::uint32_t>(expectedTruncated32[i]));
        }
    }
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "93_soft_float_check: {} x {} operand pairs per operation, {} edge cases, {} x {} compares",
      mid.size(),
      mid.size(),
      edges.size(),
      cmp.size(),
      cmp.size());

    checkArithmetic<Op::add>();
    checkArithmetic<Op::sub>();
    checkArithmetic<Op::mul>();
    checkArithmetic<Op::div>();
    checkEdges();
    checkCompares();
    checkConversions();

    UC_LOG_I("SOFTFP|DONE|ok={}|fail={}", ok, failed);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
