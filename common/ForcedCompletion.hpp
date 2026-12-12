#pragma once
// HW::ForcedCompletion<Dma, Pulse>: a DMA completion interrupt that is no completion, for the examples that show a
// driver ignoring one (180_uart_tx_timeout, 187_uart_stream_tx_timeout). Channel `Pulse`, paced by the DMA's timer 1
// (X/Y = 1/1500: ~10 us at 150 MHz), writes the target channel's bit into INTF0 and then 0: the interrupt is forced for
// one timer period - "Write 1s to force the corresponding bits in INTS0. The interrupt remains asserted until INTF0 is
// cleared" (RP2350 datasheet Table 1274 md l.60390, RP2040 Table 140 md l.6671) - while the target channel goes on.
// DmaBase::onIsr then calls the target's callback, again and again while the force lasts, with the channel not done:
// what a completion that arrives late on another core, or one an abort elsewhere raises, looks like to a driver.
// The pulse channel's own completion has no callback (its slot is left empty). Give the DmaBase one channel more.
#include "Board.hpp"

#include <array>
#include <bit>
#include <chip/rp_common/DMA.hpp>
#include <chrono>
#include <cstdint>

namespace HW {
template<typename Dma, typename Dma::Channel Pulse>
struct ForcedCompletion {
    static constexpr Kvasir::DMA::ChannelConfig cfg{.trigger        = Dma::TriggerSource::timer1,
                                                    .size           = Dma::TransferSize::size32,
                                                    .incrementRead  = true,
                                                    .incrementWrite = false};

    static inline std::array<std::uint32_t, 2> words{};

    /// Force channel `Target`'s completion interrupt for one timer-1 period; true once the pulse channel finished
    /// (within 1 ms).
    template<typename Dma::Channel Target,
             typename Clock>
    static bool fire() {
        using D = typename Dma::Regs;
        words   = {1U << static_cast<unsigned>(Target), 0U};
        apply(write(D::TIMER1::x, Kvasir::Register::value<std::uint32_t{1}>()),
              write(D::TIMER1::y, Kvasir::Register::value<std::uint32_t{1500}>()));
        Dma::template start<Pulse, cfg>(D::INTF0::Addr::value,
                                        std::bit_cast<std::uint32_t>(words.data()),
                                        words.size());
        auto const end = Clock::now() + std::chrono::milliseconds{1};
        while(!Dma::template ready<Pulse>() && Clock::now() < end) {}
        return Dma::template ready<Pulse>();
    }
};
}   // namespace HW
