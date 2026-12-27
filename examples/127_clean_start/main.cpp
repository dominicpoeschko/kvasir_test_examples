// 127_clean_start: the image started the way a bootloader or a debugger starts it - not from a reset - with core
// state a reset would have cleared. Each step dirties one piece of that state and then jumps into its own reset
// vector as a bootloader does (MSP from word 0, `bx` to word 1, no reset); the start after it checks, from main,
// that Startup put everything back. Judges itself: CLEAN|DONE|ok=..|failed=..|skipped=..
//
// What it shows
//   - the naked reset entry (Kvasir_SDK StartUp.hpp, KVASIR_RESET_ENTRY_ASM): `cpsid i`, MSPLIM/PSPLIM = 0 (M33),
//     CONTROL = 0, MSP = the vector table's word 0 - before any compiled instruction, so a stale MSPLIM above SP
//     or CONTROL.SPSEL = 1 cannot break the first `sub sp`
//   - Detail::cleanCore() (core/StartUp.hpp Core::cleanCore()): SysTick stopped, PendSV/SysTick pending cleared, VTOR
//     (the only VTOR write of a start, step 9), FAULTMASK, CFSR/HFSR (M33)
//   - the RP clock switches poll CLK_*_SELECTED and write CLK_SYS_DIV / CLK_PERI_DIV (chip_rp_common
//     clock_config.hpp); clk_sys left divided by an image before is undivided again
//   - RP2040: PROC0_NMI_MASK = 0 and core 1 parked by FirstInitStep (chip_rp2040 StartUp.hpp)
//   - the watchdog stopped by FirstInitStep on both chips (chip_rp2040 / chip_rp2350 StartUp.hpp) until the image arms it
//
// Steps (M33 = RP2350, M0+ = RP2040; a step a core cannot take is reported as skipped):
//   0 SysTick running with TICKINT and a 100-cycle reload, PRIMASK clear: it fires all through the start
//   1 PendSV pending (no handler here: the unhandled-interrupt panic if it were taken), PRIMASK set
//   2 CONTROL.SPSEL = 1 with PSP in a buffer of its own: the start would run on the process stack
//   3 M33: MSPLIM 8 bytes below the initial SP: the entry's first stack use would be a STKOF UsageFault
//   4 M33: FAULTMASK = 1, PRIMASK = 0, a spare IRQ enabled and pending; M0+: PRIMASK = 1 and the same IRQ
//   5 RP2040: PROC0_NMI_MASK left set
//   6 CLK_SYS_DIV = 2 (and RP2350 CLK_PERI_DIV = 2): clk_sys runs at half speed until something writes it
//   7 M33: a UsageFault taken and returned from (a handler of the example's own skips the `udf`): CFSR keeps
//     UNDEFINSTR
//   8 the watchdog enabled with its longest timeout, as a watchdog reboot of the image before leaves it (only a
//     chip-level reset resets the watchdog): the start must stop it, or it bites an image that never uses it
//   9 VTOR left on a RAM copy of the vector table, as a boot ROM or bootloader that ran the image from a copy leaves
//     it: the start must point it back at the image's own table
// Every start also checks CONTROL = 0, IPSR = 0, MSPLIM = the stack's bottom and FAULTMASK = 0 (M33).
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <core/Barrier.hpp>
#include <cstdint>
#include <kvasir/Register/Register.hpp>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::TimerClock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
constexpr bool m33 = Kvasir::Chip::part != Kvasir::Chip::Part::rp2040;

// A software-only IRQ: RP2040 IRQs 26..31 are tied to zero, only an ISPR write pends them (RP2040 datasheet 2.3.2);
// RP2350 IRQ 46 is SPAREIRQ_IRQ_0 (RP2350 datasheet 3.2, Table 95). The image installs no handler.
constexpr std::uint32_t spareIrq = m33 ? 46U : 26U;

