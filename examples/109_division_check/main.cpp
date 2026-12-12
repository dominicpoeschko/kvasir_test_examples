// 109_division_check: integer division at run time - the routines behind `/` and `%` on 64-bit and
// 32-bit integers - checked against the compiler's own constant evaluation.
//
// What it shows
//   - a 64-bit division is a library call on every core here: __aeabi_uldivmod / __aeabi_ldivmod.
//     On the RP2350 (and the Cortex-M4) they end in Kvasir's __udivmoddi4, which does the division
//     in at most three of the core's 32-bit UDIVs (Kvasir_SDK lib/compiler-rt/builtins/kvasir/
//     udivmoddi4_udiv.c); on the RP2040 the chip package wraps them onto the hardware divider
//   - a 32-bit division is one instruction on the Cortex-M33 and a call on the Cortex-M0+
//     (__aeabi_uidiv / __aeabi_idiv: the RP2040's divider again)
//   - the same expression evaluated twice: once by the compiler (a constant expression, the
//     reference) and once at run time with operands read through `volatile`, so it is really the
//     runtime's division; quotient and remainder must agree
//   - the operand matrix: every pair of 24 values around each boundary the routines branch on (16,
//     32, 48 and 64 bits, both signs), through unsigned and signed `/` and `%`, in 64 and 32 bits
//
// Judged by the device itself: `DIV|DONE|ok=N|fail=0`.
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstddef>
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
// Around the boundaries a 64-bit division branches on: a divisor of 16, 32 or more bits, a
// dividend whose upper word is below or above the divisor, quotient estimates that are one off.
constexpr std::array<std::uint64_t, 24> values64{1,
                                                 2,
                                                 3,
                                                 7,
                                                 10,
                                                 1'000,
                                                 1'000'003,
                                                 0xFFFF,
                                                 0x1'0000,
                                                 0x1'0001,
                                                 0x7FFF'FFFF,
                                                 0x8000'0000,
                                                 0xFFFF'FFFF,
                                                 0x1'0000'0000,
                                                 0x1'0000'0001,
                                                 0x1'FFFF'FFFF,
                                                 0xFFFF'0000'FFFF,
                                                 123'456'789'012'345'678,
                                                 0x7FFF'FFFF'FFFF'FFFF,
                                                 0x8000'0000'0000'0000,
                                                 0x8000'0000'8000'0000,
                                                 0xDEAD'BEEF'CAFE'F00D,
                                                 0xFFFF'FFFF'0000'0000,
                                                 0xFFFF'FFFF'FFFF'FFFF};

constexpr std::array<std::uint32_t, 12> values32{1,
                                                 2,
                                                 3,
                                                 10,
                                                 1'000,
                                                 0xFFFF,
                                                 0x1'0000,
                                                 0x1'0001,
                                                 0x7FFF'FFFF,
                                                 0x8000'0000,
                                                 0xDEAD'BEEF,
                                                 0xFFFF'FFFF};

enum class Op : std::uint8_t { udiv, urem, sdiv, srem };

constexpr std::array<std::string_view, 4> opNames{"unsigned /",
                                                  "unsigned %",
                                                  "signed /",
                                                  "signed %"};

// INT_MIN / -1 does not fit and is undefined: left out of the signed checks.
template<typename U>
constexpr bool defined(Op op,
                       U  a,
                       U  b) {
    using S = std::make_signed_t<U>;
    if(op == Op::udiv || op == Op::urem) { return true; }
    return !(static_cast<S>(a) == std::numeric_limits<S>::min() && static_cast<S>(b) == S{-1});
}

template<typename U>
constexpr U compute(Op op,
                    U  a,
                    U  b) {
    using S = std::make_signed_t<U>;
    switch(op) {
    case Op::udiv: return a / b;
    case Op::urem: return a % b;
    case Op::sdiv: return static_cast<U>(static_cast<S>(a) / static_cast<S>(b));
    case Op::srem: return static_cast<U>(static_cast<S>(a) % static_cast<S>(b));
    }
    return 0;
}

// The reference: every result computed by the compiler.
template<Op O, auto const& Values>
constexpr auto expected = [] {
    using U = typename std::remove_cvref_t<decltype(Values)>::value_type;
    std::array<U, Values.size() * Values.size()> r{};
    for(std::size_t i = 0; i < Values.size(); ++i) {
        for(std::size_t j = 0; j < Values.size(); ++j) {
            if(defined(O, Values[i], Values[j])) {
                r[i * Values.size() + j] = compute(O, Values[i], Values[j]);
            }
        }
    }
    return r;
}();

// Operands read through these: the optimiser cannot know them, so every division is the
// runtime's.
std::uint64_t volatile operandA64{};
std::uint64_t volatile operandB64{};
std::uint32_t volatile operandA32{};
std::uint32_t volatile operandB32{};

std::uint32_t ok{};
std::uint32_t failed{};
std::uint32_t logged{};

constexpr std::uint32_t maxLogged = 12;

void count(bool             pass,
           std::string_view what,
           unsigned         bits,
           std::uint64_t    a,
           std::uint64_t    b,
           std::uint64_t    got,
           std::uint64_t    expectedArg) {
    if(pass) {
        ++ok;
        return;
    }
    ++failed;
    if(logged++ < maxLogged) {
        UC_LOG_E("DIV|FAIL|{} {} bit|a={:#018x}|b={:#018x}|got {:#018x}|expected {:#018x}",
                 what,
                 bits,
                 a,
                 b,
                 got,
                 expectedArg);
    }
}

template<Op O>
void check64() {
    for(std::size_t i = 0; i < values64.size(); ++i) {
        for(std::size_t j = 0; j < values64.size(); ++j) {
            if(!defined(O, values64[i], values64[j])) { continue; }
            operandA64              = values64[i];
            operandB64              = values64[j];
            std::uint64_t const got = compute<std::uint64_t>(O, operandA64, operandB64);
            std::uint64_t const exp = expected<O, values64>[i * values64.size() + j];
            count(got == exp,
                  opNames[static_cast<std::size_t>(O)],
                  64,
                  values64[i],
                  values64[j],
                  got,
                  exp);
        }
    }
}

template<Op O>
void check32() {
    for(std::size_t i = 0; i < values32.size(); ++i) {
        for(std::size_t j = 0; j < values32.size(); ++j) {
            if(!defined(O, values32[i], values32[j])) { continue; }
            operandA32              = values32[i];
            operandB32              = values32[j];
            std::uint32_t const got = compute<std::uint32_t>(O, operandA32, operandB32);
            std::uint32_t const exp = expected<O, values32>[i * values32.size() + j];
            count(got == exp,
                  opNames[static_cast<std::size_t>(O)],
                  32,
                  values32[i],
                  values32[j],
                  got,
                  exp);
        }
    }
}

// A zero dividend, and a dividend one below and one above a multiple of the divisor: where a
// quotient estimate that is one off shows.
void checkAroundMultiples() {
    for(std::uint64_t const b : values64) {
        for(std::uint64_t const q :
            {std::uint64_t{0}, std::uint64_t{1}, std::uint64_t{0xFFFF'FFFF}})
        {
            if(b != 0 && q > std::numeric_limits<std::uint64_t>::max() / b) { continue; }
            for(std::uint64_t const delta : {std::uint64_t{0}, std::uint64_t{1}, b - 1}) {
                if(q * b > std::numeric_limits<std::uint64_t>::max() - delta) { continue; }
                std::uint64_t const a         = q * b + delta;
                operandA64                    = a;
                operandB64                    = b;
                std::uint64_t const quotient  = operandA64 / operandB64;
                std::uint64_t const remainder = operandA64 % operandB64;
                // delta < b unless b == 1 and delta == 1, where the quotient is one more
                std::uint64_t const expQ = delta < b ? q : q + delta / b;
                std::uint64_t const expR = delta < b ? delta : delta % b;
                count(quotient == expQ, "multiple /", 64, a, b, quotient, expQ);
                count(remainder == expR, "multiple %", 64, a, b, remainder, expR);
            }
        }
    }
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "109_division_check: {} x {} operand pairs in 64 bits, {} x {} in 32 bits, unsigned and "
      "signed, / and %",
      values64.size(),
      values64.size(),
      values32.size(),
      values32.size());

    check64<Op::udiv>();
    check64<Op::urem>();
    check64<Op::sdiv>();
    check64<Op::srem>();
    check32<Op::udiv>();
    check32<Op::urem>();
    check32<Op::sdiv>();
    check32<Op::srem>();
    checkAroundMultiples();

    UC_LOG_I("DIV|DONE|ok={}|fail={}", ok, failed);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
