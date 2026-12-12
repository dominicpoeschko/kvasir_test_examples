#pragma once
// HW::Every is Kvasir::Every (kvasir/Util/Periodic.hpp): the "do this every N ms" every
// example's main loop is built on. That header explains catch-up (`due()`), skip-and-count
// (`dueCount()`) and rebase (`skipTo()`), and has the one-shot `Kvasir::Deadline`.
#include <kvasir/Util/Periodic.hpp>

namespace HW { using Kvasir::Every; }   // namespace HW
