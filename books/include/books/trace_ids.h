#pragma once

#include "core/trace.h"

// Trace ids of the reader application, listed once as X(index, constant,
// name, argument):
//
//   index     the id's number within this part. It is part of the trace
//             format: add new ids at the end, and never reuse or renumber one.
//   constant  what code passes to the trace macros.
//   name      what tools show for it.
//   argument  what the record's number means, or "" if it carries none.
//
// The constants below are generated from this list, and so is the table the
// trace tool uses to turn ids back into names, so the two cannot disagree.
// The names are only compiled into the tool, never into the firmware.
//
// The device checks (checks/) record with ids of this list, although they
// are a part of their own: their ids were given here, and an id keeps its
// number.
// The interface (ui/) records with four of the reader's ids too. The reader
// uses that part, and not the other way round, so ui/trace_ids.h lists them,
// and no other id may have their indexes.
#define BN_READER_TRACE_IDS(X)                                                 \
  /* Start-up: from installing the tracer to sending the hello. */             \
  X(0, kSpanAppStart, "app_start", "")                                         \
  /* Once a second while the application runs. */                              \
  X(1, kInstantHeartbeat, "heartbeat", "uptime_s")                             \
  /* Reading heap and stack levels for the metrics line. */                    \
  X(2, kSpanSampleMemory, "sample_memory", "")                                 \
  /* Nothing records this: the hardware layer records a picture */             \
  /* written to the panel as picture_pass. Kept so that no id is */            \
  /* reused for something else. */                                             \
  X(3, kSpanPanelSweep, "panel_sweep", "picture")                              \
  /* 4 is in ui/trace_ids.h. */                                                \
  /* Nothing records these: the hardware layer does the plane */               \
  /* check (new_plane_held, old_plane_held, planes_unreadable). */             \
  /* Kept so that no id is reused for something else. */                       \
  X(5, kInstantNewPlaneHolds, "new_plane_holds", "picture")                    \
  X(6, kInstantOldPlaneHolds, "old_plane_holds", "picture")                    \
  X(7, kInstantNewPlaneBands, "new_plane_bands", "bands")                      \
  X(8, kInstantOldPlaneBands, "old_plane_bands", "bands")                      \
  X(9, kInstantPlaneUnreadable, "plane_unreadable", "plane")                   \
  /* Starting storage at start-up. The argument is the result, a */            \
  /* core::StorageStatus: 0 is ready, 1 no card. */                            \
  X(10, kSpanStorageStart, "storage_start", "status")                          \
  /* A whole run of the storage check (checks/storage_check.h), */             \
  /* and whether it passed (1) or failed (0). */                               \
  X(11, kSpanStorageCheck, "storage_check", "passed")                          \
  /* Where a storage check failed: the step's number times 100, */             \
  /* plus the status storage returned (a core::StorageStatus; 0 */             \
  /* if storage succeeded but the bytes were wrong). */                        \
  X(12, kInstantStorageCheckFailed, "storage_check_failed", "step_and_status") \
  /* A whole run of the book check (checks/book_check.h), and the */           \
  /* reading of one book within it, each with whether it passed */             \
  /* (1) or failed (0). What was found is in the log text. */                  \
  X(13, kSpanBookCheck, "book_check", "passed")                                \
  X(14, kSpanBookCheckBook, "book_check_book", "passed")                       \
  /* A whole run of the layout check (checks/layout_check.h), and */           \
  /* each pass that lays out the text on the card within it: its */            \
  /* number, from 1. What was found is in the log text. */                     \
  X(15, kSpanLayoutCheck, "layout_check", "passed")                            \
  X(16, kSpanLayoutCheckPass, "layout_check_pass", "pass")                     \
  /* From a press of the Power button until the device goes to */              \
  /* sleep: the panel coming to rest, its voltages turning off, */             \
  /* its controller going to sleep, and sending the trace before */            \
  /* this record. */                                                           \
  X(17, kSpanPressToSleep, "press_to_sleep", "")                               \
  /* A drawing shown by the drawing viewer (trials/drawing_viewer.h), */       \
  /* from the press that requested it, or the start, to the start */           \
  /* of its refresh: its number, from 1. */                                    \
  X(18, kSpanDrawing, "drawing", "number")                                     \
  /* A whole run of the pages check (checks/pages_check.h), and */             \
  /* the pass through one bundle within it, each with whether it */            \
  /* passed (1) or failed (0). What was found is in the log text. */           \
  X(19, kSpanPagesCheck, "pages_check", "passed")                              \
  X(20, kSpanPagesCheckBundle, "pages_check_bundle", "passed")                 \
  /* A whole run of the import check (checks/import_check.h), and */           \
  /* the importing of one book within it, each with whether it */              \
  /* passed (1) or failed (0). What was found is in the log text. */           \
  X(21, kSpanImportCheck, "import_check", "passed")                            \
  X(22, kSpanImportCheckBook, "import_check_book", "passed")                   \
  /* 23, 24 and 25 are in ui/trace_ids.h. */                                   \
  X(26, kSpanAppTurn, "app_turn", "screen_us")                                 \
  X(27, kSpanViewerOpen, "viewer_open", "")                                    \
  X(28, kSpanViewerSeek, "viewer_seek", "")                                    \
  X(29, kSpanViewerPage, "viewer_page", "")                                    \
  X(30, kSpanViewerDraw, "viewer_draw", "")                                    \
  X(31, kSpanViewerPictures, "viewer_pictures", "")                            \
  X(32, kSpanViewerPanel, "viewer_panel", "")                                  \
  X(33, kSpanViewerLayoutAhead, "viewer_layout_ahead", "")                     \
  X(34, kSpanViewerDrawAhead, "viewer_draw_ahead", "")                         \
  X(35, kSpanViewerCount, "viewer_count", "")                                  \
  X(36, kSpanViewerLayoutBefore, "viewer_layout_before", "")                   \
  X(37, kSpanViewerImportAhead, "viewer_import_ahead", "")                     \
  X(38, kSpanViewerImport, "viewer_import", "")                                \
  X(39, kSpanViewerSave, "viewer_save", "")                                    \
  X(40, kSpanViewerSleep, "viewer_sleep", "")                                  \
  X(41, kSpanViewerContents, "viewer_contents", "")                            \
  X(42, kSpanViewerMemory, "viewer_memory", "")                                \
  X(43, kSpanViewerLoadCount, "viewer_load_count", "")                         \
  X(44, kSpanViewerSaveCount, "viewer_save_count", "")                         \
  X(45, kSpanPageIndexValidate, "page_index_validate", "")                     \
  X(46, kSpanPageIndexOpenRead, "page_index_open_read", "")                    \
  X(47, kSpanPageIndexOpenUpdate, "page_index_open_update", "")                \
  X(48, kSpanPageIndexMakeDirectories, "page_index_make_directories", "")      \
  X(49, kSpanPageIndexCreate, "page_index_create", "")                         \
  X(50, kSpanPressToDispatch, "press_to_dispatch", "button")                   \
  X(51, kSpanHoldToDispatch, "hold_to_dispatch", "button")                     \
  X(52, kSpanFontMeasure, "font_measure", "opens")                             \
  X(53, kSpanFontLimit, "font_limit", "opens")                                 \
  X(54, kInstantFontFallback, "font_fallback", "reason")                       \
  X(55, kSpanShelfList, "shelf_list", "")                                      \
  X(56, kSpanLibraryIndex, "library_index", "")                                \
  X(57, kSpanLibrarySave, "library_save", "")                                  \
  X(58, kSpanLibraryTitles, "library_titles", "")                              \
  X(59, kSpanLibraryCovers, "library_covers", "")                              \
  X(60, kSpanLibraryTitleSave, "library_title_save", "")

namespace bn::reader {

#define BN_READER_TRACE_ID_CONSTANT(index, constant, name, argument) \
  inline constexpr core::SpanId constant = core::MakeSpanId(core::TracePart::kReader, (index));
BN_READER_TRACE_IDS(BN_READER_TRACE_ID_CONSTANT)
#undef BN_READER_TRACE_ID_CONSTANT

}  // namespace bn::reader