// Architectural registers (Armv6-M ARM DDI0419E B3.2, B3.3; Armv8-M ARM DDI0553B.y D1.2)
// through the core package's generated registers: fields through apply(), whole words (values, logged snapshots)
// through rd / wr (Register::readWhole / writeWhole)
template<typename Reg>
std::uint32_t rd() {
    return Kvasir::Register::readWhole(Reg::FULLREGISTER);
}

template<typename Reg>
void wr(std::uint32_t v) {
    Kvasir::Register::writeWhole(Reg::FULLREGISTER, v);
}

// a one-bit field reads 1 (enum-typed fields included)
template<typename Field>
bool readsOne(Field f) {
    return static_cast<std::uint32_t>(get<0>(apply(read(f)))) != 0;
}

using SystCsr = Kvasir::Peripheral::SYSTICK::Registers<>::CSR;
using SystRvr = Kvasir::Peripheral::SYSTICK::Registers<>::RVR;
using SystCvr = Kvasir::Peripheral::SYSTICK::Registers<>::CVR;
using Icsr    = Kvasir::Peripheral::SCB::Registers<>::ICSR;
using Vtor    = Kvasir::Peripheral::SCB::Registers<>::VTOR;
using Iser    = Kvasir::Peripheral::NVIC::Registers<>::ISER<spareIrq / 32U>;
using Ispr    = Kvasir::Peripheral::NVIC::Registers<>::ISPR<spareIrq / 32U>;

// CFSR / HFSR: Armv8-M only (step 7 runs on the M33); 0 on the M0+
std::uint32_t cfsr() {
#ifdef __ARM_ARCH_8M_MAIN__
    return rd<Kvasir::Peripheral::SCB::Registers<>::CFSR>();
#else
    return 0;
#endif
}

std::uint32_t hfsr() {
#ifdef __ARM_ARCH_8M_MAIN__
    return rd<Kvasir::Peripheral::SCB::Registers<>::HFSR>();
#else
    return 0;
#endif
}

// The jump's own marker: the spare IRQ's NVIC priority. A reset of any kind - power-on, watchdog, the debugger's
// SYSRESETREQ - sets every NVIC_IPR back to 0 (DDI0419E B3.4.7 / Table B3-18, DDI0553B.y D1.2.185: reset values 0), RAM survives
// all of them; Startup never writes this priority (the IRQ is in no list) and cleanCore() leaves NVIC_IPR alone.
// Word access: Armv6-M allows no byte access to NVIC_IPR (DDI0419E B3.4.7). 0x80 is a priority on both cores
// (2 bits on the RP2040, 4 on the RP2350).
using MarkerIpr = Kvasir::Peripheral::NVIC::Registers<>::IPR<spareIrq / 4U>;
using MarkerPri = MarkerIpr::PRI<spareIrq % 4U>;
// 0x80 in the byte: PRI is bits 7:6 on the M0+, 7:4 on the M33
constexpr std::uint32_t markerLevel = m33 ? 8U : 2U;

bool jumpMarked() { return get<0>(apply(read(MarkerPri::pri))) == markerLevel; }

// a field write of the word: still the word access NVIC_IPR needs, a read-modify-write
void markJump(bool on) { apply(write(MarkerPri::pri, on ? markerLevel : 0U)); }

// CLOCKS: CLK_SYS_DIV.INT, CLK_PERI_DIV.INT (RP2350 only; RP2040 datasheet Table 225, RP2350 Tables 592/595)
using SysDiv = Kvasir::Peripheral::CLOCKS::Registers<>::CLK_SYS_DIV;

std::uint32_t periDivInt() {
#ifdef KVASIR_CHIP_RP2040
    return 1U;   // the RP2040 has no CLK_PERI_DIV
#else
    using PeriDiv = Kvasir::Peripheral::CLOCKS::Registers<>::CLK_PERI_DIV;
    return get<0>(apply(read(PeriDiv::_int)));
#endif
}

void dirtyPeriDiv() {
#ifndef KVASIR_CHIP_RP2040
    using PeriDiv = Kvasir::Peripheral::CLOCKS::Registers<>::CLK_PERI_DIV;
    apply(write(PeriDiv::_int, Kvasir::Register::value<std::uint32_t, 2U>()));
#endif
}

