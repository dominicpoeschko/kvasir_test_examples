// 200_core1_lockout: core 0 erases and programs the flash while core 1 runs from it.
//
// Every XIP-off stretch (Kvasir::Flash::XipDisabler: FlashOps, Flash::Region, BootInfo's boot ROM flash calls,
// Qmi) holds a Multicore::Core1Lockout::Guard in a multicore image: core 0 forces core 1's IO_IRQ_QSPI, which core 1
// routed to its NMI at its entry, and core 1 waits in a RAM handler until XIP is back. Core 1 here runs from flash on
// purpose - its loop and the table it reads through the uncached XIP window - and judges every word it reads.
//
// LOCKOUT|DONE|ok=..|fail=..
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chip/rp_common/FlashRegion.hpp>
#include <chip/rp_common/Multicore.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Register/Memory.hpp>
#include <kvasir/StartUp/SecondaryCore.hpp>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

// TIMER0: one counter for the chip, readable from both cores (HWConfigCommon.hpp)
using Clock = HW::TimerClock;

using Core1FaultHandler
  = Kvasir::Fault::HandlerFor<Kvasir::Fault::Options{.reserveBytes = 2048, .cleanUp = false},
                              Kvasir::Startup::Core1StackTop>;

namespace {
using Lockout = Kvasir::Multicore::Core1Lockout;

// one sector, the 10th from the end: clear of 15/107 (2 and 1), 15's raw record (5), i2c_testing's boot record (4
// and 3) and 177's mirror (8 and 7)
constexpr std::uint32_t flashEnd = HW::Board::flashBytes;
using Region = Kvasir::Flash::Region<flashEnd - 10 * Kvasir::Flash::sectorSize, 1>;

// Core 1's table: in flash (.rodata), read through the uncached window so every read reaches the flash
constexpr std::size_t tableWords = 256;

constexpr std::uint32_t tableWord(std::size_t i) { return static_cast<std::uint32_t>(i * 7U + 3U); }

constexpr auto table = [] {
    std::array<std::uint32_t, tableWords> t{};
    for(std::size_t i = 0; i != t.size(); ++i) { t[i] = tableWord(i); }
    return t;
}();

// What core 0 asks of core 1 (`mode`, echoed in `ack`)
enum Mode : std::uint32_t {
    run        = 0,   // the loop
    masked     = 1,   // the loop with its interrupts masked
    tryLockout = 2,   // core 1 asks for a lockout itself (it gets none)
};

struct Core1State {
    std::uint32_t volatile passes;     // table words read
    std::uint32_t volatile errors;     // ... that were wrong
    std::uint32_t volatile maxGapUs;   // the longest stretch between two passes
    std::uint32_t volatile resetGap;   // core 0: start maxGapUs over
    std::uint32_t volatile mode;
    std::uint32_t volatile ack;
    std::uint32_t volatile took;   // tryLockout: 1 took a lockout, 2 did not
};

Core1State core1{};

// core 1's pass, in flash: one table word through the uncached window
[[gnu::noinline]] bool readOne(std::size_t i) {
    auto const address = Kvasir::Flash::uncached(
      static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(table.data() + i)));
    return Kvasir::Memory::load<std::uint32_t>(address) == tableWord(i);
}
}   // namespace

// In flash on purpose (no KVASIR_CORE1_CODE): what the lockout protects
[[noreturn]] void core1Main();

[[noreturn]] void core1Main() {
    auto        last = Clock::now();
    std::size_t i    = 0;
    while(true) {
        auto const mode = core1.mode;
        if(mode == tryLockout) {
            Lockout::Guard const guard{};
            core1.took = guard.held() ? 1U : 2U;
        }
        auto const irqs = Kvasir::Core::IrqState::saveAndMask();
        if(mode != masked) { irqs.restore(); }
        core1.ack = mode;
        for(int n = 0; n != 64; ++n) {
            if(!readOne(i)) { core1.errors = core1.errors + 1U; }
            core1.passes   = core1.passes + 1U;
            i              = (i + 1) % tableWords;
            auto const now = Clock::now();
            auto const gap = static_cast<std::uint32_t>(
              std::chrono::duration_cast<std::chrono::microseconds>(now - last).count());
            last = now;
            if(core1.resetGap != 0U) {
                core1.resetGap = 0;
                core1.maxGapUs = 0;
            } else if(gap > core1.maxGapUs) {
                core1.maxGapUs = gap;
            }
        }
        if(mode == masked) { irqs.restore(); }
    }
}

constexpr auto launchTimeoutMs = 2000;

using Core1 = Kvasir::Startup::SecondaryCore<&core1Main,
                                             Kvasir::Startup::LaunchTimeout<Clock, launchTimeoutMs>,
                                             Core1FaultHandler>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Core1>;

