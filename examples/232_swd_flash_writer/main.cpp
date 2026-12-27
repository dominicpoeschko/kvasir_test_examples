// 232_swd_flash_writer: this board as a debug probe for a second RP2350 - its PIO drives the other chip's SWD
// (chip_rp_common pio/PioSwd.hpp, the Phy), kvasir_devices' Kvasir::Swd runs the debug port, a core's memory access
// port and the core on it (Dap, MemAp, CortexM), and Kvasir::Swd::Rp2350::FlashWriter flashes two sectors of one 64 KiB
// unit of the other chip's flash the way the Kvasir probe (kvasir_probe) flashes an image: planned by CRC-32, staged
// in the target's RAM, erased and programmed by its boot ROM's routines, verified by the target's own SHA-256 of the
// flash, the image's first sector programmed last. The same stack, without the probe around it. Judges itself:
// SWDFLASH|DONE|ok=..|fail=..
//
// What it shows
//   - PioSwd on two state machines and two DMA channels: SWCLK and SWDIO on `Pin::swclk` / `Pin::swdio`, the
//     clock it runs at
//   - Dap::attach(true): the RP2350's SW-DP woken from Dormant (its state at power-up and after RUN, RP2350
//     datasheet 3.5.1), DPIDR; Dap with a clock (`SwdClock`): a WAIT is waited for by time, not by tries
//   - Rp2350::matchSecurity: core 0's access port made to issue Secure accesses where the chip allows them (3.5.9.1)
//   - CortexM on that port: CPUID; FlashWriter::open() (the ROM's table walked, the chip reset into a stub, the flash
//     connected, the flash part ready and its id read, clk_sys measured and raised: clockInfo(), partId(), row())
//   - climbLadder(): the fastest read mode whose CRC of a sector equals the one in 03h (clockInfo().readMode)
//   - planUnit(): the unit's sectors hashed by the target's DMA sniffer against the two sectors' CRC-32s, a sector
//     of the unit the image does not have proven blank before a larger erase covers it, the erase kind of each half
//     (FlashPlan::decided); commit order: the image's first sector wanted where anything is, erased by the first call
//   - stage(): the second sector into a stage in the target's RAM, its CRC computed there; startErase() /
//     startProgram() / pollCall(): the routines started and polled, one look a call; startReadable(): the read mode
//     selected and the cache flushed behind the writes
//   - startVerify() / pollVerify(): the target's SHA-256 accelerator fed by its DMA from the flash, against this
//     board's sum of the bytes; then stageFirst() and startProgramFirst(): the first sector, the commit, verified
//     on its own
//   - planUnit() again: the same bytes are found held - nothing wanted, nothing erased
//   - close(false): the chip reset through its watchdog - its clocks and its flash interface as a reset leaves them -
//     and the target's own image booting behind it; both sectors read back through the memory access port once that
//     image runs, word by word
//   - the time of each step, and the outcome as a record in RAM too (`swdFlashResult`): this board is a probe itself,
//     often with nobody to decode its log - a debugger reads the record by its address (`kvasir_bench.py peek B T
//     swdFlashResult --typed`)
//
// The sectors: the 18th and the 17th from the end of a 2 MiB flash (one unit, `unitOffset`), which no example uses
// (notes/conventions.md, "flash cells": the last eight sectors of this board's flash are spoken for, the target's too
// if it runs these examples; they lie in the unit behind this one). A run writes patterns of its own (by the boot
// count), so each run programs.
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chip/rp_common/DMA.hpp>
#include <chip/rp_common/pio/PioSwd.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Swd/CortexM.hpp>
#include <kvasir/Swd/Dap.hpp>
#include <kvasir/Swd/MemAp.hpp>
#include <kvasir/Swd/targets/Rp2350.hpp>
#include <kvasir/Swd/targets/Rp2350Flash.hpp>
#include <kvasir/Swd/targets/Rp2350FlashPlan.hpp>
#include <kvasir/Util/Crc.hpp>
#include <span>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace Pin {
// the other chip's debug wire: GP0 -> SWCLK, GP1 -> SWDIO, GP2 -> its RUN (the Kvasir probe board's wiring)
using swclk = HW::Gpio<0>;
using swdio = HW::Gpio<1>;
using run   = HW::Gpio<2>;
}   // namespace Pin

