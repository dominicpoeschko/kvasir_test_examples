#pragma once

// 128_log_stress_perlevel: one core, IsrPolicy::PerLevel - each of the three alarm priorities (1, 2, 3) logs into an
// ISR ring of its own, no masking; SysTick's level 0 never logs. Rings: 0 thread, 1 level 1, 2 level 2, 3 level 3.
#include <chip/rp_common/WaitBounds.hpp>   // Register::CpuHzCeiling<Tag::User>: the loss policy's CPU ceiling
#include <core/SystemControl.hpp>
#include <uc_log/AlwaysAttached.hpp>
#include <uc_log/RttLog.hpp>

namespace uc_log {
using StressIsrRings
  = IsrPolicy::PerLevel<Kvasir::Nvic::ActiveIsrPriority, Levels<1, 2, 3>, SilentLevels<0>>;

template<>
struct ComBackend<Tag::User>
  : public RttLog<AlwaysAttached,
                  Rings<16384, 4096>,
                  StressIsrRings,
                  LossPolicy::Counted<Kvasir::Register::CpuHzCeiling<Kvasir::Tag::User>::value>> {};
}   // namespace uc_log
