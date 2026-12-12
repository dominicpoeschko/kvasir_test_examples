#pragma once
// HW::ClockSaboteur<Dma, Ch>: a DMA channel that breaks a clock source on purpose while a clock init runs - PLL_SYS
// powered down, or the crystal switched off, every 16 clk_sys cycles (the DMA's pacing timer 0, X/Y = 1/16) for longer
// than any bound: faster than a PLL locks or a crystal starts, slow enough to leave the bus to the core. A healthy board
// cannot be made to fail its clock init otherwise (186_clock_init_bounded, 43_clock_resus). Registers only: it may run
// inside a ClockSettings::coreClockInit(), before initMemory() - give the DmaBase no callbacks
// (callbackFunctionSize 0), so its start() and abort() write registers only.
//
// clk_ref and clk_sys go to the ring oscillator first (Kvasir::Clocks::onRingOscillator(), coreClockInit's own first
// switches, clk_ref divided to its ceiling) - for PLL_SYS only when clk_sys runs from it: the crystal and the PLLs can
// then stop without stopping the core. Never break a source clk_sys runs from - on the RP2040 a powered-down PLL_SYS under clk_sys stopped the core for good, and
// the debug port could not power up any more (kvasir-chip-rp-boot).
#include "Board.hpp"

#include <bit>
#include <chip/rp_common/clock_config.hpp>
#include <cstdint>
#include <utility>

#ifdef KVASIR_CHIP_RP2350
    #include "peripherals/ACCESSCTRL.hpp"
#endif

namespace HW {
namespace SaboteurDetail {
    using Clk      = Kvasir::Peripheral::CLOCKS::Registers<>;
    using XoscRegs = Kvasir::Peripheral::XOSC::Registers<>;
    using PllPwr   = Kvasir::Clocks::PllSys::PWR;

    // What the channel writes, again and again (flash constants: a boot's clock init runs before initMemory()).
    // PLL_SYS.PWR with every power-down bit set (its reset value, RP2040 datasheet Table 277, RP2350 8.6.5); XOSC.CTRL
    // ENABLE = DISABLE, FREQ_RANGE 1-15 MHz (RP2040 Table 260, RP2350 8.2.8).
    [[gnu::used]] inline constexpr std::uint32_t pllDown
      = PllPwr::pd.mask | PllPwr::dsmpd.mask | PllPwr::postdivpd.mask | PllPwr::vcopd.mask;
    [[gnu::used]] inline constexpr std::uint32_t xoscOff
      = Kvasir::Register::deposit(XoscRegs::CTRL::enable,
                                  std::to_underlying(XoscRegs::CTRL::ENABLEVal::disable))
      | Kvasir::Register::deposit(XoscRegs::CTRL::freq_range,
                                  std::to_underlying(XoscRegs::CTRL::FREQ_RANGEVal::_1_15mhz));

#ifdef KVASIR_CHIP_RP2350
    // The RP2350's bus filter lets the DMA write neither PLL_SYS nor XOSC: their ACCESSCTRL DMA bits reset to 0,
    // "Defaults to Secure, Privileged processor or debug access only" (RP2350 datasheet 10.6, Table 995 md l.45197,
    // XOSC md l.45135), and a blocked write is a bus error that stops the channel (the saboteur's first run on the
    // Feather did nothing). The DMA is let in while the saboteur runs. Every ACCESSCTRL write needs 0xacce in bits
    // 31:16 (md l.43167): the SVD's key field PASSWORD, which the field writes name (a write without it does not
    // compile).
    using PllAccess  = Kvasir::Peripheral::ACCESSCTRL::Registers<>::PLL_SYS;
    using XoscAccess = Kvasir::Peripheral::ACCESSCTRL::Registers<>::XOSC;

    // the DMA bit set; whether it was set before
    template<typename Access>
    bool letDmaIn() {
        bool const was = apply(read(Access::dma));
        apply(write(Access::PASSWORDValC::password), set(Access::dma));
        return was;
    }

    template<typename Access>
    void letDmaOut(bool was) {
        if(!was) { apply(write(Access::PASSWORDValC::password), clear(Access::dma)); }
    }
#else
    // the RP2040 has no bus filter: the DMA writes every block
    struct PllAccess {};

    struct XoscAccess {};

    template<typename>
    bool letDmaIn() {
        return true;
    }

    template<typename>
    void letDmaOut(bool) {}
#endif
}   // namespace SaboteurDetail

template<typename Dma, typename Dma::Channel Ch>
struct ClockSaboteur {
    // A running saboteur, to be stopped again: the channel aborted, the bus filter as it was.
    struct Sabotage {
        bool running{};
        bool dmaWasIn{};
        void (*restoreAccess)(bool){};
    };

    /// The crystal switched off while a clock init runs.
    static Sabotage breakCrystal() {
        if(!Kvasir::Clocks::onRingOscillator()) { return {}; }
        return start<SaboteurDetail::XoscAccess>(SaboteurDetail::XoscRegs::CTRL::Addr::value,
                                                 &SaboteurDetail::xoscOff);
    }

    /// PLL_SYS powered down while a clock init runs - clk_ref and clk_sys on the ROSC first if clk_sys runs from
    /// PLL_SYS; a tree whose clk_sys runs from clk_ref already (a degraded boot on the crystal) stays as it is.
    static Sabotage breakPllSys() {
        if(Kvasir::Clocks::sysOnPllSys() && !Kvasir::Clocks::onRingOscillator()) { return {}; }
        return start<SaboteurDetail::PllAccess>(SaboteurDetail::PllPwr::Addr::value,
                                                &SaboteurDetail::pllDown);
    }

    static void stop(Sabotage const& s) {
        if(!s.running) { return; }
        static_cast<void>(Dma::template abort<Ch>());
        s.restoreAccess(s.dmaWasIn);
    }

private:
    template<typename Access>
    static Sabotage start(std::uint32_t        target,
                          std::uint32_t const* word) {
        using D = typename Dma::Regs;
        using Kvasir::Register::value;
        bool const was = SaboteurDetail::letDmaIn<Access>();
        apply(write(D::TIMER0::x, value<std::uint32_t{1}>()),
              write(D::TIMER0::y, value<std::uint32_t{16}>()));
        Dma::template start<Ch,
                            Kvasir::DMA::ChannelConfig{.trigger        = Dma::TriggerSource::timer0,
                                                       .size           = Dma::TransferSize::size32,
                                                       .incrementRead  = false,
                                                       .incrementWrite = false}>(
          target,
          std::bit_cast<std::uint32_t>(word),
          0x0FFF'FFFFU);
        return Sabotage{true, was, &SaboteurDetail::letDmaOut<Access>};
    }
};
}   // namespace HW