// The other chip's RUN line is an input here, as on the probe (its firmware's makeInput): this board never pulls it -
// the reset that open() needs is the other chip's own watchdog's
struct PinConfig : HW::PinConfigBase {
    static constexpr auto initStepPinConfig
      = list(makeOutput(HW::Pin::led{}), makeInput(Pin::run{}));
};

struct DmaConfig {
    static constexpr auto channels
      = Kvasir::DMA::Channels<Kvasir::DMA::DMAChannel::ch2, Kvasir::DMA::DMAChannel::ch3>{};
    static constexpr auto interruptInstance    = 0;
    static constexpr auto callbackFunctionSize = 4;
};

using Dma = Kvasir::DMA::DmaBase<DmaConfig>;

struct SwdConfig {
    static constexpr auto clockSpeed  = HW::clockSpeedValue;
    static constexpr auto pioInstance = 1;
    static constexpr auto driverSm    = 0;
    static constexpr auto samplerSm   = 1;
    static constexpr auto maxDivider  = 32;
    using Swclk                       = Pin::swclk;
    using Swdio                       = Pin::swdio;
};

struct SwdDmaChannels {
    static constexpr auto txChannel = Dma::Channel::ch2;   // records into the driver
    static constexpr auto rxChannel = Dma::Channel::ch3;   // samples out of the sampler
    static constexpr auto priority  = Dma::Priority::high;
};

using SwdPhy = Kvasir::Swd::PioSwd<SwdConfig, HW::TimerClock, Dma, SwdDmaChannels>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::TimerClock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         PinConfig,
                                         Dma,
                                         SwdPhy::Entries>;

