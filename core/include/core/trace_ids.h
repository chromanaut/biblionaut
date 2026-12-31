#pragma once

#include "core/trace.h"

// The numbers are part of the trace format. Append new ids at the end.
#define BN_CORE_TRACE_IDS(X)                          \
  X(1, kSpanSliceStop, "slice_stop", "steps")         \
  X(2, kSpanSliceDeadline, "slice_deadline", "steps") \
  X(3, kSpanSliceLimit, "slice_limit", "steps")       \
  X(4, kSpanJobWait, "job_wait", "source")            \
  X(5, kSpanJobCancel, "job_cancel", "source")        \
  X(6, kSpanJobLocal, "job_local", "source")          \
  X(7, kSpanSliceInput, "slice_input", "steps")

namespace bn::core {

#define BN_CORE_TRACE_ID_CONSTANT(index, constant, name, argument) \
  inline constexpr SpanId constant = MakeSpanId(TracePart::kCore, (index));
BN_CORE_TRACE_IDS(BN_CORE_TRACE_ID_CONSTANT)
#undef BN_CORE_TRACE_ID_CONSTANT

}  // namespace bn::core
