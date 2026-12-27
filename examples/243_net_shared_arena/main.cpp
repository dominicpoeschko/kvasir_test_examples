// 243_net_shared_arena: twelve TCP connections on one slab of buffer memory. Rings of their own cost every connection
// its whole window for as long as the firmware runs, used or not; from the slab each takes blocks as its queues fill
// and gives them back as they empty. What has to be settled then is who finds a block when others hold them all.
//
// What it shows
//   - TcpSizing::arenaBlocks and the four figures beside it: what a connection is promised, how many are promised it,
//     and what is kept for one that holds nothing yet
//   - PortClass::service: a port that still answers while other connections hold everything they can get
//   - TcpSizing::linkRxBytes: the link chip's own receive ring shared out. More uploads than it has room for take
//     turns, where each on its own would fill it and lose frames
//   - the arena's state (`eth.stack.tcp.arenaUsage()`) and the counters of what it could not give:
//     `tcpOpenedShort`, `tcpArenaRefused`
//
// Set `sharedArena` to false and build again for the RAM the same windows take as rings of their own (an RP2350's: an
// RP2040 has not enough).
//
//   for i in $(seq 6); do nc kvasir-example.local 9001 < /dev/zero & done        # six that are never read
//   nc kvasir-example.local 9000                                                 # the status port answers
//   for i in $(seq 12); do head -c 4M /dev/zero | nc -N kvasir-example.local 9 & done; wait    # eleven move, one waits
#include "Net.hpp"
#include "Periodic.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Net/Handles.hpp>
#include <kvasir/Net/TextWriter.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/attributes.hpp>
#include <utility>

using namespace std::chrono_literals;

namespace {
constexpr bool sharedArena = true;

constexpr std::uint16_t uploadPort  = 9;   // RFC 863, discard
constexpr std::uint16_t statusPort  = 9000;
constexpr std::uint16_t silentPort  = 9001;
constexpr auto          statsPeriod = 5s;
// The silent port lets go of its connections this long after the last one came: a peer that went away behind a shut
// window cannot say so, and would keep its blocks.
constexpr auto holdFor = 60s;

// A full segment's payload: the MSS of 1460 less the timestamp option.
constexpr std::size_t segmentPayload = 1448;
// Full frames the W5500 keeps for its driver: each with its Ethernet header, and the length the chip puts before it.
constexpr std::size_t framesInRing
  = Kvasir::Wiznet::socket0BufferBytes / (1514 + Kvasir::Wiznet::macRawLengthBytes);
}   // namespace

struct ArenaSizing : NetSizing {
    static constexpr Kvasir::Net::TcpSizing tcp{
      .connections = 12,
      .listeners   = 3,
      // Handshakes under way: as many as there are connections, so that twelve may arrive at once.
      .backlog = 12,
      // With an arena the two are what one connection may grow to, not what it owns.
      .rxBytes = framesInRing * segmentPayload,
      .txBytes = 4096,
      // The slab, for all connections together.
      .arenaBlocks     = sharedArena ? 40 : 0,
      .arenaBlockBytes = 2048,
      // Promised to a connection, for each of its two rings: it can always receive and always answer.
      .arenaReservedBlocksPerConn = 1,
      // To how many at once. Promised to all twelve it would be 24 of the 40 blocks, most of them idle.
      .arenaReservingConnections = 8,
      // Left free by every ring that holds a block already: the first ones of a connection without a promise. The last
      // two are the service port's, once one listens.
      .arenaFloorBlocks = sharedArena ? 4 : 0,
      // What the link's receive ring takes, all connections together. The radio keeps no such ring.
      .linkRxBytes = HW::Board::wifi ? 0 : framesInRing * segmentPayload};
};

struct ArenaCfg : NetCfg {
    using Traits = Kvasir::Net::ResolvedTraits<ArenaSizing>;
};

namespace {
constexpr std::size_t silentConnections = 6;   // the first command above

// What rings may borrow beyond their promise.
constexpr std::size_t lentBlocks = ArenaCfg::Traits::tcpArenaBlocks
                                 - ArenaCfg::Traits::tcpArenaFloor
                                 - ArenaCfg::Traits::tcpArenaPromised;
static_assert(!sharedArena
                || silentConnections * ArenaSizing::tcp.rxBytes
                     > (lentBlocks + silentConnections) * ArenaSizing::tcp.arenaBlockBytes,
              "the silent connections cannot hold all there is to lend: nothing would run short");
}   // namespace

using ArenaEth = HW::NetLink::Eth<ArenaCfg>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::NetPinConfig,
                                         HW::LedPinConfig,   // LinkLed drives Pin::led
                                         HW::Trng,           // Entropy.hpp keys the stack from it
                                         Dma,
                                         Spi,
                                         ArenaEth>;

namespace {
/// Reads everything and keeps nothing.
template<typename Port>
class UploadSink {
public:
    explicit UploadSink(Port port) : port_{std::move(port)} {}

    template<typename TickT>
    void service(TickT const&) {
        port_.service(
          [&](auto& conn) {
              while(auto received = conn.receiveView()) {
                  bytes_ += static_cast<std::uint32_t>(received.bytes().size());
                  received.commit();
              }
          },
          [&](auto&) { ++accepted_; });
    }