namespace {
/// The time the debug port and the flash writer wait by: the timer's microseconds since boot.
struct SwdClock {
    [[nodiscard]] std::chrono::microseconds now() const {
        return std::chrono::duration_cast<std::chrono::microseconds>(
          HW::TimerClock::now().time_since_epoch());
    }
};

using Dap      = Kvasir::Swd::Dap<SwdPhy, SwdClock>;
using Memory   = Kvasir::Swd::MemAp<Dap>;
using Cpu      = Kvasir::Swd::CortexM<Memory>;
using Writer   = Kvasir::Swd::Rp2350::FlashWriter<Cpu, SwdClock>;
namespace Plan = Kvasir::Swd::Rp2350::FlashPlan;

// The unit: the 64 KiB in front of the flash's last one (2 MiB, the smallest part a row has); in it the image's two
// sectors, its first (the lowest: the commit) and the one behind it.
constexpr std::uint32_t unitOffset    = 0x0020'0000U - (2U * Plan::unitBytes);
constexpr std::uint32_t unitAddress   = Writer::base + unitOffset;
constexpr unsigned      firstIndex    = 14;
constexpr unsigned      secondIndex   = 15;
constexpr std::uint32_t firstAddress  = unitAddress + (firstIndex * Writer::sectorBytes);
constexpr std::uint32_t secondAddress = unitAddress + (secondIndex * Writer::sectorBytes);
constexpr Plan::Mask    firstBit      = 1U << firstIndex;
constexpr Plan::Mask    secondBit     = 1U << secondIndex;
static_assert(Writer::isSector(firstAddress) && Writer::isSector(secondAddress)
                && firstAddress == 0x101E'E000U && secondAddress == 0x101E'F000U,
              "the 18th and 17th sector from the end of a 2 MiB flash, one unit");

constexpr std::size_t sectorWords = Writer::sectorBytes / 4;

// The boot count, in .noInit: patterns of each run's own, so the sectors differ from what the run before left.
struct Boots {
    static constexpr std::uint32_t magicValue = 0x5F1A'5232U;
    std::uint32_t                  magic;
    std::uint32_t                  count;
};

[[gnu::section(".noInit")]] Boots volatile boots;

// A step's time as a debugger reads it: 32 bits of microseconds.
using Micros32 = std::chrono::duration<std::uint32_t, std::micro>;

/// What the run came to, for a debugger that cannot decode the log: `magic` last, once the rest is written.
struct SwdFlashResult {
    std::uint32_t run;
    std::uint32_t ok;
    std::uint32_t fail;
    std::uint32_t dpidr;
    std::uint32_t cpuid;
    Micros32      open;
    Micros32      plan;     // climbLadder and planUnit
    Micros32      write;    // stage, erase and program calls, the read mode again
    Micros32      verify;   // the unit's SHA-256
    Micros32      commit;   // the first sector staged, programmed, verified
    Micros32      held;     // the second plan: the same bytes found held
    Micros32      readBack;
    std::uint32_t wanted;   // the first plan's wanted sectors (bit n: sector n of the unit)
    std::uint32_t erase;    // its erase kinds, half 0 | half 1 << 8 (FlashPlan::Erase)
    std::uint32_t
      firstPattern;   // the first sector's first word: the rest of both follow from it (xorshift32)
    std::uint32_t magic;   // resultMagic once done
};

constexpr std::uint32_t resultMagic = 0x5D0E'F1A6U;

// written whole at the run's end, published by the barriers there (its stores made before the magic's)
SwdFlashResult swdFlashResult{};

using Sector = std::array<std::uint32_t, sectorWords>;
Sector first{};
Sector second{};
Sector readBack{};

SwdPhy   phy{};
SwdClock swdClock{};

std::chrono::microseconds since(std::chrono::microseconds start) { return swdClock.now() - start; }

std::span<std::byte const,
          Writer::sectorBytes>
bytesOf(Sector const& s) {
    return std::as_bytes(std::span{s});
}

// The target's boot behind the chip's reset, up to an image that reads its flash (the boot ROM's path took 40 ms on
// a chip): waited for before the sectors are read back through the image's own flash set-up.
constexpr std::chrono::milliseconds bootTime{200};

void wait(std::chrono::microseconds time) {
    auto const until = swdClock.now() + time;
    while(swdClock.now() < until) {}
}

// SHA-256 of `bytes` on this board (FIPS 180-4: 4.1.2 functions, 4.2.2 constants, 5.3.3 initial value, 5.1.1
// padding, 6.2.2 the compression) - the sum the target's accelerator must find in its flash. In software: the board
// may be an RP2040, which has no SHA-256 block.
Writer::Sha256Sum sha256(std::span<std::byte const> bytes) {
    static constexpr std::array<std::uint32_t, 64> k{
      0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
      0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
      0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
      0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
      0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
      0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
      0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
      0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
      0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
      0xc67178f2};
    std::array<std::uint32_t, 8> h{0x6a09e667,
                                   0xbb67ae85,
                                   0x3c6ef372,
                                   0xa54ff53a,
                                   0x510e527f,
                                   0x9b05688c,
                                   0x1f83d9ab,
                                   0x5be0cd19};
    auto const rotr     = [](std::uint32_t x, unsigned n) { return (x >> n) | (x << (32U - n)); };
    auto const compress = [&](std::array<std::uint8_t, 64> const& block) {
        std::array<std::uint32_t, 64> w{};
        for(unsigned i = 0; i != 16; ++i) {
            w[i] = (std::uint32_t{block[4 * i]} << 24U) | (std::uint32_t{block[(4 * i) + 1]} << 16U)
                 | (std::uint32_t{block[(4 * i) + 2]} << 8U) | std::uint32_t{block[(4 * i) + 3]};
        }
        for(unsigned i = 16; i != 64; ++i) {
            std::uint32_t const s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3U);
            std::uint32_t const s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10U);
            w[i]                   = w[i - 16] + s0 + w[i - 7] + s1;
        }
        auto v = h;
        for(unsigned i = 0; i != 64; ++i) {
            std::uint32_t const s1  = rotr(v[4], 6) ^ rotr(v[4], 11) ^ rotr(v[4], 25);
            std::uint32_t const ch  = (v[4] & v[5]) ^ (~v[4] & v[6]);
            std::uint32_t const t1  = v[7] + s1 + ch + k[i] + w[i];
            std::uint32_t const s0  = rotr(v[0], 2) ^ rotr(v[0], 13) ^ rotr(v[0], 22);
            std::uint32_t const maj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
            for(unsigned j = 7; j != 0; --j) { v[j] = v[j - 1]; }
            v[4] += t1;
            v[0] = t1 + s0 + maj;
        }
        for(unsigned j = 0; j != 8; ++j) { h[j] += v[j]; }
    };
    std::array<std::uint8_t, 64> block{};
    std::size_t                  n{};
    for(std::byte const b : bytes) {
        block[n++] = static_cast<std::uint8_t>(b);
        if(n == block.size()) {
            compress(block);
            n = 0;
        }
    }
    std::uint64_t const bits = std::uint64_t{bytes.size()} * 8U;
    block[n++]               = 0x80;
    if(n > 56) {
        while(n != 64) { block[n++] = 0; }
        compress(block);
        n = 0;
    }
    while(n != 56) { block[n++] = 0; }
    for(unsigned i = 0; i != 8; ++i) {
        block[56 + i] = static_cast<std::uint8_t>(bits >> (56U - (8U * i)));
    }
    compress(block);
    Writer::Sha256Sum sum{};
    for(unsigned j = 0; j != 8; ++j) {
        for(unsigned b = 0; b != 4; ++b) {
            sum[(4 * j) + b] = static_cast<std::uint8_t>(h[j] >> (24U - (8U * b)));
        }
    }
    return sum;
}

