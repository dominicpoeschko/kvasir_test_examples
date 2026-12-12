// 212_i2c_read_back: the device engine's read-back of every write group (kvasir_devices Engine/DeviceConfig.hpp
// EngineDefaults: readBackInterval, readBackDelay). Three I2C devices on a bus the example simulates, each Config with
// a read-back interval: a PCA9557 expander (the real description), a part whose Init writes its power mode (a
// description of the example's own), and a TMP1075 (the real description). Once all three hold their registers, the
// example resets the expander and the powered part behind the engine's back - their registers back at their power-up
// values while they keep answering, as a pulse on a reset pin too short to show as NAKs leaves them - and judges what
// the engine makes of it. One `READBACK|CHECK` line per check, then `READBACK|DONE|ok=..|fail=..`; then they run on.
//
// What it shows
//   - readBackInterval: every write group the chip can read back is read back this often (and readBackDelay after
//     each write) - nothing on the bus says a part was reset, only a read-back can tell
//   - a part whose Init only reads (the expander) has its write groups written again in the description's order - the
//     output latch before the directions drive the pins - without a bring-up: the link stays up
//   - a part whose Init writes registers (its power mode) is brought up again: the Init first, then its write groups
//   - either way bringUps() counts it, so broughtUp(seen) is where the application redoes what it set up beyond the
//     write groups, and no sample read from the reset part stands (valid() waits for the next one)
//   - a register that does not read back as written says so in its description: the TMP1075's configuration reads OS
//     as 0 and its unused low byte as FFh (Config::verify()), and is no mismatch
//
// The bus: a queued I2C master's shape (Kvasir::I2C::Queue::I2CRequest, submit(), Bus::Outcome) answered from the main
// loop by three register models instead of a peripheral, as in 183_fault_backoff. No wiring.
#include "Board.hpp"
#include "Periodic.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Devices/BusTypes.hpp>
#include <kvasir/Devices/I2C/Controller/Request.hpp>
#include <kvasir/Devices/I2C/Device.hpp>
#include <kvasir/Devices/I2C/chips/Pca9557.hpp>
#include <kvasir/Devices/I2C/chips/Tmp1075.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

namespace {
constexpr auto readBackEvery      = 250ms;
constexpr auto readBackAfterWrite = 20ms;
// how long the parts hold their registers before the reset: two read-backs of every group
constexpr auto holding = 2 * readBackEvery + 100ms;

// A part whose bring-up switches it on: its Init writes the power mode (0x10), which no write group holds. A part
// that lost its registers is off again, and only its Init puts that back.
struct PoweredPart {
    static constexpr std::string_view      name          = "POWERED";
    static constexpr Kvasir::I2C::Address7 address       = 0x2A;
    static constexpr std::size_t           registerBytes = 1;
    static constexpr std::array init{Kvasir::Engine::Step::write({.reg = 0x10, .payload = {0x01}})};

    struct Level {
        static constexpr auto       period = 100ms;
        static constexpr std::array steps{
          Kvasir::Engine::Step::read({.reg = 0x00, .count = 1, .offset = 0})};
        using Sample = std::uint8_t;

        [[nodiscard]] static constexpr Sample decode(Kvasir::Bytes data) { return data.u8(0); }
    };

    using Gain = Kvasir::Engine::Groups::Byte<0x01>;

    using Reads  = Kvasir::Engine::List<Level>;
    using Writes = Kvasir::Engine::List<Gain>;
};

// A register file: 32 registers of `width` bytes, MSB first, a pointer the prefix sets, and the registers written in
// order since the example last cleared `order`.
struct Model {
    std::uint8_t                     address;
    std::uint8_t                     width;
    std::array<std::uint8_t, 2 * 32> mem{};
    std::uint8_t                     pointer{};
    std::array<std::uint8_t, 8>      order{};
    std::uint8_t                     written{};
    void (*onWrite)(Model&,
                    std::uint8_t reg){};

    // byte `i` of register `reg`
    [[nodiscard]] std::uint8_t& at(std::size_t reg,
                                   std::size_t i) {
        return mem[((reg & 0x1FU) * width) + i];
    }

    [[nodiscard]] std::uint32_t word(std::uint8_t reg) const {
        std::uint32_t v = 0;
        for(std::size_t i = 0; i < width; ++i) { v = (v << 8U) | mem[((reg & 0x1FU) * width) + i]; }
        return v;
    }

