#pragma once

#include "core/trace.h"

// Trace ids of the hardware layer, listed once as X(index, constant, name,
// argument), in the same form as every other part's list:
//
//   index     the id's number within this part. It is part of the trace
//             format: add new ids at the end, and never reuse or renumber one.
//   constant  what code passes to the trace macros.
//   name      what tools show for it.
//   argument  what the record's number means, or "" if it carries none.
//
// The names are only compiled into the trace tool, never into the firmware.
#define BN_HW_TRACE_IDS(X)                                                    \
  /* Setting the panel up, from reset to both planes cleared. */              \
  X(0, kSpanPanelStart, "panel_start", "busy_cycles")                         \
  /* Sending rows of pixels to one of the panel's planes. */                  \
  X(1, kSpanPanelWrite, "panel_write", "bytes")                               \
  /* The spans below run from the moment a command is sent to the moment   */ \
  /* the panel reports that it has finished. On a device, the interrupt on */ \
  /* the panel's BUSY line records them, so they show under "interrupts".  */ \
  X(2, kSpanPanelReset, "panel_reset", "")                                    \
  X(3, kSpanPanelClear, "panel_clear", "")                                    \
  X(4, kSpanRefreshFull, "refresh_full", "power_off_after")                   \
  X(5, kSpanRefreshHalf, "refresh_half", "power_off_after")                   \
  X(6, kSpanRefreshFast, "refresh_fast", "power_off_after")                   \
  X(7, kSpanPanelPowerOff, "panel_power_off", "")                             \
  /* Telling the SD card, which shares the panel's wires, to keep off      */ \
  /* them. The argument is its reply (1: done; 255: no card answered).     */ \
  X(8, kInstantSdCardParked, "sd_card_parked", "reply")                       \
  /* A button going down or coming up, from the reading that first showed  */ \
  /* the change to the reading that settled it. The argument is the        */ \
  /* button's number (core/input.h). The start of the span is the moment   */ \
  /* from which to measure the device's response.                          */ \
  X(9, kSpanButtonPress, "button_press", "button")                            \
  X(10, kSpanButtonRelease, "button_release", "button")                       \
  /* Reading rows of pixels back out of one of the panel's planes. */         \
  X(11, kSpanPanelRead, "panel_read", "bytes")                                \
  /* What the panel's controller reports about itself the first time the   */ \
  /* firmware reads from it: its status byte, and then the twelve bytes of */ \
  /* its display options, four to a record, with the first of each four in */ \
  /* the top byte.                                                         */ \
  X(12, kInstantPanelStatus, "panel_status", "byte")                          \
  X(13, kInstantPanelOptions, "panel_options", "bytes")                       \
  /* Preparing storage: on a device, finding the SD card and the file      */ \
  /* system on it. The argument is the outcome, a core::StorageStatus (0:  */ \
  /* ready; 1: no card; 8: a card, but no file system that can be used).   */ \
  X(14, kSpanSdStart, "sd_start", "status")                                   \
  /* One read, write or sync of the card. */                                  \
  X(15, kSpanSdRead, "sd_read", "bytes")                                      \
  X(16, kSpanSdWrite, "sd_write", "bytes")                                    \
  X(17, kSpanSdSync, "sd_sync", "")                                           \
  /* The card that was found: its size, and which kind of file system it  */  \
  /* holds (1: FAT12, 2: FAT16, 3: FAT32).                                 */ \
  X(18, kInstantSdCard, "sd_card", "megabytes")                               \
  X(19, kInstantSdFileSystem, "sd_file_system", "kind")                       \
  /* Why storage could not be prepared: the error that the card driver     */ \
  /* returned (an esp_err_t; 263 is "no answer"), or the error that the    */ \
  /* file system returned (a FatFS FRESULT; 13 is "no file system it       */ \
  /* knows").                                                              */ \
  X(20, kInstantSdCardError, "sd_card_error", "code")                         \
  X(21, kInstantSdMountError, "sd_mount_error", "code")                       \
  /* Sending a window of pixels, narrower than whole rows, to one of the   */ \
  /* panel's planes.                                                       */ \
  X(22, kSpanPanelWindow, "panel_window", "bytes")                            \
  /* The gray pass, from its command until the panel reports that it has   */ \
  /* finished, like the refreshes above.                                   */ \
  X(23, kSpanRefreshGray, "refresh_gray", "power_off_after")                  \
  /* The panel was not started, because the panel driver is for a          */ \
  /* different device from the one it is running on. The argument is the   */ \
  /* device it is running on (0 for an X4, 1 for an X3).                   */ \
  X(24, kInstantWrongDevice, "wrong_device", "found")                         \
  /* Switching the panel's drive voltages on, where that is a separate     */ \
  /* command (the X3), like the refreshes above, or a step of its own on   */ \
  /* the refresh task (a panel with no controller, where a refresh's span  */ \
  /* covers it, and kSpanPanelPowerOff follows the refresh).               */ \
  X(25, kSpanPanelPowerOn, "panel_power_on", "")                              \
  /* The first part of a full refresh, where the refresh is made in two    */ \
  /* parts (the X3): it drives every pixel to the new image regardless of  */ \
  /* what the old-image plane holds. refresh_full is then the second part. */ \
  X(26, kSpanRefreshFullFirst, "refresh_full_first", "")                      \
  /* One pass of a picture's strips, which a panel with two planes writes  */ \
  /* into the planes (hw/plane_panel.h). The argument is the pass: 0 for   */ \
  /* the picture's refresh, 1 for its grays, 2 for writing it again after  */ \
  /* the refresh, 3 for writing it ahead.                                  */ \
  X(27, kSpanPicturePass, "picture_pass", "pass")                             \
  /* A plane that the plane check read back (hw/plane_panel.h), and        */ \
  /* whether it held what it should: 1 it did, 0 it did not, 2 not known.  */ \
  X(28, kInstantNewPlaneHeld, "new_plane_held", "held")                       \
  X(29, kInstantOldPlaneHeld, "old_plane_held", "held")                       \
  /* The plane check found the controller's planes cannot be read back.   */  \
  X(30, kInstantPlanesUnreadable, "planes_unreadable", "")                    \
  /* For a plane that the plane check found not to hold what it should, or */ \
  /* whose expected contents were not known: which of these it held. 0     */ \
  /* none of them; 2 what the other plane should hold; 3 the picture last  */ \
  /* shown, in black and white; 4 the last gray pass's marks of the dark   */ \
  /* grays; 5 its marks of every gray; 6 white; 7 the picture last written */ \
  /* ahead.                                                                */ \
  X(31, kInstantNewPlaneFound, "new_plane_found", "found")                    \
  X(32, kInstantOldPlaneFound, "old_plane_found", "found")                    \
  /* A card that did not answer, which the firmware told to stop any       */ \
  /* transfer in progress and then restarted: 1 if it then answered, 0 if  */ \
  /* not.                                                                  */ \
  X(33, kInstantSdCardRestarted, "sd_card_restarted", "answered")             \
  /* A refresh of a panel driven frame by frame: how many of its rows were */ \
  /* driven longer than their time because their next row was not yet      */ \
  /* made.                                                                 */ \
  X(34, kInstantPanelLateRows, "panel_late_rows", "rows")                     \
  /* A card that was in use no longer answered when storage was started    */ \
  /* again, with the driver's error code, or it rejected a write, with     */ \
  /* ESP_ERR_INVALID_STATE (259). The firmware then looks for a card       */ \
  /* afresh.                                                               */ \
  X(35, kInstantSdCardLost, "sd_card_lost", "code")                           \
  /* At level 3, creating a directory and each SD write command, even     */  \
  /* when FatFS issues it outside a file write.                            */ \
  X(36, kSpanSdMakeDirectory, "sd_make_directory", "")                        \
  X(37, kSpanSdWriteBlocks, "sd_write_blocks", "sectors")                     \
  /* Shared bus cutoff. 1 = read failed but status answered, 2 = data    */   \
  /* changed between reads.                                               */  \
  X(38, kInstantSdBlocked, "sd_blocked", "reason")                            \
  /* At level 3, row preparation deadline misses for one refresh. */          \
  X(39, kInstantPanelLateUs, "panel_late_us", "us")                           \
  X(40, kInstantPanelMaxLateUs, "panel_max_late_us", "us")                    \
  X(41, kInstantPanelLateFrame, "panel_late_frame", "frame")                  \
  X(42, kInstantPanelLateRow, "panel_late_row", "row")                        \
  X(43, kInstantPanelLateAt, "panel_late_at", "offset_us")                    \
  X(44, kInstantPanelOver2Us, "panel_over_2us", "rows")                       \
  X(45, kInstantPanelOver10Us, "panel_over_10us", "rows")                     \
  /* A refresh of a panel driven frame by frame: how many of its rows were */ \
  /* late to reach the panel, or were not accepted by its bus. A refresh   */ \
  /* in which every row arrived in time records nothing.                   */ \
  X(46, kInstantPanelRowsLost, "panel_rows_lost", "rows")                     \
  /* The drive voltages of such a panel could not be switched off, and may */ \
  /* still be up: how many times in a row that has failed.                 */ \
  X(47, kInstantPanelPowerStuck, "panel_power_stuck", "tries")                \
  /* A panel whose controller holds two planes failed (hw/plane_panel.h):  */ \
  /* the controller rejected what it was to do, or did not finish it. The  */ \
  /* argument is what that was: 0 start, 1 accept rows into a plane, 2 the */ \
  /* refresh of a picture, 3 the gray pass, 4 switch the drive voltages    */ \
  /* off, 5 enter its lowest-power state.                                  */ \
  X(48, kInstantPanelFailed, "panel_failed", "step")                          \
  /* Nothing records this. Kept so that no id is reused for something      */ \
  /* else.                                                                 */ \
  X(49, kInstantPanelFirstFrame, "panel_first_frame", "offset_us")            \
  X(50, kSpanJobQueue, "job_queue", "")                                       \
  X(51, kSpanJobRun, "job_run", "steps")

namespace bn::hw {

#define BN_HW_TRACE_ID_CONSTANT(index, constant, name, argument) \
  inline constexpr core::SpanId constant = core::MakeSpanId(core::TracePart::kHw, (index));
BN_HW_TRACE_IDS(BN_HW_TRACE_ID_CONSTANT)
#undef BN_HW_TRACE_ID_CONSTANT

}  // namespace bn::hw
