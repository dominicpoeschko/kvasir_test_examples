#pragma once

// 128_log_stress_split: one core, RttLog with a LevelSplitRouter layout - warn and above on a logical
// channel of their own (the stress ISRs log at warn there, the thread at info), each with a thread ring and one
// masked ISR ring. Rings: 0 info thread, 1 info ISR, 2 warn thread, 3 warn ISR.
#include <chip/rp_common/WaitBounds.hpp>   // Register::CpuHzCeiling<Tag::User>: the loss policy's CPU ceiling
#include <uc_log/AlwaysAttached.hpp>
#include <uc_log/ChannelRouter.hpp>
#include <uc_log/RttLog.hpp>

namespace uc_log {
template<>
struct ComBackend<Tag::User>
  : public RttLog<
      AlwaysAttached,
      RingLayout<SingleCore, LevelSplitRouter<LogLevel::warn, LogLevel::error, LogLevel::crit>>,
      Rings<16384, 4096>,
      IsrPolicy::MaskedRecord,
      LossPolicy::Counted<Kvasir::Register::CpuHzCeiling<Kvasir::Tag::User>::value>> {};
}   // namespace uc_log