// RP2040 SYSCFG.PROC0_NMI_MASK (RP2040 datasheet 2.21.2, Table 362): step 5, RP2040 only
std::uint32_t proc0NmiMask() {
#ifdef KVASIR_CHIP_RP2040
    return rd<Kvasir::Peripheral::SYSCFG::Registers<>::PROC0_NMI_MASK>();
#else
    return 0;
#endif
}

void setProc0NmiMask([[maybe_unused]] std::uint32_t v) {
#ifdef KVASIR_CHIP_RP2040
    wr<Kvasir::Peripheral::SYSCFG::Registers<>::PROC0_NMI_MASK>(v);
#endif
}

// WATCHDOG CTRL (ENABLE, PAUSE_*), LOAD (23:0). The counter steps once per 1 us tick, twice on the RP2040 (erratum
// RP2040-E1).
using WatchdogCtrl = Kvasir::Peripheral::WATCHDOG::Registers<>::CTRL;
using WatchdogLoad = Kvasir::Peripheral::WATCHDOG::Registers<>::LOAD;

// the image's own vector table (linker symbol, declared as a function)
std::uint32_t const* vectors() {
    return reinterpret_cast<std::uint32_t const*>(
      reinterpret_cast<std::uintptr_t>(&_LINKER_vectors_start_));
}

std::uint32_t addressOf(void (*f)()) {
    return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(f));
}

std::uint32_t control() {
    std::uint32_t v{};
    asm volatile("mrs %0, control" : "=r"(v));
    return v;
}

std::uint32_t ipsr() {
    std::uint32_t v{};
    asm volatile("mrs %0, ipsr" : "=r"(v));
    return v;
}

std::uint32_t msplim() {
    std::uint32_t v = 0;
#ifdef __ARM_ARCH_8M_MAIN__
    asm volatile("mrs %0, msplim" : "=r"(v));
#endif
    return v;
}

std::uint32_t faultmask() {
    std::uint32_t v = 0;
#ifndef __ARM_ARCH_6M__
    asm volatile("mrs %0, faultmask" : "=r"(v));
#endif
    return v;
}

constexpr std::array<std::string_view, 10> stepName{"SysTick running, PRIMASK clear",
                                                    "PendSV pending",
                                                    "CONTROL.SPSEL = 1",
                                                    "MSPLIM above SP",
                                                    m33 ? "FAULTMASK, IRQ pending"
                                                        : "PRIMASK, IRQ pending",
                                                    "PROC0_NMI_MASK set",
                                                    "clk_sys / clk_peri divided by 2",
                                                    "a UsageFault returned from",
                                                    "the watchdog left running",
                                                    "VTOR on a RAM copy"};

constexpr bool available(unsigned step) {
    if(step == 3 || step == 7) { return m33; }
    if(step == 5) { return !m33; }
    return true;
}

struct Tour {
    static constexpr std::uint32_t magicValue  = 0xC1EA'5747U;
    static constexpr std::uint32_t expectValue = 0x5E1F'0177U;
    std::uint32_t                  magic;
    std::uint32_t                  expect;   // set right before a jump, taken by the next start
    std::uint32_t                  step;     // the step that jumped
    std::uint32_t                  ok;
    std::uint32_t                  failed;
    std::uint32_t                  skipped;
    std::uint32_t cfsrBefore;   // step 7: what the returned fault left in CFSR / HFSR
    std::uint32_t hfsrBefore;
};

[[gnu::section(".noInit")]] Tour volatile tour;

// the process stack step 2 leaves selected: out of .bss and .stack, so the start may run on it without harm
[[gnu::section(".noInit")]] alignas(8) std::array<std::uint32_t,
                                                  512> processStack;

// steps 7 and 9: the vector table as RAM copy (step 7 with the example's own UsageFault and HardFault entries). 68
// entries on the RP2350 (16 + 52 IRQs), 42 on the RP2040 (16 + 26 IRQs); VTOR wants the table aligned to its size
// rounded up to a power of two (DDI0553B.y D1.2.272)
constexpr std::size_t vectorEntries = m33 ? 68U : 42U;
alignas(512) std::array<std::uint32_t,
                        128> ramVectors;

