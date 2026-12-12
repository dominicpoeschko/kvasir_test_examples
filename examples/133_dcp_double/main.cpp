// 133_dcp_double: RP2350 only. The compiler runtime's double functions on the double-precision coprocessor (DCP,
// RP2350 datasheet 3.6.2): chip_rp2350 links its dcp_double.S in place of the runtime's ones (--wrap, on unless
// KVASIR_RP2350_DCP=OFF), and this example holds each against the one it replaced, measures both, and runs them under
// interrupts and on core 1. Judges itself: DCP|DONE|ok=..|fail=..
//
// What it shows
//   - every replaced function (__aeabi_dadd/dsub/drsub/dmul/ddiv, the compares, d2f/i2d/ui2d/d2iz/d2uiz, sqrt)
//     bit for bit against `__real_<name>`, the runtime's own (compiler-rt, libgcc in a gcc tree), which the wrap keeps
//     reachable: edge values (signed zeros, subnormals, infinities, NaNs, rounding ties, the int limits) crossed with
//     each other, then random ones. A difference is a failure unless it is
//       - flushed: the DCP flushes a subnormal operand or result to zero (datasheet l.5918), tiny before rounding
//       - nan_payload: both NaN (IEEE 754 does not fix the payload)
//       - undefined_diff: a conversion to an integer outside the range C defines
//       - reference_wrong: a sum the runtime rounded wrong and the DCP right, decided exactly on integers
//         (Exact::correctlyRounded; libgcc 16.2.0 rounds some sums of operands 32 binades apart one unit off)
//   - the cycles of one call, DCP and soft-float, and of plain `a + b` (which is the DCP one when the wrap is on)
//   - a timer interrupt every 13 us doing double arithmetic of its own while main runs a long chain of it: the chain
//     ends the same as without the interrupt, and the interrupt found the DCP engaged (inside a sequence of main's)
//     many times - the case each routine's save/restore of the DCP state is for
//   - core 1 runs the same chain on its own DCP (cp4 enabled by its CPACR mask in chip StartUp.hpp)
#include "Board.hpp"
#include "Periodic.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cortex_common/Debug.hpp>
#include <cstdint>
#include <kvasir/StartUp/SecondaryCore.hpp>
#include <string_view>

using namespace std::chrono_literals;

// The run-time ABI's helpers use the base procedure call standard (RTABI 4.1.2), also in a hard-float build: doubles
// in r0:r1 / r2:r3, a float result in r0
#define AAPCS __attribute__((pcs("aapcs")))

extern "C" {
AAPCS double   __wrap___aeabi_dadd(double,
                                   double);
AAPCS double   __real___aeabi_dadd(double,
                                   double);
AAPCS double   __wrap___aeabi_dsub(double,
                                   double);
AAPCS double   __real___aeabi_dsub(double,
                                   double);
AAPCS double   __wrap___aeabi_drsub(double,
                                    double);
AAPCS double   __real___aeabi_drsub(double,
                                    double);
AAPCS double   __wrap___aeabi_dmul(double,
                                   double);
AAPCS double   __real___aeabi_dmul(double,
                                   double);
AAPCS double   __wrap___aeabi_ddiv(double,
                                   double);
AAPCS double   __real___aeabi_ddiv(double,
                                   double);
AAPCS int      __wrap___aeabi_dcmpeq(double,
                                     double);
AAPCS int      __real___aeabi_dcmpeq(double,
                                     double);
AAPCS int      __wrap___aeabi_dcmplt(double,
                                     double);
AAPCS int      __real___aeabi_dcmplt(double,
                                     double);
AAPCS int      __wrap___aeabi_dcmple(double,
                                     double);
AAPCS int      __real___aeabi_dcmple(double,
                                     double);
AAPCS int      __wrap___aeabi_dcmpge(double,
                                     double);
AAPCS int      __real___aeabi_dcmpge(double,
                                     double);
AAPCS int      __wrap___aeabi_dcmpgt(double,
                                     double);
AAPCS int      __real___aeabi_dcmpgt(double,
                                     double);
AAPCS int      __wrap___aeabi_dcmpun(double,
                                     double);
AAPCS int      __real___aeabi_dcmpun(double,
                                     double);
AAPCS float    __wrap___aeabi_d2f(double);
AAPCS float    __real___aeabi_d2f(double);
AAPCS int      __wrap___aeabi_d2iz(double);
AAPCS int      __real___aeabi_d2iz(double);
AAPCS unsigned __wrap___aeabi_d2uiz(double);
AAPCS unsigned __real___aeabi_d2uiz(double);
AAPCS double   __wrap___aeabi_i2d(int);
AAPCS double   __real___aeabi_i2d(int);
AAPCS double   __wrap___aeabi_ui2d(unsigned);
AAPCS double   __real___aeabi_ui2d(unsigned);
double         __wrap_sqrt(double);
double         __real_sqrt(double);
}