    void set(std::uint8_t  reg,
             std::uint32_t v) {
        for(std::size_t i = width; i > 0; --i) {
            at(reg, i - 1) = static_cast<std::uint8_t>(v);
            v >>= 8U;
        }
    }
};

// The PCA9557 after a pulse on RESET: Output 0x00, Polarity 0xF0, Configuration 0xFF (its data sheet, Tables 7-5..7-7).
void resetExpander(Model& m) {
    m.set(0x01, 0x00);
    m.set(0x02, 0xF0);
    m.set(0x03, 0xFF);
}

std::array<Model, 3> models{
  {{.address = 0x18, .width = 1},
   {.address = 0x2A, .width = 1},
   // TMP1075 (its data sheet, Table 7-8): OS reads 0, the "Not used" low byte keeps its FFh
   {.address = 0x48, .width = 2, .onWrite = [](Model& m, std::uint8_t reg) {
        if(reg == 0x01) { m.set(0x01, ((m.word(0x01) & 0x7F00U) | 0x00FFU)); }
    }}}
};

Model& expander = models[0];
Model& powered  = models[1];
Model& sensor   = models[2];

struct SimBus {
    using Result  = Kvasir::Bus::Outcome;
    using Request = Kvasir::I2C::Queue::I2CRequest<16>;

    static inline std::array<Request, 8> queue{};
    static inline std::size_t            queued{};

    static bool submit(Request const& r) {
        if(queued == queue.size()) { return false; }   // full: the engine tries again next turn
        queue[queued] = r;
        queued        = queued + 1;
        return true;
    }

    static Result answer(Request& r) {
        auto const m = std::ranges::find(models, r.address, &Model::address);
        if(m == models.end()) { return Result::nack; }
        if(r.prefixBytes == 1) { m->pointer = std::to_integer<std::uint8_t>(r.prefix[0]); }
        if(r.sendData.size() % m->width != 0) { return Result::failed; }
        for(std::size_t i = 0; i < r.sendData.size(); i += m->width) {
            auto const reg = static_cast<std::uint8_t>(m->pointer & 0x1FU);
            for(std::size_t k = 0; k < m->width; ++k) {
                m->at(reg, k) = std::to_integer<std::uint8_t>(r.sendData[i + k]);
            }
            if(m->written < m->order.size()) {
                m->order[m->written] = reg;
                m->written           = static_cast<std::uint8_t>(m->written + 1);
            }
            if(m->onWrite != nullptr) { m->onWrite(*m, reg); }
            m->pointer = static_cast<std::uint8_t>(m->pointer + 1);
        }
        for(std::size_t i = 0; i < r.receiveData.size(); ++i) {
            r.receiveData[i] = std::byte{m->at(m->pointer + (i / m->width), i % m->width)};
        }
        return Result::ok;
    }

