#pragma once

#include "core/trace.h"

// Trace ids of the interface, listed once as X(index, constant, name,
// argument), as reader/trace_ids.h lists the reader's and explains.
//
// These ids are the reader's (core::TracePart::kReader), and their indexes are
// some of those that its list leaves out. They were given before the interface
// was a part of its own, and an id keeps its number.
#define BN_UI_TRACE_IDS(X)                                            \
  /* From a button press to the start of the refresh it led to. */    \
  /* The panel's own time follows, as one of the hardware layer's */  \
  /* refresh spans. */                                                \
  X(4, kSpanPressToRefresh, "press_to_refresh", "button")             \
  /* From a button press until the page it led to is on the panel */  \
  /* in black and white, when the application saw that the refresh */ \
  /* was over: at most a turn of the loop after the panel's BUSY */   \
  /* line fell. */                                                    \
  X(23, kSpanPressToShown, "press_to_shown", "button")                \
  /* As press_to_refresh and press_to_shown, for a page that no */    \
  /* button requested, from when it was requested: a tour's pages. */ \
  X(24, kSpanAskedToRefresh, "asked_to_refresh", "")                  \
  X(25, kSpanAskedToShown, "asked_to_shown", "")

namespace bn::ui {

#define BN_UI_TRACE_ID_CONSTANT(index, constant, name, argument) \
  inline constexpr core::SpanId constant = core::MakeSpanId(core::TracePart::kReader, (index));
BN_UI_TRACE_IDS(BN_UI_TRACE_ID_CONSTANT)
#undef BN_UI_TRACE_ID_CONSTANT

}  // namespace bn::ui