// skips the faulting 16-bit instruction (`udf #0`) and returns: the stacked PC + 2, on whichever stack took the frame
[[gnu::naked]] void skipFault() {
#ifndef __ARM_ARCH_6M__
    asm volatile(
      "tst lr, #4         \n"
      "ite eq             \n"
      "mrseq r0, msp      \n"
      "mrsne r0, psp      \n"
      "ldr r1, [r0, #24]  \n"
      "adds r1, r1, #2    \n"
      "str r1, [r0, #24]  \n"
      "bx lr              \n");
#endif
}

// What uf2-samdx1's check_start_application does: MSP from word 0, VTOR stays, branch to word 1. `control` and
// `limit` are the state a bootloader could have left: CONTROL with SPSEL and PSP set, MSPLIM (M33). PRIMASK as the
// caller left it.
[[noreturn]] void jumpToSelf(std::uint32_t                  control,
                             std::uint32_t                  psp,
                             [[maybe_unused]] std::uint32_t limit) {
    auto const* v = vectors();
    asm volatile(
      ".syntax unified    \n"
      "msr psp, %[psp]    \n"
      "msr control, %[c]  \n"
      "isb                \n"
      "msr msp, %[sp]     \n"
#ifdef __ARM_ARCH_8M_MAIN__
      "msr msplim, %[lim] \n"
#endif
      "bx %[entry]        \n"
      :
      : [psp] "r"(psp), [c] "r"(control), [sp] "r"(v[0]), [lim] "r"(limit), [entry] "r"(v[1])
      : "memory");
    __builtin_unreachable();
}

[[noreturn]] void dirtyAndJump(unsigned step) {
    std::uint32_t ctrl  = 0;
    std::uint32_t psp   = 0;
    std::uint32_t limit = 0;
    asm volatile("cpsid i" ::: "memory");
    switch(step) {
    case 0:
        wr<SystRvr>(100);
        wr<SystCvr>(0);
        apply(set(SystCsr::enable),
              set(SystCsr::tickint),
              set(SystCsr::clksource));   // CLKSOURCE = processor
        asm volatile("cpsie i" ::: "memory");
        break;
    case 1: apply(set(Icsr::pendsvset)); break;
    case 2:
        ctrl = 1U << 1;   // SPSEL
        psp  = static_cast<std::uint32_t>(
          reinterpret_cast<std::uintptr_t>(processStack.data() + processStack.size()));
        break;
    case 3: limit = addressOf(&_LINKER_stack_end_) - 8U; break;
    case 4:
#ifndef __ARM_ARCH_6M__
        asm volatile("cpsid f" ::
                       : "memory");   // FAULTMASK first: the pending IRQ must not be taken here
#endif
        apply(set(Iser::SETENA<spareIrq % 32U>::setena));
        apply(set(Ispr::SETPEND<spareIrq % 32U>::setpend));
        if constexpr(m33) { asm volatile("cpsie i" ::: "memory"); }
        break;
    case 5: setProc0NmiMask(1U << (spareIrq % 32U)); break;
    case 6:
        apply(write(SysDiv::_int, Kvasir::Register::value<std::uint32_t, 2U>()),
              write(SysDiv::frac, Kvasir::Register::value<std::uint32_t, 0U>()));
        dirtyPeriDiv();
        break;
    case 7:
        {
            auto const* v = vectors();
            for(std::size_t i = 0; i != vectorEntries; ++i) { ramVectors[i] = v[i]; }
            auto const handler = addressOf(&skipFault);
            ramVectors[3]      = handler;   // HardFault, should the UsageFault escalate
            ramVectors[6]      = handler;   // UsageFault
            Kvasir::Core::dsb();
            wr<Vtor>(
              static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(ramVectors.data())));
            // one asm on purpose: nothing of the compiler's between the barrier, the unmask and the fault
            asm volatile("dsb\n isb\n cpsie i\n udf #0\n cpsid i" ::: "memory");
            wr<Vtor>(addressOf(&_LINKER_vectors_start_));
            Kvasir::Core::dsb();
            Kvasir::Core::isb();
            // kept for the next start's line: a line logged here would be lost with the RTT block the jump rebuilds
            tour.cfsrBefore = cfsr();
            tour.hfsrBefore = hfsr();
        }
        break;
    case 8:
        // the longest timeout (16.7 s, 8.4 s on the RP2040), pause bits clear, as a watchdog reboot leaves it: should
        // the start not stop it, the next check says FAIL and the bite restarts the tour some seconds later
        apply(write(WatchdogLoad::load, Kvasir::Register::value<std::uint32_t, 0xFF'FFFFU>()));
        apply(set(WatchdogCtrl::enable),
              clear(WatchdogCtrl::pause_dbg0),
              clear(WatchdogCtrl::pause_dbg1),
              clear(WatchdogCtrl::pause_jtag));
        break;
    case 9:
        {
            // the table copied unchanged and VTOR left on the copy across the jump: only Core::cleanCore() puts it back
            auto const* v = vectors();
            for(std::size_t i = 0; i != vectorEntries; ++i) { ramVectors[i] = v[i]; }
            Kvasir::Core::dsb();
            wr<Vtor>(
              static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(ramVectors.data())));
            Kvasir::Core::dsb();
            Kvasir::Core::isb();
        }
        break;
    default: break;
    }
    jumpToSelf(ctrl, psp, limit);
}