    [[nodiscard]] std::uint32_t accepted() const { return accepted_; }

    [[nodiscard]] std::size_t open() const { return port_.active(); }

    /// Bytes read since the last call.
    [[nodiscard]] std::uint32_t takeInterval() { return std::exchange(bytes_, 0U); }

private:
    Port          port_;
    std::uint32_t accepted_{};
    std::uint32_t bytes_{};
};

template<typename Port>
UploadSink(Port) -> UploadSink<Port>;

/// An application that has stopped: it accepts and never reads, so what its peers send stays in their receive rings.
template<typename Port>
class SilentPort {
public:
    using time_point = typename Clock::time_point;

    explicit SilentPort(Port port) : port_{std::move(port)} {}

    template<typename TickT>
    void service(TickT const& tick) {
        port_.service([](auto&) {}, [&](auto&) { letGoAt_ = tick.now + holdFor; });
        if(tick.now >= letGoAt_ && port_.active() != 0) {
            UC_LOG_I("silent: {} connections held for {}, let go", port_.active(), holdFor);
            port_.closeAll();
        }
    }

    [[nodiscard]] std::size_t open() const { return port_.active(); }

private:
    Port       port_;
    time_point letGoAt_{};
};

template<typename Port>
SilentPort(Port) -> SilentPort<Port>;

/// One line to whoever connects: how the arena stands.
template<typename Port, typename EthT>
class StatusPort {
public:
    static constexpr auto portClass = Kvasir::Net::PortClass::service;

    StatusPort(Port  port,
               EthT& eth)
      : port_{std::move(port)}
      , eth_{eth} {}

    template<typename TickT>
    void service(TickT const&) {
        port_.service(
          [](auto& conn) {
              while(auto in = conn.receiveView()) {}
          },
          [&](auto& conn) { answer(conn); });
    }

    [[nodiscard]] std::uint32_t answered() const { return answered_; }

private:
    template<typename Conn>
    void answer(Conn& conn) {
        auto const                   arena = eth_.stack.tcp.arenaUsage();
        Kvasir::Net::TextWriter<128> line{};
        line.put("blocks ");
        line.putUint(static_cast<std::uint32_t>(arena.blocks));
        line.put(" free ");
        line.putUint(static_cast<std::uint32_t>(arena.free));
        line.put(" owed ");
        line.putUint(static_cast<std::uint32_t>(arena.owed));
        line.put(" peak ");
        line.putUint(static_cast<std::uint32_t>(arena.peak));
        line.put("\n");
        if(conn.send(line.view()) == line.size()) {
            ++answered_;
            conn.close();
        } else {
            conn.abort();   // half a line helps nobody
        }
    }

    Port          port_;
    EthT&         eth_;
    std::uint32_t answered_{};
};

template<typename Port,
         typename EthT>
StatusPort(Port,
           EthT&) -> StatusPort<Port,
                                EthT>;
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "243_net_shared_arena: {} connections on {} blocks of {} bytes: {} promised, {} kept, {} to "
      "lend",
      ArenaCfg::Traits::tcpConnections,
      ArenaCfg::Traits::tcpArenaBlocks,
      ArenaCfg::Traits::tcpArenaBlockBytes,
      ArenaCfg::Traits::tcpArenaPromised,
      ArenaCfg::Traits::tcpArenaFloor,
      lentBlocks);

    [[KVASIR_NO_DESTROY]] static Kvasir::Net::Node<ArenaEth> node{{.hostname = NetCfg::hostname},
                                                                  HW::harvestEntropy()};
    ArenaEth&                                                eth = HW::startNode(node);

    UploadSink               uploads{node.tcp(uploadPort)};
    SilentPort               silent{node.tcp(silentPort)};
    StatusPort               status{node.tcp(statusPort, Kvasir::Net::PortClass::service), eth};
    LinkLed<ArenaEth, Clock> led{eth};

    Kvasir::Net::ServiceGroup group{node, uploads, silent, status, led};

    HW::LinkWatcher<ArenaEth> link{};
    HW::Every<Clock>          stats{statsPeriod, Clock::now() + statsPeriod};

    while(true) {
        auto const tick = group.poll();
        link.onTick(tick, eth);

        if(stats.due(tick.now)) {
            auto const  arena    = eth.stack.tcp.arenaUsage();
            auto const& counters = eth.host.stats;
            UC_LOG_I(
              "arena: {} of {} blocks free, {} of them promised, at most {} in use; {} opened "
              "short, {} refused",
              arena.free,
              arena.blocks,
              arena.owed,
              arena.peak,
              counters.tcpOpenedShort,
              counters.tcpArenaRefused);
            UC_LOG_I(
              "uploads: {} open of {} accepted, {} bytes in {}; silent: {} open; status: {} "
              "answered",
              uploads.open(),
              uploads.accepted(),
              uploads.takeInterval(),
              statsPeriod,
              silent.open(),
              status.answered());
        }

        HW::NetLink::
          turn();   // the link's bus: timeouts of the queued SPI master (nothing on the radio)

        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
