#pragma once
// Entropy for the network stack's 128-bit key (kvasir/Net/Isn.hpp): the RFC 6528 initial
// sequence numbers, the TCP timestamp offsets, the ephemeral ports, the DNS transaction
// ids. A constant key makes those computable by anyone holding the source, which is what
// makes a stub resolver spoofable. Node, every driver and NetStack take the key in their
// constructor, so the node is built with it:
//
//     [[KVASIR_NO_DESTROY]] static Kvasir::Net::Node<Eth> node{{.hostname = ...},
//                                                             HW::harvestEntropy()};
//
// inside main: global constructors run before the Startup list (Kvasir_SDK StartUp.hpp), so
// the TRNG would still be held in reset there.
//
// The RP2350 has a true random number generator (chip/rp_common/Trng.hpp): a ring
// oscillator sampled into a 192-bit register - "a block of 192 entropy bits" per generation
// (RP2350 datasheet 12.12.1). HW::Trng is the driver's default, the checked samples
// (decorrelator and statistical tests on): uniform words, a fill in about 1.3 ms (41_trng).
// Four fills (768 bits, ~5 ms at boot) go into the pool for 128 bits of key. Raw samples
// would be correlated (41_trng), so the key takes the checked ones.
//
// The RP2040 has no TRNG: there the ring oscillator's RANDOMBIT is sampled bit by bit (what
// wiznet_playground once did and the pico-sdk does), 512 bits stirred into the same pool.
// It is a weaker source: random only while the system clocks run from the XOSC/PLL, and by
// the datasheet's own words it "does not meet the requirements of randomness for security
// systems" (RP2040 datasheet 2.17.5). Its entropy per sample is not measured here; 512
// samples for a 128-bit key is a margin, not a guarantee.
//
// HW::Trng has to be in the Startup list of every example that calls this; on the RP2040 it
// is a placeholder with the driver's `next64()` shape, so the examples' Startup lists and
// harvestEntropy() are the same on both chips. The chip is told apart the way the chip
// package does it (chip/rp_common/*.hpp): by which chip header the package has.
#include "Board.hpp"

#include <cstdint>
#include <kvasir/Net/EntropyPool.hpp>

#ifdef KVASIR_CHIP_RP2040
    #include <chip/rp_common/Rosc.hpp>
#else
    #include <chip/rp_common/Trng.hpp>
#endif

namespace HW {

#ifdef KVASIR_CHIP_RP2040
/// The RP2040's stand-in for the TRNG: RANDOMBIT sampled a bit at a time.
struct Trng {
    // Nothing to set up (the ROSC runs from reset); the hook makes this a Startup-list entry.
    static void runtimeInit() {}

    [[nodiscard]] static bool randomBit() { return Kvasir::Rosc::randomBit() != 0; }

    /// 64 samples of RANDOMBIT, the same shape as the real driver's next64().
    [[nodiscard]] static std::uint64_t next64() {
        Kvasir::Net::EntropyPool bits{};
        bits.stirBits(randomBit);
        return bits.key().k0;
    }
};
#else
using Trng = Kvasir::Trng::Trng<>;
#endif

/// How many 64-bit words are stirred into the pool: on the RP2350 four fills of the 192-bit
/// register (12 words), on the RP2040 512 ring-oscillator samples (8 words).
inline constexpr int seedWords = Kvasir::PinConfig::isRp2040(Kvasir::Chip::part) ? 8 : 12;

/// The stack's 128-bit key (Kvasir::Net::SecretKey), for the Node's constructor.
[[nodiscard]] inline Kvasir::Net::SecretKey harvestEntropy() {
    Kvasir::Net::EntropyPool pool{};
    for(int word = 0; word < seedWords; ++word) { pool.stir(Trng::next64()); }
    return pool.key();
}

}   // namespace HW
