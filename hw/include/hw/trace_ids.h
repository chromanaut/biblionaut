#pragma once

#include "core/trace.h"

// The trace IDs of the hardware layer, each as X(index, constant, name,
// argument):
//
//   index     the ID's number within this part. It is part of the trace
//             format: add new IDs at the end, and never renumber or reuse one.
//   constant  the name that code passes to the trace macros.
//   name      the name that bn-trace shows.
//   argument  the meaning of the record's number, or "" if it has none.
//
// Only the trace tool contains the names. docs/diagnostics.md explains the
// trace.
#define BN_HW_TRACE_IDS(X)                                                    \
  /* Setting the panel up, from its reset until both planes are white.     */ \
  X(0, kSpanPanelStart, "panel_start", "busy_cycles")                         \
  /* Sending rows of pixels to a plane.                                    */ \
  X(1, kSpanPanelWrite, "panel_write", "bytes")                               \
  /* The next spans run from a command until the panel reports that it has */ \
  /* finished. On a panel with a controller chip, the interrupt of its     */ \
  /* BUSY line records them, so they appear under "interrupts".            */ \
  X(2, kSpanPanelReset, "panel_reset", "")                                    \
  X(3, kSpanPanelClear, "panel_clear", "")                                    \
  X(4, kSpanRefreshFull, "refresh_full", "power_off_after")                   \
  X(5, kSpanRefreshHalf, "refresh_half", "power_off_after")                   \
  X(6, kSpanRefreshFast, "refresh_fast", "power_off_after")                   \
  X(7, kSpanPanelPowerOff, "panel_power_off", "")                             \
  /* Keeping the SD card off the wires that it shares with the panel. The  */ \
  /* argument is its reply (1: done; 255: no card answered).               */ \
  X(8, kInstantSdCardParked, "sd_card_parked", "reply")                       \
  /* A button going down or up. The span runs from the first reading that  */ \
  /* showed the change to the reading that confirmed it, and its argument  */ \
  /* is the button's number (core/input.h). Measure a device's response    */ \
  /* from the start of this span.                                          */ \
  X(9, kSpanButtonPress, "button_press", "button")                            \
  X(10, kSpanButtonRelease, "button_release", "button")                       \
  /* Reading rows of pixels from a plane.                                  */ \
  X(11, kSpanPanelRead, "panel_read", "bytes")                                \
  /* The panel controller's report about itself, at the first read: its    */ \
  /* status byte, and the twelve bytes of its display options. Each        */ \
  /* record of the options holds four bytes, with the first in the top     */ \
  /* byte.                                                                 */ \
  X(12, kInstantPanelStatus, "panel_status", "byte")                          \
  X(13, kInstantPanelOptions, "panel_options", "bytes")                       \
  /* Preparing storage: finding the SD card and its file system. The       */ \
  /* argument is a core::StorageStatus (0: ready; 1: no card; 8: a card    */ \
  /* without a usable file system).                                        */ \
  X(14, kSpanSdStart, "sd_start", "status")                                   \
  /* One read, write, or sync of the card.                                 */ \
  X(15, kSpanSdRead, "sd_read", "bytes")                                      \
  X(16, kSpanSdWrite, "sd_write", "bytes")                                    \
  X(17, kSpanSdSync, "sd_sync", "")                                           \
  /* The card that storage found: its size, and its kind of file system    */ \
  /* (1: FAT12; 2: FAT16; 3: FAT32).                                       */ \
  X(18, kInstantSdCard, "sd_card", "megabytes")                               \
  X(19, kInstantSdFileSystem, "sd_file_system", "kind")                       \
  /* Why storage could not be prepared: the card driver's                  */ \
  /* error (an esp_err_t; 263: no answer), or the file                     */ \
  /* system's (a FatFS FRESULT; 13: no file system that it                 */ \
  /* knows).                                                               */ \
  X(20, kInstantSdCardError, "sd_card_error", "code")                         \
  X(21, kInstantSdMountError, "sd_mount_error", "code")                       \
  /* Sending a window of pixels, narrower than whole rows, to a            */ \
  /* plane.                                                                */ \
  X(22, kSpanPanelWindow, "panel_window", "bytes")                            \
  /* The gray pass, timed as the refreshes                                 */ \
  /* above.                                                                */ \
  X(23, kSpanRefreshGray, "refresh_gray", "power_off_after")                  \
  /* The panel's driver did not start, because this is not the board that  */ \
  /* it drives. The argument is the board that it found (0: an X4; 1: an   */ \
  /* X3). Boards whose processor drives the panel always record 0.         */ \
  X(24, kInstantWrongDevice, "wrong_device", "found")                         \
  /* Switching the panel's drive voltages on. On the X3 and the Eegoread   */ \
  /* A4, this is a separate command. On a panel without a controller chip, */ \
  /* it is a separate step of the refresh task, and the refresh's span     */ \
  /* includes this one. There, panel_power_off follows the refresh.        */ \
  X(25, kSpanPanelPowerOn, "panel_power_on", "")                              \
  /* The first part of a full refresh that takes two (the X3). It drives   */ \
  /* every pixel to the new image, without using the old one. refresh_full */ \
  /* is the second part.                                                   */ \
  X(26, kSpanRefreshFullFirst, "refresh_full_first", "")                      \
  /* A pass over a picture's strips (hw/plane_panel.h):                    */ \
  /* 0: for its refresh; 1: the marks of its grays; 2:                     */ \
  /* into the old-image plane again; 3: ahead of its                       */ \
  /* Show().                                                               */ \
  X(27, kSpanPicturePass, "picture_pass", "pass")                             \
  /* The plane check's result: 1: the plane held what it should; 0: it did */ \
  /* not; 2: PlanePanel did not know what it should hold.                  */ \
  X(28, kInstantNewPlaneHeld, "new_plane_held", "held")                       \
  X(29, kInstantOldPlaneHeld, "old_plane_held", "held")                       \
  /* The plane check cannot read the controller's planes.                  */ \
  X(30, kInstantPlanesUnreadable, "planes_unreadable", "")                    \
  /* The content that the plane check found after a result of 0            */ \
  /* or 2: 0: nothing known; 2: what the other plane should                */ \
  /* hold; 3: the picture last shown, in black and white; 4: the           */ \
  /* last gray pass's marks of the dark grays; 5: that pass's              */ \
  /* marks of every gray; 6: white; 7: the picture last written            */ \
  /* ahead.                                                                */ \
  X(31, kInstantNewPlaneFound, "new_plane_found", "found")                    \
  X(32, kInstantOldPlaneFound, "old_plane_found", "found")                    \
  /* The firmware restarted a card that did not answer. The                */ \
  /* argument is 1 if the card then answered, and 0 if it did              */ \
  /* not.                                                                  */ \
  X(33, kInstantSdCardRestarted, "sd_card_restarted", "answered")             \
  /* On a panel without a controller chip: how many rows of a refresh the  */ \
  /* processor drove for too long, because it had not finished the next    */ \
  /* rows in time.                                                         */ \
  X(34, kInstantPanelLateRows, "panel_late_rows", "rows")                     \
  /* Storage lost a card that was in use. The card did not answer when     */ \
  /* storage started again, or it rejected a write. The argument is the    */ \
  /* driver's error (259, ESP_ERR_INVALID_STATE, for a write). The         */ \
  /* firmware then looks for a card again.                                 */ \
  X(35, kInstantSdCardLost, "sd_card_lost", "code")                           \
  /* At level 3: creating a directory, and each write command, including   */ \
  /* those that FatFS sends outside a file write.                          */ \
  X(36, kSpanSdMakeDirectory, "sd_make_directory", "")                        \
  X(37, kSpanSdWriteBlocks, "sd_write_blocks", "sectors")                     \
  /* The firmware blocked the card: 1: a read failed although the card     */ \
  /* reported its status; 2: the data changed between two reads.           */ \
  X(38, kInstantSdBlocked, "sd_blocked", "reason")                            \
  /* At level 3: how late a refresh's rows were (hw/frame_clock.h).        */ \
  X(39, kInstantPanelLateUs, "panel_late_us", "us")                           \
  X(40, kInstantPanelMaxLateUs, "panel_max_late_us", "us")                    \
  X(41, kInstantPanelLateFrame, "panel_late_frame", "frame")                  \
  X(42, kInstantPanelLateRow, "panel_late_row", "row")                        \
  X(43, kInstantPanelLateAt, "panel_late_at", "offset_us")                    \
  X(44, kInstantPanelOver2Us, "panel_over_2us", "rows")                       \
  X(45, kInstantPanelOver10Us, "panel_over_10us", "rows")                     \
  /* On such a panel: how many rows of a refresh arrived late              */ \
  /* or were refused by the bus. Recorded only if there were               */ \
  /* any.                                                                  */ \
  X(46, kInstantPanelRowsLost, "panel_rows_lost", "rows")                     \
  /* The firmware could not switch the power of such a panel off, and it   */ \
  /* may still be on. The argument counts the failed tries in a row.       */ \
  X(47, kInstantPanelPowerStuck, "panel_power_stuck", "tries")                \
  /* A panel with two planes failed (hw/plane_panel.h), because            */ \
  /* its controller rejected a step or did not finish it. The              */ \
  /* step: 0: starting; 1: writing rows; 2: a refresh; 3: the              */ \
  /* gray pass; 4: switching the voltages off; 5: going to                 */ \
  /* sleep.                                                                */ \
  X(48, kInstantPanelFailed, "panel_failed", "step")                          \
  /* Nothing records this id. It stays in the list so that no other span   */ \
  /* reuses its number.                                                    */ \
  X(49, kInstantPanelFirstFrame, "panel_first_frame", "offset_us")            \
  X(50, kSpanJobQueue, "job_queue", "source")                                 \
  X(51, kSpanJobRun, "job_run", "steps")                                      \
  /* Level 3. Open mode is 0 for read, 1 for create, 2 for update. */         \
  X(52, kSpanSdOpen, "sd_open", "mode")                                       \
  X(53, kSpanSdClose, "sd_close", "")                                         \
  X(54, kSpanSdStat, "sd_stat", "")                                           \
  X(55, kSpanSdMap, "sd_map", "")

namespace bn::hw {

#define BN_HW_TRACE_ID_CONSTANT(index, constant, name, argument) \
  inline constexpr core::SpanId constant = core::MakeSpanId(core::TracePart::kHw, (index));
BN_HW_TRACE_IDS(BN_HW_TRACE_ID_CONSTANT)
#undef BN_HW_TRACE_ID_CONSTANT

}  // namespace bn::hw
