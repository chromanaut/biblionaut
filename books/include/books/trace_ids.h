#pragma once

#include "core/trace.h"

// The trace IDs of the reader application, each as X(index, constant, name,
// argument):
//
//   index     the ID's number within this part. It is part of the trace
//             format: add new IDs at the end, and never renumber or reuse one.
//   constant  the name that code passes to the trace macros.
//   name      the name that bn-trace shows.
//   argument  the meaning of the record's number, or "" if it has none.
//
// The constants below and bn-trace's table of names come from this one list.
// The firmware does not contain the names.
//
// The device checks (checks/) also use IDs of this list, and the ui part uses
// four of its indexes. ui/trace_ids.h lists those four, because ui cannot
// include this header. Do not use their indexes here.
#define BN_READER_TRACE_IDS(X)                                                 \
  /* Startup, from installing the tracer to sending the hello message. */      \
  X(0, kSpanAppStart, "app_start", "")                                         \
  /* Once a second while the application runs. */                              \
  X(1, kInstantHeartbeat, "heartbeat", "uptime_s")                             \
  /* Reading heap and stack levels for the metrics line. */                    \
  X(2, kSpanSampleMemory, "sample_memory", "")                                 \
  /* Not in use. The hardware layer records picture_pass when it */            \
  /* writes a picture to the panel. This entry reserves the number, */         \
  /* so that no new ID gets it. */                                             \
  X(3, kSpanPanelSweep, "panel_sweep", "picture")                              \
  /* 4 is in ui/trace_ids.h. */                                                \
  /* Not in use. The hardware layer checks the planes, and records */          \
  /* new_plane_held, old_plane_held, and planes_unreadable. These */           \
  /* entries reserve the numbers. */                                           \
  X(5, kInstantNewPlaneHolds, "new_plane_holds", "picture")                    \
  X(6, kInstantOldPlaneHolds, "old_plane_holds", "picture")                    \
  X(7, kInstantNewPlaneBands, "new_plane_bands", "bands")                      \
  X(8, kInstantOldPlaneBands, "old_plane_bands", "bands")                      \
  X(9, kInstantPlaneUnreadable, "plane_unreadable", "plane")                   \
  /* Starting storage at startup. The argument is the result, a */             \
  /* core::StorageStatus: 0 if it is ready, or 1 if there is no card. */       \
  X(10, kSpanStorageStart, "storage_start", "status")                          \
  /* A run of the storage check (checks/storage_check.h), and */               \
  /* whether it passed (1) or failed (0). */                                   \
  X(11, kSpanStorageCheck, "storage_check", "passed")                          \
  /* The step at which a storage check failed: its number times 100, */        \
  /* plus the core::StorageStatus, which is 0 if the call succeeded */         \
  /* but the bytes were wrong. */                                              \
  X(12, kInstantStorageCheckFailed, "storage_check_failed", "step_and_status") \
  /* A run of the book check (checks/book_check.h), and its reading */         \
  /* of one book, each with whether it passed (1) or failed (0). */            \
  /* The log text has the results. */                                          \
  X(13, kSpanBookCheck, "book_check", "passed")                                \
  X(14, kSpanBookCheckBook, "book_check_book", "passed")                       \
  /* A run of the layout check (checks/layout_check.h), and each of */         \
  /* its passes over the text on the card, by number from 1. The log */        \
  /* text has the results. */                                                  \
  X(15, kSpanLayoutCheck, "layout_check", "passed")                            \
  X(16, kSpanLayoutCheckPass, "layout_check_pass", "pass")                     \
  /* From a press of the Power button until the device sleeps. This */         \
  /* includes the end of the panel's refresh, turning off its */               \
  /* voltages, putting its controller to sleep, and sending the */             \
  /* earlier trace records. */                                                 \
  X(17, kSpanPressToSleep, "press_to_sleep", "")                               \
  /* A drawing in the drawing viewer (trials/drawing_viewer.h), from */        \
  /* the press that requested it, or from startup, to the start of */          \
  /* its refresh. The argument is its number, from 1. */                       \
  X(18, kSpanDrawing, "drawing", "number")                                     \
  /* A run of the pages check (checks/pages_check.h), and its pass */          \
  /* through one bundle, each with whether it passed (1) or failed */          \
  /* (0). The log text has the results. */                                     \
  X(19, kSpanPagesCheck, "pages_check", "passed")                              \
  X(20, kSpanPagesCheckBundle, "pages_check_bundle", "passed")                 \
  /* A run of the import check (checks/import_check.h), and its */             \
  /* import of one book, each with whether it passed (1) or failed */          \
  /* (0). The log text has the results. */                                     \
  X(21, kSpanImportCheck, "import_check", "passed")                            \
  X(22, kSpanImportCheckBook, "import_check_book", "passed")                   \
  /* 23, 24, and 25 are in ui/trace_ids.h. */                                  \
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
