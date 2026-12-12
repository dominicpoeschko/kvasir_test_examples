// 218_dma_addresses: what a DMA transfer's two sides can be - memory, handed over as a pointer, and a register,
// handed over as its address - without a cast at the call.
//
// What it shows
//   - Dma::start<channel, ChannelConfig>(dest, source, count): both sides are a Kvasir::BusAddress
//     (kvasir/Util/BusAddress.hpp), which takes a pointer (`buffer.data()`, `&word`) or a register's address
//     (`Regs::X::Addr::value`); the driver writes the 32 bits into READ_ADDR / WRITE_ADDR
//   - memory to memory by pointers, part of a buffer (`data() + offset`): the words outside stay untouched
//   - a register to memory: SYSINFO.CHIP_ID read `count` times by the DMA (the read address not incrementing) is the
//     word the CPU reads
//   - one word to many: a fill from `&word`, the read address fixed
//   - Kvasir::busAddress(p): the same 32 bits as a number, for a log line or arithmetic on them
//   - DMAADDR|DONE|ok=..|fail=..
#include "Board.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/BusAddress.hpp>
#include <peripherals/SYSINFO.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

struct DmaConfig {
    static constexpr auto numberOfChannels     = 1;
    static constexpr auto callbackFunctionSize = 0;
};

using Dma = Kvasir::DMA::DmaBase<DmaConfig>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma>;

namespace {
using SysInfo = Kvasir::Peripheral::SYSINFO::Registers<>;

constexpr auto channel = Dma::Channel::ch0;

constexpr Kvasir::DMA::ChannelConfig base{.priority       = Dma::Priority::low,
                                          .trigger        = Dma::TriggerSource::permanent,
                                          .size           = Dma::TransferSize::size32,
                                          .incrementRead  = true,
                                          .incrementWrite = true};
// the source stays where it is: a register, or one word of memory
constexpr Kvasir::DMA::ChannelConfig fixedSource = [] {
    auto c          = base;
    c.incrementRead = false;
    return c;
}();

constexpr std::size_t words  = 16;
constexpr std::size_t offset = 4;
constexpr std::size_t block  = 8;

std::array<std::uint32_t, words> source{};
std::array<std::uint32_t, words> destination{};
std::uint32_t                    fillWord{0xA5A5'5A5AU};

unsigned ok   = 0;
unsigned fail = 0;

void check(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
        UC_LOG_E("DMAADDR|FAIL|{}", what);
    }
}

// a few words at bus speed: done long before the deadline, or not at all
bool finished() {
    auto const deadline = Clock::now() + 10ms;
    while(!Dma::ready<channel>()) {
        if(Clock::now() >= deadline) { return false; }
    }
    return true;
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I("218_dma_addresses: pointers and register addresses as a DMA transfer's sides");

    for(std::uint32_t i = 0; i < words; ++i) { source[i] = 0x1000'0000U + i; }

    // 1. memory to memory, by pointers into the middle of both buffers
    destination.fill(0);
    Dma::start<channel, base>(destination.data() + offset, source.data() + offset, block);
    check(finished(), "memory to memory: the channel did not finish");
    bool copied = true;
    for(std::size_t i = 0; i < words; ++i) {
        bool const inside = i >= offset && i < offset + block;
        if(destination[i] != (inside ? source[i] : 0U)) { copied = false; }
    }
    check(copied, "memory to memory: the block, or a word outside it");
    UC_LOG_I("memory to memory: {} words from {:#010x} to {:#010x}",
             block,
             Kvasir::busAddress(source.data() + offset),
             Kvasir::busAddress(destination.data() + offset));

    // 2. a register to memory: its address is an integer, the buffer a pointer
    auto const chipId = Kvasir::Register::readWhole(SysInfo::CHIP_ID::FULLREGISTER);
    destination.fill(0);
    Dma::start<channel, fixedSource>(destination.data(), SysInfo::CHIP_ID::Addr::value, block);
    check(finished(), "register to memory: the channel did not finish");
    bool sameId = true;
    for(std::size_t i = 0; i < words; ++i) {
        if(destination[i] != (i < block ? chipId : 0U)) { sameId = false; }
    }
    check(sameId, "register to memory: CHIP_ID as the CPU reads it");
    UC_LOG_I("register to memory: CHIP_ID {:#010x} read {} times", chipId, block);

    // 3. one word to many: the address of an object
    destination.fill(0);
    Dma::start<channel, fixedSource>(destination.data(), &fillWord, words);
    check(finished(), "fill: the channel did not finish");
    bool filled = true;
    for(auto const w : destination) {
        if(w != fillWord) { filled = false; }
    }
    check(filled, "fill: every word");
    UC_LOG_I("fill: {} words of {:#010x} from {:#010x}",
             words,
             fillWord,
             Kvasir::busAddress(&fillWord));

    UC_LOG_I("DMAADDR|DONE|ok={}|fail={}", ok, fail);

    apply(set(HW::Pin::led{}));
    while(true) {
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
