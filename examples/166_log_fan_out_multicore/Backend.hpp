#pragma once

// 166_log_fan_out_multicore's log backend (EXAMPLES_LOG_BACKEND_HEADER): every record of both cores to two sinks.
//   - Rtt, the primary: an RttLog on two cores (RingLayout<TwoCores<CpuId>>), a thread ring and one ISR ring per core:
//     rings 0 core 0 thread, 1 core 0 ISR, 2 core 1 thread, 3 core 1 ISR. IsrPolicy::SingleLevel: one interrupt level
//     that may log - per core, since each core writes its own rings (perCoreIsrContexts). LossPolicy::Counted: a
//     lost-record line stays in it.
//   - Counter: level-blind, counts whole records per core and context. It keeps no guard: each (core, context) has a
//     slot of its own, and one level per core cannot preempt itself.
// The fan-out is FanOutBackendMulticore<CpuId, ...>: its own per-context state is per core too, and it hands the
// primary's perCoreIsrContexts on to Startup. -DEXAMPLE166_SHARED_CONTEXTS takes FanOutBackend (one core's contexts)
// instead, which the fan-out refuses (README: the message).
#include <chip/rp_common/Sio.hpp>
#include <chip/rp_common/WaitBounds.hpp>   // Register::CpuHzCeiling<Tag::User>: the loss policy's CPU ceiling
#include <cstddef>
#include <cstdint>
#include <span>
#include <uc_log/AlwaysAttached.hpp>
#include <uc_log/FanOutBackend.hpp>
#include <uc_log/RttLog.hpp>

namespace Fan {
using Rtt = uc_log::RttLog<
  uc_log::AlwaysAttached,
  uc_log::RingLayout<uc_log::TwoCores<Kvasir::Sio::CpuId>>,
  uc_log::Rings<4096, 1024>,
  uc_log::IsrPolicy::SingleLevel<>,
  uc_log::LossPolicy::Counted<Kvasir::Register::CpuHzCeiling<Kvasir::Tag::User>::value>>;

inline std::uint32_t inInterrupt() {
    std::uint32_t ipsr{};
    asm volatile("mrs %0, ipsr" : "=r"(ipsr));
    return (ipsr & 0x1FFU) != 0 ? 1U : 0U;
}

struct Counter {
    // [core * 2 + context]: core 0 thread, core 0 ISR, core 1 thread, core 1 ISR
    static inline std::uint32_t volatile records[4] = {};

    static void write(std::span<std::byte const>) {}

    static void finalizeTransfer() {
        auto const slot = (Kvasir::Sio::CpuId{}() != 0 ? 2U : 0U) + inInterrupt();
        records[slot]   = records[slot] + 1;
    }
};
}   // namespace Fan

namespace uc_log {
#ifdef EXAMPLE166_SHARED_CONTEXTS
template<>
struct ComBackend<Tag::User> : FanOutBackend<Fan::Rtt, Fan::Counter> {};
#else
template<>
struct ComBackend<Tag::User>
  : FanOutBackendMulticore<Kvasir::Sio::CpuId, Fan::Rtt, Fan::Counter> {};
#endif
}   // namespace uc_log