// TIMER: one counter for the chip, readable from both cores (HWConfigCommon.hpp)
using Clock = HW::TimerClock;

using Core1FaultHandler
  = Kvasir::Fault::HandlerFor<Kvasir::Fault::Options{.reserveBytes = 2048, .cleanUp = false},
                              Kvasir::Startup::Core1StackTop>;

[[noreturn]] void core1Main();

using Core1 = Kvasir::Startup::
  SecondaryCore<&core1Main, Kvasir::Startup::LaunchTimeout<Clock, 2000>, Core1FaultHandler>;

namespace Irq { void onTick(); }   // namespace Irq

using TickAlarm = Kvasir::Timer::Alarm<Clock, 0, &Irq::onTick>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         TickAlarm,
                                         Core1>;

namespace {
std::uint64_t bits(double d) { return std::bit_cast<std::uint64_t>(d); }

double fromBits(std::uint64_t b) { return std::bit_cast<double>(b); }

bool isNan(double d) { return (bits(d) & 0x7FFF'FFFF'FFFF'FFFFULL) > 0x7FF0'0000'0000'0000ULL; }

bool isNanF(float f) { return (std::bit_cast<std::uint32_t>(f) & 0x7FFF'FFFFU) > 0x7F80'0000U; }

struct Rng {   // xorshift64*
    std::uint64_t s;

    std::uint64_t next() {
        s ^= s >> 12U;
        s ^= s << 25U;
        s ^= s >> 27U;
        return s * 0x2545'F491'4F6C'DD1DULL;
    }

    // every class (raw bits), finite values of moderate size, or a value next to the previous one (cancellation)
    double value(double previous) {
        auto const r = next();
        switch(r & 3U) {
        case 0: return fromBits(next());
        case 1:
        case 2:
            {
                std::uint64_t const exponent = 1023U - 60U + ((r >> 8U) % 121U);
                return fromBits((r & (1ULL << 63U)) | (exponent << 52U)
                                | (next() & 0x000F'FFFF'FFFF'FFFFULL));
            }
        default: return fromBits(bits(-previous) + ((r >> 8U) % 5U) - 2U);
        }
    }
};

constexpr auto edges = std::to_array<std::uint64_t>({
  0x0000'0000'0000'0000ULL,   // +0
  0x8000'0000'0000'0000ULL,   // -0
  0x3FF0'0000'0000'0000ULL,   // 1
  0xBFF0'0000'0000'0000ULL,   // -1
  0x3FE0'0000'0000'0000ULL,   // 0.5
  0x3FF8'0000'0000'0000ULL,   // 1.5
  0x4004'0000'0000'0000ULL,   // 2.5
  0x3FF0'0000'0000'0001ULL,   // 1 + 2^-52
  0x3FEF'FFFF'FFFF'FFFFULL,   // 1 - 2^-53
  0x3FD5'5555'5555'5555ULL,   // 1/3
  0x4009'21FB'5444'2D18ULL,   // pi
  0x0010'0000'0000'0000ULL,   // smallest normal
  0x000F'FFFF'FFFF'FFFFULL,   // largest subnormal
  0x0000'0000'0000'0001ULL,   // smallest subnormal
  0x8008'0000'0000'0000ULL,   // a negative subnormal
  0x7FEF'FFFF'FFFF'FFFFULL,   // largest finite
  0xFFEF'FFFF'FFFF'FFFFULL,   // most negative finite
  0x7FF0'0000'0000'0000ULL,   // +inf
  0xFFF0'0000'0000'0000ULL,   // -inf
  0x7FF8'0000'0000'0000ULL,   // quiet NaN
  0xFFF8'0000'0000'0001ULL,   // a negative quiet NaN with a payload
  0x7FF0'0000'0000'0001ULL,   // a signalling NaN
  0x41DF'FFFF'FFC0'0000ULL,   // 2^31 - 1
  0x41E0'0000'0000'0000ULL,   // 2^31
  0xC1E0'0000'0000'0000ULL,   // -2^31
  0xC1E0'0000'0020'0000ULL,   // -2^31 - 1
  0x41EF'FFFF'FFE0'0000ULL,   // 2^32 - 1
  0x41F0'0000'0000'0000ULL,   // 2^32
  0x3FDF'FFFF'FFFF'FFFFULL,   // 0.49999999999999994
  0x4340'0000'0000'0001ULL,   // 2^53 + 2
  0x7E37'E43C'8800'759CULL,   // 1e300
  0x01A5'6E1F'C2F8'F359ULL,   // 1e-300
});

constexpr auto intEdges = std::to_array<std::uint32_t>({0U,
                                                        1U,
                                                        0xFFFF'FFFFU,
                                                        0x7FFF'FFFFU,
                                                        0x8000'0000U,
                                                        0x8000'0001U,
                                                        0x0020'0000U,
                                                        0x00FF'FFFFU,
                                                        0x0100'0001U,
                                                        12345U});

constexpr unsigned randomCount = 20000;
constexpr unsigned diffLines   = 4;   // per function

// The DCP flushes a subnormal operand and a subnormal result to zero (RP2350 datasheet 3.6.2, md l.5918: "IEEE-compliant
// operations with the exception that denormals are flushed to zero on input and output"); the soft-float runtime
// does not. What the DCP should give: the soft-float result for the flushed operands, with a subnormal result flushed.
bool isSubnormal(double d) {
    return (bits(d) & 0x7FF0'0000'0000'0000ULL) == 0 && (bits(d) << 1U) != 0;
}

double ftz(double d) { return isSubnormal(d) ? fromBits(bits(d) & (1ULL << 63U)) : d; }

// A result the soft-float runtime rounded UP to the smallest normal value: tiny before rounding, so the DCP flushes it
// (tininess detected before rounding, as the M33 FPU's flush-to-zero mode does: RP2350 datasheet 3.7.3.5, md l.6915)
bool flushedBeforeRounding(double dcp,
                           double soft0) {
    return (bits(soft0) & ~(1ULL << 63U)) == 0x0010'0000'0000'0000ULL
        && bits(dcp) == (bits(soft0) & (1ULL << 63U));
}

bool flushedBeforeRoundingF(std::uint32_t dcp,
                            std::uint32_t soft0) {
    return (soft0 & 0x7FFF'FFFFU) == 0x0080'0000U && dcp == (soft0 & 0x8000'0000U);
}

float ftzF(float f) {
    auto const b = std::bit_cast<std::uint32_t>(f);
    return (b & 0x7F80'0000U) == 0 ? std::bit_cast<float>(b & 0x8000'0000U) : f;
}

// Is s the correctly rounded a + b (round to nearest, ties to even)? Decided exactly, on integers: a, b and s on the
// grid of the smallest of their last-bit weights, R = a + b - s in two's complement over 72 32-bit words (a double's
// range spans 2098 bits), then |R| against half the spacing of the doubles at s. The referee when the DCP and the
// runtime it replaced disagree on a sum: the gcc trees' libgcc (16.2.0, thumb/v8-m.main+fp/hard) rounds some sums of
// operands 32 binades apart one unit off, and the DCP is then the one that is right.
namespace Exact {
    constexpr unsigned words = 72;
    using Big                = std::array<std::uint32_t, words>;

    struct Parts {
        bool          negative;
        std::uint64_t mantissa;   // the value is mantissa * 2^exponent
        int           exponent;
    };

    Parts parts(double d) {
        auto const b = bits(d);
        auto const e = static_cast<int>((b >> 52U) & 0x7FFU);
        auto const f = b & 0x000F'FFFF'FFFF'FFFFULL;
        return e == 0 ? Parts{(b >> 63U) != 0, f, -1074}
                      : Parts{(b >> 63U) != 0, f | (1ULL << 52U), e - 1075};
    }

    void addShifted(Big&          r,
                    std::uint64_t m,
                    unsigned      shift,
                    bool          subtract) {
        Big t{};
        for(unsigned j = 0; j < 53; ++j) {
            if(((m >> j) & 1U) != 0) { t[(shift + j) / 32U] |= 1U << ((shift + j) % 32U); }
        }
        std::uint64_t carry = subtract ? 1U : 0U;   // subtract: add the complement plus one
        for(unsigned i = 0; i < words; ++i) {
            std::uint64_t const sum = std::uint64_t{r[i]}
                                    + (subtract ? std::uint64_t{~t[i]} : std::uint64_t{t[i]})
                                    + carry;
            r[i]                    = static_cast<std::uint32_t>(sum);
            carry                   = sum >> 32U;
        }
    }

    bool bit(Big const& r,
             unsigned   i) {
        return ((r[i / 32U] >> (i % 32U)) & 1U) != 0;
    }

    bool correctlyRounded(double a,
                          double b,
                          double s) {
        auto const finite = [](double d) {
            return (bits(d) & 0x7FF0'0000'0000'0000ULL) != 0x7FF0'0000'0000'0000ULL;
        };
        if(!finite(a) || !finite(b) || !finite(s)) { return false; }
        auto const pa   = parts(a);
        auto const pb   = parts(b);
        auto const ps   = parts(s);
        int const  grid = std::min({pa.exponent, pb.exponent, ps.exponent});
        Big        r{};
        addShifted(r, pa.mantissa, static_cast<unsigned>(pa.exponent - grid), pa.negative);
        addShifted(r, pb.mantissa, static_cast<unsigned>(pb.exponent - grid), pb.negative);
        addShifted(r, ps.mantissa, static_cast<unsigned>(ps.exponent - grid), !ps.negative);
        bool const rNegative = bit(r, words * 32U - 1U);
        if(rNegative) {   // |R|
            for(unsigned i = 0; i < words; ++i) { r[i] = ~r[i]; }
            std::uint64_t carry = 1U;
            for(unsigned i = 0; i < words; ++i) {
                std::uint64_t const sum = std::uint64_t{r[i]} + carry;
                r[i]                    = static_cast<std::uint32_t>(sum);
                carry                   = sum >> 32U;
            }
        }
        // half the spacing at s: 2^(exponent - 1), on the grid; below a power of two (towards zero) the spacing halves
        int        half = ps.exponent - 1 - grid;
        bool const belowMagnitude
          = ps.negative ? !rNegative : rNegative;   // the exact sum is nearer zero than s
        if(belowMagnitude && ps.mantissa == (1ULL << 52U) && ps.exponent > -1074) { --half; }
        // compare |R| with 2^half
        for(int i = static_cast<int>(words * 32U) - 1; i > half; --i) {
            if(bit(r, static_cast<unsigned>(i))) { return false; }
        }
        if(half < 0) { return true; }   // |R| < 2^half with half < 0 on an integer grid: R = 0
        if(!bit(r, static_cast<unsigned>(half))) { return true; }   // below half
        for(int i = half - 1; i >= 0; --i) {
            if(bit(r, static_cast<unsigned>(i))) { return false; }   // above half
        }
        return (ps.mantissa & 1U) == 0;   // a tie: to even
    }
}   // namespace Exact

struct Tally {
    std::string_view name;
    std::uint32_t    n{};
    std::uint32_t    diff{};   // neither the soft-float result nor its flushed form: a failure
    std::uint32_t
      flushed{};   // the soft-float result with subnormals flushed, as the datasheet says
    std::uint32_t nanPayload{};      // both NaN, other bits
    std::uint32_t undefinedDiff{};   // conversions outside the range C defines
    std::uint32_t
      referenceWrong{};   // the DCP correctly rounded where the runtime it replaced is not (Exact)

    void same(double a,
              double b,
              double dcp,
              double soft,
              double soft0,
              bool (*exact)(double,
                            double,
                            double) = nullptr) {
        ++n;
        if(bits(dcp) == bits(soft)) { return; }
        if(isNan(dcp) && isNan(soft)) {
            ++nanPayload;
            return;
        }
        if(bits(dcp) == bits(soft0) || (isNan(dcp) && isNan(soft0))
           || flushedBeforeRounding(dcp, soft0))
        {
            ++flushed;
            return;
        }
        if(exact != nullptr && exact(a, b, dcp) && !exact(a, b, soft)) {
            if(++referenceWrong <= diffLines) {
                UC_LOG_I("DCP|REFERENCE|{}|a={:#x}|b={:#x}|dcp={:#x} (exact)|runtime={:#x}",
                         name,
                         bits(a),
                         bits(b),
                         bits(dcp),
                         bits(soft));
            }
            return;
        }
        if(++diff <= diffLines) {
            UC_LOG_W("DCP|DIFF|{}|a={:#x}|b={:#x}|dcp={:#x}|soft={:#x}|flushed={:#x}",
                     name,
                     bits(a),
                     bits(b),
                     bits(dcp),
                     bits(soft),
                     bits(soft0));
        }
    }

    void sameInt(double        a,
                 double        b,
                 std::uint32_t dcp,
                 std::uint32_t soft,
                 std::uint32_t soft0,
                 bool          defined = true) {
        ++n;
        if(dcp == soft) { return; }
        if(!defined) {
            ++undefinedDiff;
            return;
        }
        if(dcp == soft0) {
            ++flushed;
            return;
        }
        if(++diff <= diffLines) {
            UC_LOG_W("DCP|DIFF|{}|a={:#x}|b={:#x}|dcp={:#x}|soft={:#x}|flushed={:#x}",
                     name,
                     bits(a),
                     bits(b),
                     dcp,
                     soft,
                     soft0);
        }
    }

    void sameFloat(double a,
                   float  dcp,
                   float  soft,
                   float  soft0) {
        ++n;
        auto const d  = std::bit_cast<std::uint32_t>(dcp);
        auto const s  = std::bit_cast<std::uint32_t>(soft);
        auto const s0 = std::bit_cast<std::uint32_t>(soft0);
        if(d == s) { return; }
        if(isNanF(dcp) && isNanF(soft)) {
            ++nanPayload;
            return;
        }
        if(d == s0 || flushedBeforeRoundingF(d, s0)) {
            ++flushed;
            return;
        }
        if(++diff <= diffLines) {
            UC_LOG_W("DCP|DIFF|{}|a={:#x}|dcp={:#x}|soft={:#x}|flushed={:#x}",
                     name,
                     bits(a),
                     d,
                     s,
                     s0);
        }
    }
};

struct Verdict {
    std::uint32_t ok{};
    std::uint32_t fail{};

    void judge(bool             pass,
               std::string_view what) {
        if(pass) {
            ++ok;
        } else {
            ++fail;
            UC_LOG_E("DCP|FAIL|{}", what);
        }
    }
};

Verdict verdict{};

void report(Tally const& t) {
    UC_LOG_I(
      "DCP|CHECK|{}|n={}|diff={}|flushed={}|nan_payload={}|undefined_diff={}|reference_wrong={}",
      t.name,
      t.n,
      t.diff,
      t.flushed,
      t.nanPayload,
      t.undefinedDiff,
      t.referenceWrong);
    verdict.judge(t.diff == 0, t.name);
}

// The flags of __aeabi_cdcmple / cdrcmple / cdcmpeq (RTABI 4.1.2: Z and C as a cmp of a with b, unordered C=1 Z=0)
#define FLAGS_OF(fn)                                                                      \
    [](double a, double b) {                                                              \
        register std::uint32_t r0 asm("r0") = static_cast<std::uint32_t>(bits(a));        \
        register std::uint32_t r1 asm("r1") = static_cast<std::uint32_t>(bits(a) >> 32U); \
        register std::uint32_t r2 asm("r2") = static_cast<std::uint32_t>(bits(b));        \
        register std::uint32_t r3 asm("r3") = static_cast<std::uint32_t>(bits(b) >> 32U); \
        std::uint32_t          apsr;                                                      \
        asm volatile("bl " #fn "\n\tmrs %[f], apsr"                                       \
                     : "+r"(r0), "+r"(r1), "+r"(r2), "+r"(r3), [f] "=r"(apsr)             \
                     :                                                                    \
                     : "r12", "lr", "cc", "memory");                                      \
        return apsr & 0x6000'0000U; /* Z, C */                                            \
    }

template<typename Each>
void forPairs(std::uint64_t seed,
              Each          each) {
    for(auto const a : edges) {
        for(auto const b : edges) { each(fromBits(a), fromBits(b)); }
    }
    Rng    rng{seed};
    double previous = 1.0;
    for(unsigned i = 0; i < randomCount; ++i) {
        double const a = rng.value(previous);
        double const b = rng.value(a);
        previous       = b;
        each(a, b);
    }
}

template<auto Dcp,
         auto Soft>
void checkBinary(std::string_view name,
                 bool (*exact)(double,
                               double,
                               double) = nullptr) {
    Tally t{name};
    forPairs(0x1234'5678'9ABC'DEF1ULL, [&](double a, double b) {
        t.same(a, b, Dcp(a, b), Soft(a, b), ftz(Soft(ftz(a), ftz(b))), exact);
    });
    report(t);
}

template<auto Dcp,
         auto Soft>
void checkCompare(std::string_view name) {
    Tally t{name};
    forPairs(0x0BAD'CAFE'1234'5678ULL, [&](double a, double b) {
        t.sameInt(a,
                  b,
                  static_cast<std::uint32_t>(Dcp(a, b)),
                  static_cast<std::uint32_t>(Soft(a, b)),
                  static_cast<std::uint32_t>(Soft(ftz(a), ftz(b))));
    });
    report(t);
}

template<typename Dcp,
         typename Soft>
void checkFlags(std::string_view name,
                Dcp              dcp,
                Soft             soft) {
    Tally t{name};
    forPairs(0x5555'AAAA'0F0F'F0F0ULL, [&](double a, double b) {
        t.sameInt(a, b, dcp(a, b), soft(a, b), soft(ftz(a), ftz(b)));
    });
    report(t);
}

template<typename Each>
void forValues(std::uint64_t seed,
               Each          each) {
    for(auto const a : edges) { each(fromBits(a)); }
    for(auto const a : edges) {   // the neighbours of each edge
        each(fromBits(a + 1U));
        each(fromBits(a - 1U));
    }
    Rng    rng{seed};
    double previous = 1.0;
    for(unsigned i = 0; i < randomCount; ++i) {
        previous = rng.value(previous);
        each(previous);
        // around the integers the conversions round or saturate at
        each(static_cast<double>(static_cast<std::int32_t>(rng.next())) + 0.5);
    }
}

void checkUnary() {
    Tally sq{"sqrt"};
    Tally f{"d2f"};
    Tally iz{"d2iz"};
    Tally uiz{"d2uiz"};
    forValues(0xFEED'FACE'0123'4567ULL, [&](double a) {
        sq.same(a, 0.0, __wrap_sqrt(a), __real_sqrt(a), ftz(__real_sqrt(ftz(a))));
        f.sameFloat(a,
                    __wrap___aeabi_d2f(a),
                    __real___aeabi_d2f(a),
                    ftzF(__real___aeabi_d2f(ftz(a))));
        // the conversion is defined where the truncated value fits (C 6.3.1.4)
        bool const intDefined  = a > -2147483649.0 && a < 2147483648.0;
        bool const uintDefined = a > -1.0 && a < 4294967296.0;
        iz.sameInt(a,
                   0.0,
                   static_cast<std::uint32_t>(__wrap___aeabi_d2iz(a)),
                   static_cast<std::uint32_t>(__real___aeabi_d2iz(a)),
                   static_cast<std::uint32_t>(__real___aeabi_d2iz(a)),
                   intDefined);
        uiz.sameInt(a,
                    0.0,
                    __wrap___aeabi_d2uiz(a),
                    __real___aeabi_d2uiz(a),
                    __real___aeabi_d2uiz(a),
                    uintDefined);
    });
    report(sq);
    report(f);
    report(iz);
    report(uiz);

    Tally      i2d{"i2d"};
    Tally      ui2d{"ui2d"};
    auto const each = [&](std::uint32_t v) {
        auto const i = __real___aeabi_i2d(static_cast<int>(v));
        auto const u = __real___aeabi_ui2d(v);
        i2d.same(0.0, 0.0, __wrap___aeabi_i2d(static_cast<int>(v)), i, i);
        ui2d.same(0.0, 0.0, __wrap___aeabi_ui2d(v), u, u);
    };
    for(auto const v : intEdges) {
        each(v);
        each(v + 1U);
        each(v - 1U);
    }
    Rng rng{0x0123'4567'89AB'CDEFULL};
    for(unsigned i = 0; i < randomCount; ++i) {
        auto const r = rng.next();
        each(static_cast<std::uint32_t>(r) >> ((r >> 32U) % 32U));   // every magnitude
    }
    report(i2d);
    report(ui2d);
}

// ---- cycles ----

constexpr unsigned benchCount = 256;

std::array<double, benchCount> benchA{};
std::array<double, benchCount> benchB{};

void fillBench() {
    Rng rng{0x7777'1111'2222'3333ULL};
    for(unsigned i = 0; i < benchCount; ++i) {
        // finite, positive, moderate: the common case (sqrt and the int conversions defined)
        benchA[i] = static_cast<double>(rng.next() >> 40U) / 1024.0 + 1.0;
        benchB[i] = static_cast<double>(rng.next() >> 40U) / 4096.0 + 0.5;
    }
}

template<typename Op>
std::uint32_t cyclesPerCall(Op op) {
    std::uint32_t volatile sink{};
    auto const start = Kvasir::Core::Debug::cycleCount();
    for(unsigned i = 0; i < benchCount; ++i) { sink = sink + op(benchA[i], benchB[i]); }
    return (Kvasir::Core::Debug::cycleCount() - start) / benchCount;
}

template<typename Dcp,
         typename Soft>
void bench(std::string_view name,
           Dcp              dcp,
           Soft             soft) {
    auto const d = cyclesPerCall(dcp);
    auto const s = cyclesPerCall(soft);
    UC_LOG_I("DCP|CYCLES|{}|dcp={}|soft={}", name, d, s);
}

// as a value the sink can take, so the call is not optimised out
std::uint32_t low(double d) { return static_cast<std::uint32_t>(bits(d)); }

void benchAll() {
    Kvasir::Core::Debug::enableCycleCounter();
    fillBench();
    // the loop around each call, measured alone: subtract it to compare
    UC_LOG_I("DCP|CYCLES|loop|{}", cyclesPerCall([](double a, double) { return low(a); }));
    bench(
      "dadd",
      [](double a, double b) { return low(__wrap___aeabi_dadd(a, b)); },
      [](double a, double b) { return low(__real___aeabi_dadd(a, b)); });
    bench(
      "dsub",
      [](double a, double b) { return low(__wrap___aeabi_dsub(a, b)); },
      [](double a, double b) { return low(__real___aeabi_dsub(a, b)); });
    bench(
      "dmul",
      [](double a, double b) { return low(__wrap___aeabi_dmul(a, b)); },
      [](double a, double b) { return low(__real___aeabi_dmul(a, b)); });
    bench(
      "ddiv",
      [](double a, double b) { return low(__wrap___aeabi_ddiv(a, b)); },
      [](double a, double b) { return low(__real___aeabi_ddiv(a, b)); });
    bench(
      "dcmplt",
      [](double a, double b) { return static_cast<std::uint32_t>(__wrap___aeabi_dcmplt(a, b)); },
      [](double a, double b) { return static_cast<std::uint32_t>(__real___aeabi_dcmplt(a, b)); });
    bench(
      "sqrt",
      [](double a, double) { return low(__wrap_sqrt(a)); },
      [](double a, double) { return low(__real_sqrt(a)); });
    bench(
      "d2f",
      [](double a, double) { return std::bit_cast<std::uint32_t>(__wrap___aeabi_d2f(a)); },
      [](double a, double) { return std::bit_cast<std::uint32_t>(__real___aeabi_d2f(a)); });
    bench(
      "d2iz",
      [](double a, double) { return static_cast<std::uint32_t>(__wrap___aeabi_d2iz(a)); },
      [](double a, double) { return static_cast<std::uint32_t>(__real___aeabi_d2iz(a)); });
    bench(
      "i2d",
      [](double a, double) { return low(__wrap___aeabi_i2d(static_cast<int>(low(a)))); },
      [](double a, double) { return low(__real___aeabi_i2d(static_cast<int>(low(a)))); });
    // what the compiler emits for a + b: the DCP's cycles when the wrap is in effect
    auto const plain = cyclesPerCall([](double a, double b) { return low(a + b); });
    auto const dcp
      = cyclesPerCall([](double a, double b) { return low(__wrap___aeabi_dadd(a, b)); });
    auto const soft
      = cyclesPerCall([](double a, double b) { return low(__real___aeabi_dadd(a, b)); });
    UC_LOG_I("DCP|CYCLES|a+b|{}|dcp dadd {}|soft dadd {}", plain, dcp, soft);
    verdict.judge(2U * plain < dcp + soft,
                  "a + b runs the DCP's dadd");   // nearer the DCP's cycles than soft-float's
}

// ---- interrupts and core 1 ----

// A chain of every arithmetic kind, from fixed inputs: the same bits on any core, with or without interrupts
std::uint64_t chain(unsigned count) {
    std::uint64_t hash = 0;
    double        x    = 1.0;
    for(unsigned i = 0; i < count; ++i) {
        double const a = static_cast<double>(static_cast<int>(i % 1000U)) * 0.001 + 0.5;
        x              = x * a + 1.0 / a;
        if(x > 1.0e6) { x = __builtin_sqrt(x); }
        // written negated so that a NaN takes this branch too
        if(!(x > -1.0e9 && x < 1.0e9)) {
            x = 1.0;
        }   // only a broken DCP gets here: the int cast stays defined
        x    = x - static_cast<double>(static_cast<int>(x)) * 0.5;
        hash = hash * 31U + bits(x);
    }
    return hash;
}

// volatile: chain() is pure, and an optimised build otherwise computes the second run as the first one's copy
unsigned volatile chainCount = 200'000;

namespace Isr {
    inline std::uint32_t volatile ticks = 0;
    inline std::uint32_t volatile engagedSeen
      = 0;   // the DCP was inside a canned sequence when the interrupt came
    inline std::uint32_t volatile wrong
      = 0;   // results of the interrupt's own arithmetic that were off
    inline std::uint32_t volatile running = 0;
    inline double volatile four           = 4.0;   // not constants to the compiler
    inline double volatile two            = 2.0;
}   // namespace Isr

// The DCP's engaged flag, as the routines read it: PCMP (mrc2, pico-sdk dcp_instr.inc.S), N set = engaged. Not RCMP
// (the mrc form of the same operands): that is the last read of a compare sequence and clears the flag (RP2350
// datasheet 3.6.2.3, md l.5607) - the first version of this example read it so, and main's chain came out different
// under the interrupt because every routine the interrupt called then skipped the save.
bool dcpEngaged() {
    std::uint32_t apsr{};
#ifdef __clang__
    asm volatile("mrc2 p4, #0, apsr_nzcv, c0, c0, #1\n\tmrs %0, apsr" : "=r"(apsr)::"cc");
#else
    asm volatile("mrc2 p4, #0, r15, c0, c0, #1\n\tmrs %0, apsr" : "=r"(apsr)::"cc");
#endif
    return (apsr & 0x8000'0000U) != 0;
}

inline std::uint64_t volatile core1Hash   = 0;
inline std::uint32_t volatile core1Done   = 0;
inline std::uint32_t volatile core1Cycles = 0;
}   // namespace

namespace Irq {
void onTick() {
    if(dcpEngaged()) { Isr::engagedSeen = Isr::engagedSeen + 1; }
    auto const k = Isr::ticks + 1U;
    Isr::ticks   = k;
    // exact results: (4k + 2) / 2 = 2k + 1, sqrt(k * k) = k
    double const d = static_cast<double>(static_cast<int>(k % 40000U));
    double const q = (d * Isr::four + Isr::two) / Isr::two;
    double const s = __builtin_sqrt(d * d);
    if(static_cast<int>(q) != static_cast<int>(2U * (k % 40000U) + 1U)
       || static_cast<int>(s) != static_cast<int>(k % 40000U) || !(q > d))
    {
        Isr::wrong = Isr::wrong + 1;
    }
    if(Isr::running != 0) { TickAlarm::arm(Clock::now() + 13us); }
}
}   // namespace Irq

[[noreturn]] void core1Main() {
    Kvasir::Core::Debug::enableCycleCounter();   // DWT is per core
    auto const start = Kvasir::Core::Debug::cycleCount();
    core1Hash        = chain(chainCount);
    core1Cycles      = Kvasir::Core::Debug::cycleCount() - start;
    core1Done        = 1;
    while(true) { asm volatile("wfe"); }
}

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I("DCP|START|133_dcp_double: the runtime's double functions on the RP2350's DCP");

    checkBinary<&__wrap___aeabi_dadd, &__real___aeabi_dadd>("dadd", &Exact::correctlyRounded);
    checkBinary<&__wrap___aeabi_dsub, &__real___aeabi_dsub>(
      "dsub",
      [](double a, double b, double s) { return Exact::correctlyRounded(a, -b, s); });
    checkBinary<&__wrap___aeabi_drsub, &__real___aeabi_drsub>(
      "drsub",
      [](double a, double b, double s) { return Exact::correctlyRounded(b, -a, s); });
    checkBinary<&__wrap___aeabi_dmul, &__real___aeabi_dmul>("dmul");
    checkBinary<&__wrap___aeabi_ddiv, &__real___aeabi_ddiv>("ddiv");
    checkCompare<&__wrap___aeabi_dcmpeq, &__real___aeabi_dcmpeq>("dcmpeq");
    checkCompare<&__wrap___aeabi_dcmplt, &__real___aeabi_dcmplt>("dcmplt");
    checkCompare<&__wrap___aeabi_dcmple, &__real___aeabi_dcmple>("dcmple");
    checkCompare<&__wrap___aeabi_dcmpge, &__real___aeabi_dcmpge>("dcmpge");
    checkCompare<&__wrap___aeabi_dcmpgt, &__real___aeabi_dcmpgt>("dcmpgt");
    checkCompare<&__wrap___aeabi_dcmpun, &__real___aeabi_dcmpun>("dcmpun");
    checkFlags("cdcmple", FLAGS_OF(__wrap___aeabi_cdcmple), FLAGS_OF(__real___aeabi_cdcmple));
    checkFlags("cdrcmple", FLAGS_OF(__wrap___aeabi_cdrcmple), FLAGS_OF(__real___aeabi_cdrcmple));
    checkFlags("cdcmpeq", FLAGS_OF(__wrap___aeabi_cdcmpeq), FLAGS_OF(__real___aeabi_cdcmpeq));
    checkUnary();

    benchAll();

    // the chain without interrupts, then with one every 13 us
    auto const quiet = chain(chainCount);
    Isr::running     = 1;
    TickAlarm::arm(Clock::now() + 13us);
    auto const start = Kvasir::Core::Debug::cycleCount();
    auto const noisy = chain(chainCount);
    auto const took  = Kvasir::Core::Debug::cycleCount() - start;
    Isr::running     = 0;
    UC_LOG_I(
      "DCP|ISR|chain {:#x} quiet, {:#x} with {} interrupts ({} found the DCP engaged, {} wrong), "
      "{} cycles",
      quiet,
      noisy,
      Isr::ticks,
      Isr::engagedSeen,
      Isr::wrong,
      took);
    verdict.judge(quiet == noisy, "chain the same under interrupts");
    verdict.judge(Isr::wrong == 0, "interrupt's own arithmetic");
    verdict.judge(Isr::engagedSeen > 0, "an interrupt landed inside a DCP sequence");

    // core 1: the same chain on its own DCP (it started at boot)
    auto const deadline = Clock::now() + 2s;
    while(core1Done == 0 && Clock::now() < deadline) {}
    UC_LOG_I("DCP|CORE1|running {}|done {}|chain {:#x}|{} cycles",
             Core1::running(),
             core1Done,
             core1Hash,
             core1Cycles);
    verdict.judge(core1Done != 0 && core1Hash == quiet, "core 1 chain");

    UC_LOG_I("DCP|DONE|ok={}|fail={}", verdict.ok, verdict.fail);

    HW::Every<Clock> blink{500ms, Clock::now()};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}
template struct Kvasir::Startup::Start<Startup>;
