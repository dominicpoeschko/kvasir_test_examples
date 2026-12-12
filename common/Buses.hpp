#pragma once
// The driver configurations the examples share: the I2C bus on the board's header, the SPI
// bus with its DMA channels, the ADC. Each was a block copied into a dozen examples; here it
// is one template per bus, with the per-example difference (the baud rate, the mode, the
// pins) as a template argument that stays visible at the example's `using` line:
//
//     using I2c = HW::I2cBus<Clock>;                 // 400 kHz, the usual
//     using I2c = HW::I2cBus<Clock, 100'000>;        // a 100 kHz part (50, 52)
//
//     using SpiStack = HW::SpiStack<1'000'000, Kvasir::Hal::ClockMode::mode0>;
//     using Spi      = SpiStack::Queued;             // Startup list: SpiStack::Dma, Spi
//
//     using Adc = Kvasir::ADC::ADCBase<HW::AdcConfig<true, HW::Pin::a0>>;
//
// The pins a driver owns (SDA/SCL, SCK/MOSI/MISO, the analog inputs) are configured by the
// driver; they are not in an example's PinConfig. Every DMA config here states its interrupt
// priority: the driver's default is 0, the highest, and a bus should not pre-empt the
// application's other interrupts by accident.
#include "Board.hpp"

#include <chip/rp_common/I2CQueued.hpp>
#include <chip/rp_common/SPIQueued.hpp>
#include <cstddef>
#include <ratio>

namespace HW {

// ---- I2C ----------------------------------------------------------------------------------

/// The board's I2C header (Board::I2cInstance on Pin::sda / Pin::scl). The SCL high/low
/// counts and the SDA hold time are computed from clockSpeed at compile time; the driver
/// configures the pins open-drain with a weak driver, as the bus wants. 400 kHz fast mode
/// unless a part wants less.
template<unsigned BaudRate = 400'000>
struct I2cConfig {
    static constexpr auto clockSpeed = clockSpeedValue;   // the DW I2C block counts clk_sys

    static constexpr auto instance       = Board::i2cInstance;
    static constexpr auto sdaPinLocation = Pin::sda{};
    static constexpr auto sclPinLocation = Pin::scl{};
    static constexpr auto baudRate       = BaudRate;
    static constexpr auto isrPriority    = 3;
};

/// The queued I2C driver on that header. `Queue` requests in flight (one device's request
/// per slot; Kvasir::I2C::Bus asserts it has at least as many as devices) and `Callback`
/// bytes of completion-callback storage per request: 16 holds the device engine's lambda
/// (08, 17..20, 30, 47..50, 53); a device whose transaction is one long write wants more
/// (51: 32, 52: 72 = one LCD row, 53: 80).
template<typename ClockT,
         unsigned    BaudRate = 400'000,
         std::size_t Queue    = 4,
         std::size_t Callback = 16>
using I2cBus = Kvasir::I2C::I2CBehaviorQueued<I2cConfig<BaudRate>, ClockT, Queue, Callback>;

// ---- SPI ----------------------------------------------------------------------------------

/// The board's SPI header (Board::SpiInstance on Pin::spi_sck / spi_mosi / spi_miso) with
/// the two DMA channels the driver moves frames on. One instantiation per example:
///
///   BaudRate          what the device takes; the PL022 counts clk_peri and never rounds up
///   Mode              Kvasir::Hal::ClockMode::mode0 .. mode3
///   Miso              Pin::spi_miso, or Kvasir::Io::NotUsed<> for a device that only
///                     listens (55: the MAX7219)
///   MaxBaudRateError  how far below BaudRate the reachable rate may land: the driver's 1 %
///                     unless a device does not care (55 allows 5 %: 4.81 MHz for 5 MHz
///                     from a 125 MHz clk_peri)
///   Channels          the DMA channels the DmaBase owns, ch0 (TX) and ch1 (RX)
///   CallbackSize      the DMA completion-callback storage; 8 holds the SPI device base's
///                     lambda (it captures `this`)
///
/// The chip select is the application's: an output, idle high, in its PinConfig (54..56).
template<unsigned               BaudRate,
         Kvasir::Hal::ClockMode Mode,
         typename Miso             = Pin::spi_miso,
         typename MaxBaudRateError = std::ratio<1, 100>,
         unsigned    Channels      = 2,
         std::size_t CallbackSize  = 8,
         typename Clock            = SystickClock>
struct SpiStack {
    struct DmaConfig {
        static constexpr auto numberOfChannels     = Channels;
        static constexpr auto callbackFunctionSize = CallbackSize;
        static constexpr auto isrPriority          = 3;
    };