namespace {
std::uint32_t ok{};
std::uint32_t fail{};

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("LOCKOUT|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

// {done, ok, fail} for a variant without log lines (kvasir_bench.py peek ... lockoutResult)
constexpr std::uint32_t resultDone = 0x600D'D0E5U;

struct Result {
    std::uint32_t volatile done;
    std::uint32_t volatile ok;
    std::uint32_t volatile fail;
};

[[gnu::used]] Result lockoutResult{};

bool waitAck(std::uint32_t mode) {
    core1.mode          = mode;
    auto const deadline = Clock::now() + 100ms;
    while(core1.ack != mode) {
        if(Clock::now() > deadline) { return false; }
    }
    return true;
}

void resetGap() {
    core1.resetGap      = 1;
    auto const deadline = Clock::now() + 100ms;
    while(core1.resetGap != 0U && Clock::now() < deadline) {}
}

std::array<std::byte, Region::pageBytes> page{};

void fill(std::uint32_t round) {
    for(std::size_t b = 0; b != page.size(); ++b) {
        page[b] = static_cast<std::byte>((b * 13U + round * 29U + 1U) & 0xFFU);
    }
}

bool readsBack() {
    std::array<std::byte, Region::pageBytes> back{};
    Region::readAt(0, back);
    return back == page;
}

// core 1 past two more passes: the one a lockout held has ended and logged its gap (core 0 lets go with a sev, core
// 1 has not run a pass yet when the erase returns)
void settle() {
    auto const passes   = core1.passes;
    auto const deadline = Clock::now() + 100ms;
    while(core1.passes - passes < 2U && Clock::now() < deadline) {}
}

// Core 0's stopwatch around an erase also holds taking the lockout (core 1 entering its NMI) and giving it (core 1
// waking from its wfe): core 1's longest gap is the erase less that (about 9 µs measured on an RP2350)
constexpr std::chrono::microseconds handover{50};

// one erase, timed on core 0, core 1's gap settled after it
std::chrono::microseconds erase() {
    auto const t0 = Clock::now();
    static_cast<void>(Region::eraseSector(0));
    auto const took = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0);
    settle();
    return took;
}
}   // namespace

int main() {
    HW::logBoardBanner();

    judge(Core1::running(), "core 1 runs (from flash)");
    judge(Lockout::armed, "core 1 armed its lockout at its entry");

    // core 1 undisturbed: its passes go on, its longest gap is short
    constexpr auto quietSpan = 20ms;
    resetGap();
    auto const passes0 = core1.passes;
    auto const t0      = Clock::now();
    while(Clock::now() - t0 < quietSpan) {}
    auto const quietGap = core1.maxGapUs;
    UC_LOG_I("LOCKOUT|QUIET|{} passes in {}|longest gap {}",
             core1.passes - passes0,
             quietSpan,
             std::chrono::microseconds{quietGap});
    judge(core1.passes - passes0 > 100U, "core 1 reads its flash table on and on");

    // ---- rounds: erase + program + read back, core 1 running from flash throughout
    constexpr std::uint32_t   rounds     = 10;
    auto const                lockouts0  = Lockout::lockouts;
    auto const                unanswered = Lockout::unanswered;
    auto const                errors0    = core1.errors;
    bool                      allBack    = true;
    bool                      stoodStill = true;
    std::chrono::microseconds longest{};
    for(std::uint32_t r = 0; r != rounds; ++r) {
        resetGap();
        auto const took = erase();
        auto const gap  = std::chrono::microseconds{core1.maxGapUs};
        // core 1 stood still for the whole erase: its longest gap covers the erase
        if(gap + handover < took) { stoodStill = false; }
        longest = std::max(longest, took);
        UC_LOG_I("LOCKOUT|ERASE|round {}|{}|core 1's longest gap {}", r, took, gap);
        fill(r);
        static_cast<void>(Region::programPage(0, page));
        if(!readsBack()) { allBack = false; }
    }
    auto const lockouts = Lockout::lockouts - lockouts0;
    UC_LOG_I("LOCKOUT|ROUNDS|{}|lockouts {}|unanswered {}|core 1 passes {} errors {}",
             rounds,
             lockouts,
             Lockout::unanswered - unanswered,
             core1.passes - passes0,
             core1.errors - errors0);
    judge(lockouts == 2 * rounds && Lockout::unanswered == unanswered,
          "every erase and every program locked core 1 out, and it answered");
    judge(allBack, "the sector reads back each round's page");
    judge(core1.errors == errors0, "core 1 read every flash word right");
    judge(stoodStill, "core 1 stood still through each erase");
    judge(quietGap * 10U < static_cast<std::uint32_t>(longest.count()),
          "and runs undisturbed otherwise (its quiet gap a tenth of an erase)");

    // ---- core 1 with its interrupts masked: the NMI takes it anyway
    judge(waitAck(masked), "core 1 masks its interrupts");
    {
        auto const before = Lockout::lockouts;
        resetGap();
        auto const took = erase();
        UC_LOG_I("LOCKOUT|MASKED|erase {}|core 1's longest gap {}",
                 took,
                 std::chrono::microseconds{core1.maxGapUs});
        judge(Lockout::lockouts == before + 1U
                && std::chrono::microseconds{core1.maxGapUs} + handover >= took,
              "a core 1 with PRIMASK set is locked out too (NMI)");
    }
    judge(waitAck(run), "core 1 unmasks");

    // ---- a Guard around a flash write: one lockout, not two
    {
        auto const before = Lockout::lockouts;
        {
            Lockout::Guard const outer{};
            {
                Lockout::Guard const inner{};
                judge(Lockout::depth == 2U && inner.held(), "nested: a Guard inside an outer one");
            }
            static_cast<void>(Region::eraseSector(0));   // the erase's own Guard nested as well
            judge(Lockout::depth == 1U, "the outer Guard still holds after the erase");
        }
        judge(Lockout::lockouts == before + 1U && Lockout::depth == 0U,
              "one lockout for the outer Guard, none for the nested ones");
    }

    // ---- core 1 asking: nothing (core 0 is not stopped by it)
    core1.took = 0;
    judge(waitAck(tryLockout) && waitAck(run) && core1.took == 2U,
          "a Guard on core 1 takes no lockout");

    judge(core1.errors == errors0, "core 1's table still right at the end");

    UC_LOG_I("LOCKOUT|DONE|ok={}|fail={}", ok, fail);
    lockoutResult.ok   = ok;
    lockoutResult.fail = fail;
    lockoutResult.done = resultDone;

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