// A routine started (startErase, startProgram, startProgramFirst, startReadable) polled to its end: one look a call,
// each with its bound in the writer (Error::timeout past it).
Kvasir::Swd::Result<void> finished(Writer&                          writer,
                                   Kvasir::Swd::Result<void> const& started) {
    if(!started) { return started; }
    while(true) {
        auto const done = writer.pollCall();
        if(!done) { return std::unexpected{done.error()}; }
        if(*done) { return {}; }
    }
}

// The target's SHA-256 of the unit's sectors `mask` against `expected`: true where equal.
Kvasir::Swd::Result<bool> verified(Writer&                  writer,
                                   Plan::Mask               mask,
                                   Writer::Sha256Sum const& expected) {
    if(auto const r = writer.startVerify(unitAddress, mask, expected); !r) {
        return std::unexpected{r.error()};
    }
    while(true) {
        auto const v = writer.pollVerify();
        if(!v) { return std::unexpected{v.error()}; }
        if(v->done) { return v->equal; }
    }
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    if(boots.magic != Boots::magicValue) {
        boots.magic = Boots::magicValue;
        boots.count = 0;
    }
    boots.count        = boots.count + 1;
    std::uint32_t seed = boots.count * 0x9E37'79B9U;
    for(auto* sector : {&first, &second}) {
        for(auto& w : *sector) {
            seed ^= seed << 13U;
            seed ^= seed >> 17U;
            seed ^= seed << 5U;
            w = seed;
        }
    }
    UC_LOG_I(
      "SWDFLASH|START|run {}|the other chip's unit at {:#010x}, sectors {:#010x} (first) and "
      "{:#010x}",
      boots.count,
      unitAddress,
      firstAddress,
      secondAddress);

    Dap      dap{phy, swdClock};
    Memory   memory{dap, Kvasir::Swd::Rp2350::Ap::core0};
    Cpu      cpu{memory};
    Writer   writer{cpu, swdClock};
    unsigned ok    = 0;
    unsigned fail  = 0;
    auto     judge = [&](bool good, std::string_view what) {
        (good ? ok : fail) += 1;
        if(!good) { UC_LOG_E("SWDFLASH|FAIL|{}", what); }
        return good;
    };

    SwdFlashResult result{};
    result.run          = boots.count;
    result.firstPattern = first[0];
    auto       t        = swdClock.now();
    auto const attached = dap.attach(true);
    if(judge(attached.has_value(), "attach: no SW-DP answers on the wire")) {
        UC_LOG_I("SWDFLASH|ATTACH|DPIDR {:#010x}|in {}|SWCLK {}",
                 *attached,
                 since(t),
                 SwdPhy::clock());
        result.dpidr      = *attached;
        auto const secure = Kvasir::Swd::Rp2350::matchSecurity(dap, Kvasir::Swd::Rp2350::Ap::core0);
        auto const cpuid  = cpu.cpuid();
        if(judge(secure.has_value() && cpuid.has_value(), "core 0's access port or CPUID refused"))
        {
            UC_LOG_I("SWDFLASH|CORE|CPUID {:#010x}|CSW changed for Secure accesses: {}",
                     *cpuid,
                     *secure);
            result.cpuid = *cpuid;

            t                 = swdClock.now();
            auto const opened = writer.open();
            if(judge(opened.has_value(), "open(): the flash not made ready")) {
                result.open = std::chrono::duration_cast<Micros32>(since(t));
                UC_LOG_I("SWDFLASH|OPEN|in {}|stages in the target's RAM: {}",
                         since(t),
                         writer.slots());
                // the clock the routines run on and the flash part they talk to
                auto const& clockInfo = writer.clockInfo();
                auto const  part      = writer.partId().value_or(Writer::PartId{});
                UC_LOG_I(
                  "SWDFLASH|CLOCK|raised: {}|measured: {}|clk_sys found {} to {}|limits from "
                  "{}|flash divisor {}|windows checked: {}|lowered {}",
                  clockInfo.rung == Kvasir::Swd::Rp2350::ClockRung::rosc,
                  clockInfo.measured,
                  clockInfo.foundLeast,
                  clockInfo.found,
                  clockInfo.bound,
                  clockInfo.divisor,
                  clockInfo.windowsChecked,
                  clockInfo.lowered);
                UC_LOG_I("SWDFLASH|PART|id {:#04x} {:#04x} {:#04x}|a row for it: {}|size {} bytes",
                         part[0],
                         part[1],
                         part[2],
                         writer.row().has_value(),
                         writer.size().bytes);

                // the plan: the read ladder on the image's own sectors, then the unit hashed and decided
                t                         = swdClock.now();
                std::array const where    = {firstAddress, secondAddress};
                std::array const crcs     = {Kvasir::Crc::Crc32::compute(bytesOf(first)),
                                             Kvasir::Crc::Crc32::compute(bytesOf(second))};
                Plan::Mask const present  = firstBit | secondBit;
                auto const       laddered = writer.climbLadder(where);
                auto             plan
                  = laddered
                    ? writer.planUnit(unitAddress, present, crcs)
                    : Kvasir::Swd::Result<Plan::UnitPlan>{std::unexpected{laddered.error()}};
                result.plan = std::chrono::duration_cast<Micros32>(since(t));
                if(judge(plan.has_value(), "climbLadder() / planUnit(): the unit not planned")) {
                    // commit order: whatever is written, the image's first sector is too - erased by the first call
                    // (by a sector erase of its own where its half has none), programmed last
                    if(plan->wanted != 0) {
                        plan->wanted |= firstBit;
                        auto& half = plan->erase[firstIndex / Plan::halfSectors];
                        if(half == Plan::Erase::none) { half = Plan::Erase::sectors; }
                    }
                    result.wanted = plan->wanted;
                    result.erase  = static_cast<std::uint32_t>(plan->erase[0])
                                  | (static_cast<std::uint32_t>(plan->erase[1]) << 8U);
                    UC_LOG_I(
                      "SWDFLASH|PLAN|read mode {}|wanted {:#06x}|owned {:#06x}|erase {} {}|blank "
                      "proofs {}|in {}",
                      static_cast<unsigned>(clockInfo.readMode),
                      plan->wanted,
                      plan->owned,
                      static_cast<unsigned>(plan->erase[0]),
                      static_cast<unsigned>(plan->erase[1]),
                      writer.counts().proofs,
                      since(t));
                    judge(plan->wanted == present, "planUnit(): both new sectors not wanted");

                    // the unit written: its second sector staged, the erase calls (the first sector's first), its
                    // program calls (the first sector left out), the read mode and the flushed cache behind them
                    t = swdClock.now();
                    Kvasir::Swd::Result<void> written{};
                    if(auto const staged = writer.stage(0, secondIndex, bytesOf(second), crcs[1]);
                       !staged || !*staged)
                    {
                        written = std::unexpected{staged ? Kvasir::Swd::Error::flashMismatch
                                                         : staged.error()};
                    }
                    auto const erases = Plan::eraseCalls(*plan, firstIndex, writer.eraseRunMost());
                    for(std::size_t i = 0; written && i != erases.size; ++i) {
                        written = finished(writer, writer.startErase(*plan, erases.calls[i]));
                    }
                    auto const programs
                      = Plan::programCalls(*plan, firstIndex, writer.programRunMost());
                    for(std::size_t i = 0; written && i != programs.size; ++i) {
                        written
                          = finished(writer, writer.startProgram(*plan, programs.calls[i], 0));
                    }
                    if(written) { written = finished(writer, writer.startReadable()); }
                    result.write = std::chrono::duration_cast<Micros32>(since(t));
                    UC_LOG_I("SWDFLASH|WRITE|{} erase calls, {} program calls|done: {}|in {}",
                             erases.size,
                             programs.size,
                             written.has_value(),
                             since(t));
                    judge(written.has_value(), "the unit's erase and program calls");

                    // the target's SHA-256 of the unit's sectors but the first, against this board's
                    t                 = swdClock.now();
                    auto const unitOk = written
                                        ? verified(writer, secondBit, sha256(bytesOf(second)))
                                        : Kvasir::Swd::Result<bool>{false};
                    result.verify     = std::chrono::duration_cast<Micros32>(since(t));
                    UC_LOG_I("SWDFLASH|VERIFY|the unit's SHA-256 equal: {}|in {}",
                             unitOk.value_or(false),
                             since(t));
                    judge(unitOk.value_or(false), "the unit's SHA-256 differs");

                    // the commit: the first sector programmed only behind a verified unit, then verified on its own
                    t                    = swdClock.now();
                    bool       committed = false;
                    auto const stagedA   = writer.stageFirst(bytesOf(first), crcs[0]);
                    if(unitOk.value_or(false) && stagedA && *stagedA
                       && finished(writer, writer.startProgramFirst(firstAddress))
                       && finished(writer, writer.startReadable()))
                    {
                        committed
                          = verified(writer, firstBit, sha256(bytesOf(first))).value_or(false);
                    }
                    result.commit = std::chrono::duration_cast<Micros32>(since(t));
                    UC_LOG_I(
                      "SWDFLASH|COMMIT|the first sector programmed last and its SHA-256 equal: "
                      "{}|in {}",
                      committed,
                      since(t));
                    judge(committed, "the first sector's commit");

                    // the same bytes planned again: held, nothing wanted
                    t                = swdClock.now();
                    auto const again = writer.planUnit(unitAddress, present, crcs);
                    result.held      = std::chrono::duration_cast<Micros32>(since(t));
                    UC_LOG_I("SWDFLASH|HELD|wanted {:#06x}|in {}",
                             again ? again->wanted : Plan::allSectors,
                             since(t));
                    judge(again.has_value() && again->wanted == 0,
                          "planUnit() of the same bytes: not found held");
                }
            }
            // The flashing ends in the chip's reset, whatever happened above: whatever open() and the writes made of
            // the clocks and the flash interface is put back by that reset, never by a reset of the core alone
            // (which would start the image on the flashing's clocks) - and the target's own image boots behind it.
            judge(writer.close(false).has_value(), "close(): the chip's reset");
            wait(bootTime);
            memory
              .forget();   // the reset is behind the access port: what was known of it is asked again
            if(opened) {
                t         = swdClock.now();
                bool same = true;
                for(auto const& [address, sector] :
                    {
                      std::pair{ firstAddress,  &first},
                      std::pair{secondAddress, &second}
                })
                {
                    auto const read = memory.read(address, std::span{readBack});
                    same            = same && read.has_value() && readBack == *sector;
                }
                judge(same, "the sectors read back through the access port differ");
                result.readBack = std::chrono::duration_cast<Micros32>(since(t));
                UC_LOG_I("SWDFLASH|READBACK|{} words equal: {}|in {}",
                         2 * sectorWords,
                         same,
                         since(t));
            }
            auto const state = cpu.status();
            judge(state.has_value() && !state->halted, "the target's image does not run");
        }
    }
    SwdPhy::release();
    UC_LOG_I("SWDFLASH|DONE|ok={}|fail={}", ok, fail);
    result.ok   = ok;
    result.fail = fail;
    // the magic last: each barrier makes the compiler store what is in front of it (its memory clobber)
    result.magic   = 0;
    swdFlashResult = result;
    asm volatile("" : : "r"(&swdFlashResult) : "memory");
    swdFlashResult.magic = resultMagic;
    asm volatile("" : : "r"(&swdFlashResult) : "memory");

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
