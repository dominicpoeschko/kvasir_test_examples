#pragma once

// 132_log_fan_out's log backend (EXAMPLES_LOG_BACKEND_HEADER): every record to three sinks.
//   - Rtt, the primary: warn and up on a logical channel of their own (LevelSplitRouter), a thread ring and one ISR
//     ring each - rings 0 info thread (1 KiB, small on purpose: a burst loses records), 1 info ISR, 2 warn thread,
//     3 warn ISR. IsrPolicy::SingleLevel: its Startup contract (every enabled interrupt that may log at one level,
//     SysTick's level 0 silent) goes through the fan-out to Startup. LossPolicy::Counted: its lost-record line stays in it.
//     One duplex channel, "echo" (DuplexChannels): the fan-out hands it on as its own (HW::ComBackend::DuplexChannel<0>).
//   - WarnBox: takes the record's level and keeps warn and up (a black box); it sees the thread only - every record
//     at warn or up in this example is logged from thread mode.
//   - Counter: level-blind, counts whole records per context (thread, interrupt).
#include <chip/rp_common/WaitBounds.hpp>   // Register::CpuHzCeiling<Tag::User>: the loss policy's CPU ceiling
#include <cstddef>
#include <cstdint>
#include <span>
#include <uc_log/AlwaysAttached.hpp>
#include <uc_log/ChannelRouter.hpp>
#include <uc_log/DuplexChannel.hpp>
#include <uc_log/FanOutBackend.hpp>
#include <uc_log/RttLog.hpp>

namespace Fan {
using Rtt = uc_log::RttLog<
  uc_log::AlwaysAttached,
  uc_log::RingLayout<uc_log::SingleCore,
                     uc_log::LevelSplitRouter<uc_log::LogLevel::warn,
                                              uc_log::LogLevel::error,
                                              uc_log::LogLevel::crit>>,
  uc_log::ChannelSizes<1024, 4096, 16384, 4096>,
  uc_log::DuplexChannels<uc_log::DuplexChannelConfig<"echo", 256, 64>>,   // 256 B up, 64 B down
  uc_log::IsrPolicy::SingleLevel<uc_log::SilentLevels<0>>,   // SysTick (level 0) never logs
  uc_log::LossPolicy::Counted<Kvasir::Register::CpuHzCeiling<Kvasir::Tag::User>::value>>;

inline std::uint32_t inInterrupt() {
    std::uint32_t ipsr{};
    asm volatile("mrs %0, ipsr" : "=r"(ipsr));
    return (ipsr & 0x1FFU) != 0 ? 1U : 0U;
}

struct WarnBox {
    static inline std::uint32_t volatile records = 0;
    static inline std::uint32_t volatile bytes   = 0;

    template<uc_log::LogLevel Level>
    static constexpr bool kept = Level >= uc_log::LogLevel::warn;

    template<uc_log::LogLevel Level>
    static void write(std::span<std::byte const> span) {
        if constexpr(kept<Level>) { bytes = bytes + span.size(); }
    }

    template<uc_log::LogLevel Level>
    static void finalizeTransfer() {
        if constexpr(kept<Level>) { records = records + 1; }
    }
};

struct Counter {
    // per context: a record in the thread can be preempted by one in an interrupt
    static inline std::uint32_t volatile records[2] = {};

    static void write(std::span<std::byte const>) {}

    static void finalizeTransfer() {
        auto const c = inInterrupt();
        records[c]   = records[c] + 1;
    }
};
}   // namespace Fan

namespace uc_log {
template<>
struct ComBackend<Tag::User> : FanOutBackend<Fan::Rtt, Fan::WarnBox, Fan::Counter> {};
}   // namespace uc_log
