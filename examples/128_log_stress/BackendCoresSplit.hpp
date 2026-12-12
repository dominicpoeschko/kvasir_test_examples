#pragma once

// 128_log_stress_cores_split: both cores, each with a LevelSplitRouter - per core warn and above (the ISR producers,
// LOG_STRESS_ISR_WARN) on a logical channel of their own: core 0 channels 0-3, core 1 channels 4-7 (thread, ISR per
// logical channel), the two axes of uc_log's RingLayout at once.
#include <chip/rp_common/Sio.hpp>
#include <chip/rp_common/WaitBounds.hpp>   // Register::CpuHzCeiling<Tag::User>: the loss policy's CPU ceiling
#include <uc_log/ComBackend.hpp>
#include <uc_log/RttLog.hpp>

namespace uc_log {
template<>
struct ComBackend<Tag::User>
  : public RttLog<AlwaysAttached,
                  RingLayout<TwoCores<Kvasir::Sio::CpuId>,
                             LevelSplitRouter<LogLevel::warn, LogLevel::error, LogLevel::crit>>,
                  Rings<16384, 4096>,
                  IsrPolicy::MaskedRecord,
                  LossPolicy::Counted<Kvasir::Register::CpuHzCeiling<Kvasir::Tag::User>::value>> {};
}   // namespace uc_log