void judge(unsigned         step,
           bool             good,
           std::string_view values) {
    if(good) {
        tour.ok = tour.ok + 1;
    } else {
        tour.failed = tour.failed + 1;
    }
    UC_LOG_I("CLEAN|CHECK|{}|{}|reached main|{}|{}",
             step,
             stepName[step],
             values,
             std::string_view{good ? "ok" : "FAIL"});
}

// clk_sys against the TIMER (clk_ref, the crystal): SysTick counts clk_sys, so 1 ms of TIMER time is ClockSpeed/1000
// SysTick cycles when clk_sys runs at ClockSpeed. In per mille of the expected count.
std::uint32_t clkSysPermille() {
    auto const t0 = HW::TimerClock::now();
    auto const c0 = Clock::now();
    while(HW::TimerClock::now() - t0 < 2ms) {}
    auto const sys
      = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - c0).count();
    return static_cast<std::uint32_t>(sys * 1000 / 2000);
}

// what every start must look like once main runs, and the step-specific part
void check(unsigned step) {
    std::uint32_t const c  = control();
    std::uint32_t const ip = ipsr();
    std::uint32_t const ml = msplim();
    std::uint32_t const fm = faultmask();
    bool const          core
      = c == 0 && ip == 0 && fm == 0 && (!m33 || ml == addressOf(&_LINKER_stack_start_));
    UC_LOG_I("CLEAN|CORE|CONTROL={:#x} IPSR={} MSPLIM={:#010x} FAULTMASK={} VTOR={:#010x}",
             c,
             ip,
             ml,
             fm,
             rd<Vtor>());

    switch(step) {
    case 0:
        judge(step,
              core && readsOne(SystCsr::enable) && readsOne(SystCsr::tickint)
                && readsOne(SystCsr::clksource) && rd<SystRvr>() != 100U,
              "SysTick as SystickClock wrote it");
        break;
    case 1: judge(step, core && !readsOne(Icsr::pendsvset), "PENDSVSET 0"); break;
    case 2: judge(step, core, "CONTROL 0 (main stack)"); break;
    case 3: judge(step, core, "MSPLIM = the stack's bottom"); break;
    case 4:
        judge(step,
              core && !readsOne(Ispr::SETPEND<spareIrq % 32U>::setpend)
                && !readsOne(Iser::SETENA<spareIrq % 32U>::setena),
              "FAULTMASK 0, the spare IRQ neither enabled nor pending");
        break;
    case 5: judge(step, core && proc0NmiMask() == 0, "PROC0_NMI_MASK 0"); break;
    case 6:
        {
            auto const permille = clkSysPermille();
            auto const sysInt   = get<0>(apply(read(SysDiv::_int)));
            auto const periInt  = periDivInt();
            UC_LOG_I("CLEAN|CLOCK|clk_sys {} per mille of {} Hz|SYS_DIV.INT={} PERI_DIV.INT={}",
                     permille,
                     HW::clockSpeedValue,
                     sysInt,
                     periInt);
            judge(step,
                  core && sysInt == 1 && periInt == 1 && permille > 990 && permille < 1010,
                  "dividers 1");
        }
        break;
    case 7:
        UC_LOG_I(
          "CLEAN|FAULT|before the jump CFSR={:#010x} HFSR={:#010x}|now CFSR={:#010x} HFSR={:#010x}",
          tour.cfsrBefore,
          tour.hfsrBefore,
          cfsr(),
          hfsr());
        judge(step, core && tour.cfsrBefore != 0 && cfsr() == 0 && hfsr() == 0, "CFSR 0, HFSR 0");
        break;
    case 8:
        UC_LOG_I("CLEAN|WATCHDOG|CTRL={:#010x}", rd<WatchdogCtrl>());
        judge(step, core && !readsOne(WatchdogCtrl::enable), "WATCHDOG CTRL.ENABLE 0");
        break;
    case 9:
        judge(step,
              core && rd<Vtor>() == addressOf(&_LINKER_vectors_start_),
              "VTOR on the image's own table");
        break;
    default: break;
    }
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();

    // a start after a jump of this tour, not after a reset (flash, debugger, power): the RAM record and the NVIC marker
    bool const tourStart
      = tour.magic == Tour::magicValue && tour.expect == Tour::expectValue && jumpMarked();
    tour.expect = 0;
    markJump(false);
    if(!tourStart) {
        (void)Kvasir::AnnouncedReset::waitForPrinter(3s);
        tour.magic   = Tour::magicValue;
        tour.ok      = 0;
        tour.failed  = 0;
        tour.skipped = 0;
        tour.step    = 0;
        UC_LOG_I("127_clean_start: a fresh start; {} steps, each a jump into the reset vector",
                 stepName.size());
    } else {
        check(tour.step);
        tour.step = tour.step + 1;
    }

    while(tour.step < stepName.size() && !available(tour.step)) {
        UC_LOG_I("CLEAN|SKIP|{}|{}|not on this core", tour.step, stepName[tour.step]);
        tour.skipped = tour.skipped + 1;
        tour.step    = tour.step + 1;
    }
    if(tour.step < stepName.size()) {
        UC_LOG_I("CLEAN|STEP|{}|{} -> jump", tour.step, stepName[tour.step]);
        // The start after the jump builds the RTT control block anew (.data); a probe read in flight would write
        // its old read offset back over it. So the jump is announced like a reset: the printer drains the ring and
        // stays off the chip until the start is done. Without a printer, a pause lets any other RTT reader finish.
        if(Kvasir::AnnouncedReset::announce(200ms) != Kvasir::AnnouncedReset::Outcome::acknowledged)
        {
            auto const until = Clock::now() + 100ms;
            while(Clock::now() < until) {}
        }
        tour.expect = Tour::expectValue;
        markJump(true);
        if(!jumpMarked()) {
            // a RAZ/WI priority field (DDI0419E B3.4.7): every start would look like a fresh one, and loop
            UC_LOG_C("CLEAN|FAIL|the NVIC marker does not stick: IPR={:#010x}", rd<MarkerIpr>());
            tour.failed = tour.failed + 1;
            tour.step   = static_cast<std::uint32_t>(stepName.size());
        } else {
            dirtyAndJump(tour.step);
        }
    }
    UC_LOG_I("CLEAN|DONE|ok={}|failed={}|skipped={}", tour.ok, tour.failed, tour.skipped);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
