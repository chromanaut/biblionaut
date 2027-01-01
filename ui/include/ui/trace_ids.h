#pragma once

#include "core/trace.h"

// The trace ids of ui, as a list of X(index, constant, name, argument).
// books/trace_ids.h explains the columns.
//
// The ids belong to core::TracePart::kReader, and use indexes that the list in
// books/trace_ids.h leaves out. An id's index is part of the trace format, so
// never renumber one.
#define BN_UI_TRACE_IDS(X)                                            \
  /* From a button press to the start of the refresh that shows */    \
  /* the effect of the press. The refresh itself has a span in */     \
  /* the hardware layer. */                                           \
  X(4, kSpanPressToRefresh, "press_to_refresh", "button")             \
  /* From a button press until the application sees that the */       \
  /* refresh is over, and the page is on the panel in black and */    \
  /* white. That is at most a turn of the loop after the panel's */   \
  /* BUSY line falls. */                                              \
  X(23, kSpanPressToShown, "press_to_shown", "button")                \
  /* The same two times from a request without a button, such as a */ \
  /* tour's page turn. */                                             \
  X(24, kSpanAskedToRefresh, "asked_to_refresh", "")                  \
  X(25, kSpanAskedToShown, "asked_to_shown", "")

namespace bn::ui {

#define BN_UI_TRACE_ID_CONSTANT(index, constant, name, argument) \
  inline constexpr core::SpanId constant = core::MakeSpanId(core::TracePart::kReader, (index));
BN_UI_TRACE_IDS(BN_UI_TRACE_ID_CONSTANT)
#undef BN_UI_TRACE_ID_CONSTANT

}  // namespace bn::ui