    // every queued request answered, oldest first, its callback run
    static void turn() {
        for(std::size_t i = 0; i < queued; ++i) { queue[i].callback(answer(queue[i])); }
        queued = 0;
    }
};

// Every write group the chip can read back, read back every 250 ms and 20 ms after each write.
struct ReadBack {
    static constexpr auto readBackInterval = readBackEvery;
    static constexpr auto readBackDelay    = readBackAfterWrite;
};

struct ExpanderConfig : ReadBack {
    static constexpr std::uint8_t address = 0x18;
};

struct PoweredConfig : ReadBack {
    static constexpr std::uint8_t address = 0x2A;
};

struct SensorConfig : ReadBack {
    static constexpr std::uint8_t address = 0x48;
};

using Pca9557 = Kvasir::I2C::Chips::Pca9557;
using Tmp1075 = Kvasir::I2C::Chips::Tmp1075<>;

Kvasir::I2C::Device<SimBus, Clock, Pca9557, ExpanderConfig>    io{};
Kvasir::I2C::Device<SimBus, Clock, PoweredPart, PoweredConfig> part{};
Kvasir::I2C::Device<SimBus, Clock, Tmp1075, SensorConfig>      temperature{};

static_assert(decltype(io)::verifies<Pca9557::Output> && decltype(io)::verifies<Pca9557::Direction>
                && decltype(io)::verifies<Pca9557::Polarity>,
              "the Config's read-back takes in every register of the expander");

// what the application set
constexpr std::uint8_t outputs    = 0x0F;
constexpr std::uint8_t directions = 0xF0;   // the low four pins outputs
constexpr std::uint8_t gain       = 0x5A;

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void verdict(std::string_view what,
             bool             good) {
    (good ? ok : fail) += 1;
    UC_LOG_I("READBACK|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}
}   // namespace

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    HW::logBoardBanner();
    UC_LOG_I(
      "212_i2c_read_back: every write group read back every {}, {} after each write; two parts "
      "reset "
      "behind the engine's back",
      readBackEvery,
      readBackAfterWrite);

    resetExpander(expander);
    sensor.set(0x0F, 0x7500);   // DIEID
    sensor.set(0x01, 0x00FF);   // its reset configuration
    sensor.set(0x00, 0x1900);   // 25.00 degC
    io.set<Pca9557::Output>(outputs);
    io.set<Pca9557::Direction>(directions);
    io.set<Pca9557::Polarity>(0x00);
    part.set<PoweredPart::Gain>(gain);
    temperature.modify<Tmp1075::Config>([](auto& c) { c.rate = Tmp1075::Rate::ms110; });

    enum class Stage : std::uint8_t { comingUp, holding, reset, done };
    auto                           stage       = Stage::comingUp;
    auto                           since       = Clock::now();
    auto const                     start       = since;
    std::uint16_t                  ioSeen      = 0;
    std::uint16_t                  ioUps       = 0;
    std::uint16_t                  partUps     = 0;
    bool                           ioDropped   = false;
    bool                           ioInvalid   = false;
    bool                           partDropped = false;
    bool                           held        = false;
    std::optional<Clock::duration> back{};

    HW::Every<Clock> blink{500ms};
    while(true) {
        io.turn();
        part.turn();
        temperature.turn();
        SimBus::turn();
        auto const now = Clock::now();

        switch(stage) {
        case Stage::comingUp:
            if(io.valid() && part.valid() && temperature.valid() && !io.pending() && !part.pending()
               && !temperature.pending())
            {
                stage = Stage::holding;
                since = now;
            } else if(now - start > 2s) {
                verdict("all three up and written", false);
                stage = Stage::done;
            }
            break;
        case Stage::holding:
            if(now - since > holding) {
                held = io.mismatches<Pca9557::Direction>() == 0
                    && part.mismatches<PoweredPart::Gain>() == 0
                    && expander.word(0x03) == directions && powered.word(0x10) == 0x01;
                // the reset: every register back at its power-up value, and the parts answer on
                ioSeen  = io.bringUps();
                ioUps   = io.bringUps();
                partUps = part.bringUps();
                resetExpander(expander);
                powered.set(0x10, 0x00);   // off
                powered.set(0x01, 0x00);
                expander.written = 0;
                powered.written  = 0;
                stage            = Stage::reset;
                since            = now;
            }
            break;
        case Stage::reset:
            ioDropped   = ioDropped || !io.answering();
            ioInvalid   = ioInvalid || !io.valid();
            partDropped = partDropped || !part.answering();
            if(!back && expander.word(0x01) == outputs && expander.word(0x02) == 0x00
               && expander.word(0x03) == directions && powered.word(0x10) == 0x01
               && powered.word(0x01) == gain)
            {
                back = now - since;
            }
            if((back && io.valid() && part.valid() && !io.pending() && !part.pending())
               || now - since > 2s)
            {
                verdict("held while nothing reset them: no mismatch, read back every interval",
                        held);
                verdict("both parts found reset, their registers back within one interval",
                        back.has_value() && *back < readBackEvery + readBackAfterWrite + 50ms);
                verdict("written in the description's order: Output before Direction",
                        expander.written >= 3 && expander.order[0] == 0x01
                          && expander.order[1] == 0x03 && expander.order[2] == 0x02);
                verdict("its Init only reads: no bring-up, the link stayed up", !ioDropped);
                verdict("counted as configured again: broughtUp() says so once",
                        io.bringUps() == ioUps + 1 && io.broughtUp(ioSeen)
                          && !io.broughtUp(ioSeen));
                verdict("no sample read from the reset part stood: valid() waited for the next",
                        ioInvalid);
                verdict("the part whose Init writes was brought up again, its Init's write first",
                        partDropped && powered.written >= 2 && powered.order[0] == 0x10
                          && powered.order[1] == 0x01 && part.bringUps() == partUps + 1);
                verdict(
                  "TMP1075: its configuration reads OS 0 and FFh in the low byte, and is no "
                  "mismatch",
                  temperature.mismatches<Tmp1075::Config>() == 0 && temperature.bringUps() == 1
                    && (sensor.word(0x01) & 0x7F00U) == 0x4000U);
                UC_LOG_I("READBACK|DONE|ok={}|fail={}|back after {}",
                         ok,
                         fail,
                         std::chrono::duration_cast<std::chrono::milliseconds>(
                           back.value_or(Clock::duration{})));
                stage = Stage::done;
            }
            break;
        case Stage::done: break;
        }
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