    using Dma = Kvasir::DMA::DmaBase<DmaConfig>;

    /// Which two channels the SPI driver uses: A transmits, B receives.
    struct SpiDmaConfig {
        static constexpr auto channelA = Dma::Channel::ch0;
        static constexpr auto channelB = Dma::Channel::ch1;
        static constexpr auto priority = Dma::Priority::low;
    };

    struct SpiConfig {
        static constexpr auto clockSpeed = clockSpeedValue;   // the PL022 counts clk_peri

        static constexpr auto instance         = Board::spiInstance;
        static constexpr auto sclkPinLocation  = Pin::spi_sck{};
        static constexpr auto mosiPinLocation  = Pin::spi_mosi{};
        static constexpr auto misoPinLocation  = Miso{};
        static constexpr auto baudRate         = BaudRate;
        static constexpr auto maxBaudRateError = MaxBaudRateError{};
        static constexpr auto mode             = Mode;
        static constexpr auto isrPriority      = 3;
    };

    /// The queued master, the bus's only one (09: raw full-duplex frames; 54..56: device drivers):
    /// each request brings its own mode and clock ceiling, BaudRate is the fastest any of them is
    /// clocked; Queued::turn() once a loop turn times its transfers out.
    using Queued = Kvasir::SPI::SPIQueued<
      SpiConfig,
      Clock,
      Dma,
      Kvasir::SPI::
        QueuedDma<Dma, SpiDmaConfig::channelA, SpiDmaConfig::channelB, SpiDmaConfig::priority>>;
};

// ---- ADC ----------------------------------------------------------------------------------

/// The ADC block for polled conversions (Kvasir::ADC::ADCBase). The ADC runs from clk_adc,
/// 48 MHz off the USB PLL; a conversion takes 96 of those cycles, so 500 kS/s is the
/// ceiling. `Pins` are switched to analog by the driver (they are not in PinConfig);
/// `TempSensor` enables the on-chip sensor's channel (HW::Adc::TempChannel, AdcChannels.hpp).
/// The sample rate matters only for the free-running behaviours; 1 kS/s here is what the
/// polled examples (06, 18, 25, 29) had.
template<bool TempSensor, typename... Pins>
struct AdcConfig {
    static constexpr auto clockSpeed       = 48'000'000;
    static constexpr auto pins             = brigand::list<Pins...>{};
    static constexpr auto enableTempSensor = TempSensor;
    static constexpr auto sampleRate       = 1'000;
    static constexpr auto isrPriority      = 3;
};

/// The ADC free-running into DMA buffers (Kvasir::ADC::ADCDmaBehavior, 24): the same block
/// at a real sample rate (checked by the driver to be reachable within 0.5 %), with
/// `CallbackSize` bytes of storage for the buffer callback (8 holds a captureless lambda).
/// The temperature sensor stays off: a stream samples the pins.
template<unsigned SampleRate, std::size_t CallbackSize = 8, typename... Pins>
struct AdcStreamConfig : AdcConfig<false, Pins...> {
    static constexpr auto sampleRate           = SampleRate;
    static constexpr auto callbackFunctionSize = CallbackSize;
};

}   // namespace HW
