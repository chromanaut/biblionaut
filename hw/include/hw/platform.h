#pragma once

#include <cstddef>
#include <cstdint>

#include "core/byte_map.h"
#include "core/byte_sink.h"
#include "core/clock.h"
#include "core/crash.h"
#include "core/display.h"
#include "core/haptics.h"
#include "core/input.h"
#include "core/job.h"
#include "core/light.h"
#include "core/memory_probe.h"
#include "core/power.h"
#include "core/start.h"
#include "core/storage.h"
#include "core/trace.h"
#include "core/wall_clock.h"
#include "hw/plane_controller.h"

namespace bn::hw {

// These functions give the rest of the firmware access to the hardware. Every
// port implements them: hw/desktop, and the code of each board. Only hw/ and
// app/firmware may include ESP-IDF or FreeRTOS headers (docs/architecture.md).
// All other code uses the interfaces that core declares and these functions
// return.
//
// docs/panel-and-buttons.md (Desktop simulation) describes the environment
// variables that control the desktop's panel and input.

// Returns the monotonic clock.
core::Clock& SystemClock() noexcept;

// The uses of the job worker. A firmware build enables each one separately
// (BN_PICTURE_JOBS, BN_IMPORT_JOBS). On the desktop, the environment variables
// of the same names do.
enum class JobUse : std::uint8_t { kPictures, kImports };
// Returns the worker for jobs, which the first call starts. Returns null if
// `use` is off or the worker could not start. Only the application's loop may
// submit jobs.
core::JobExecutor* SystemJobs(JobUse use = JobUse::kPictures) noexcept;

// Returns the least stack that the worker has had left, in bytes. Call it only
// after SystemJobs() has returned a worker, and outside timed work. Returns 0
// on the desktop.
unsigned JobStackFree() noexcept;

// Returns the tracer's lock and task numbering.
core::TraceSync& SystemTraceSync() noexcept;

// Returns the serial line for diagnostics, which is USB on a device. On the
// desktop, it is the file that the environment variable BN_SERIAL_OUT names. If
// that is not set, the desktop discards the output.
core::ByteSink& SystemSerial() noexcept;

// Returns the probe for the free heap and stack.
core::MemoryProbe& SystemMemoryProbe() noexcept;

// Returns the store of the last crash's report, which survives a restart. On a
// device, the first call also lets the crash handler use the store, so call it
// early. The desktop saves no crashes. If the environment variable
// BN_FAKE_CRASH is set, its store returns an invented report.
core::CrashStore& SystemCrashStore() noexcept;

// Returns the panel that all drawing code uses: a PlanePanel, or a LevelPanel
// on a board whose processor drives the panel.
core::Display& SystemDisplay() noexcept;

// Turns on the plane check (PlanePanel::CheckPlanes()). Call it before anything
// starts the panel.
void CheckPanelPlanes() noexcept;

// Returns the controller of a panel with two planes, for the checks that drive
// it directly. A program must not use both this and SystemDisplay(). On a board
// whose processor drives the panel, it is a stand-in that never starts
// (hw/s3panel/absent_panel.h). On the desktop, it is a simulation, which saves
// the panel's picture at each refresh if BN_DISPLAY_OUT is set.
hw::PlaneController& SystemPlaneController() noexcept;

// Returns the buttons and the touch panel. On the desktop, the events come from
// the script in BN_INPUT and from the window.
core::Input& SystemInput() noexcept;

// Returns the storage, which is the SD card on a device. On the desktop, it is
// the folder that the environment variable BN_STORAGE names. If that is not
// set, the desktop behaves like a device without a card.
core::Storage& SystemStorage() noexcept;

// Returns the fonts image (draw/font.h). On a device, it is the flash partition
// `fonts`, whose ranges the firmware maps into the processor's address space.
// It is empty if there is no such partition. On the desktop, it is the file
// that BN_CONTROLS names, or else BN_BOOK. The desktop can map only as much of
// it at a time as the simulated device can.
core::ByteMap& SystemFonts() noexcept;

// Returns the event that began this run. On the desktop, it is always
// StartCause::kPowerOn.
core::StartCause WhyStarted() noexcept;

// Returns more detail about the start than WhyStarted(), for the diagnostic
// stream (docs/diagnostics.md). On a device, this is the chip's own reset
// reason and, if known, whether the chip was in light sleep. It is empty on the
// desktop. Make the first call at the start, from one task.
const char* StartDetail() noexcept;

// Returns the interface to the battery, the idle modes, sleep, and switching
// off (core/power.h). docs/power.md describes these for each device.
//
// On the desktop, sleep ends the run, and the device's wake gesture on Power
// begins a new one (app/desktop/main.cpp). Switching off ends the program. The
// environment variable BN_BATTERY_MV sets the battery's voltage (4000 by
// default), and BN_ON_BATTERY removes the USB power.
core::Power& SystemPower() noexcept;

// Returns the front light (core/light.h), or null if the device has none. The
// desktop's light only keeps its level.
core::Light* SystemLight() noexcept;

// Returns the switch for the vibration motor (core/haptics.h), or null if the
// device has none. The input of each Metalio board runs the motor briefly when
// a finger lands. The desktop's switch only keeps its setting.
core::Haptics* SystemHaptics() noexcept;

// Returns the clock that keeps the date and the time while the device is off
// (core/wall_clock.h). Returns null if the device has no such clock, or if the
// firmware does not know the clock's chip. On a device, call it only after
// BringUpBoard(). On the desktop, the environment variable BN_CLOCK sets the
// clock (docs/wall-clock.md, On the desktop).
core::WallClock* SystemWallClock() noexcept;

// Returns whether Back, Confirm, Left, and Right are in a row below the page,
// as on the X4 and the X3. A screen then labels each, above the button
// (docs/menus.md).
bool HasButtonRow() noexcept;

// Waits for the next turn of the application's loop. Call it from the loop's
// task. The wait ends early if the port has work for the loop, such as a button
// event. `idle` is whether the application has no work (reader::App::Idle()).
// If it is true, the wait is longer, and the chip may sleep.
void WaitForTurn(bool idle) noexcept;

// Keeps every core of the processor busy until a call with `busy` false, so
// that the power check can drain the battery faster (checks/power_check.h). The
// loop continues, and may wait a tick longer. Returns false if the port cannot
// do this. Call it from one task. It does nothing on the desktop.
[[nodiscard]] bool KeepProcessorBusy(bool busy) noexcept;

// Returns the port's short name for diagnostics, such as "desktop". On a
// device, the first call detects the board. Both A4 models return "eegoreada4".
const char* PortName() noexcept;

// Returns the maker and the model for the menu, such as "Xteink X4". It is
// empty if the port did not recognize the board. On a device, call it only
// after BringUpBoard(). On the desktop, it names the simulated device.
const char* DeviceName() noexcept;

// Returns the panel's nominal pixels per inch.
std::uint16_t PanelDensity() noexcept;

// Returns the MAC address in the chip, which identifies one device, such as
// "00:00:5E:00:53:01". It is empty on the desktop, and if the chip did not
// return it. Do not log it or send it in the diagnostic stream: it identifies
// one person's device, and people share captures. Make the first call at the
// start, from one task.
const char* SerialNumber() noexcept;

// Returns how much PSRAM ordinary allocations can use, which determines how
// much memory an import receives (epub/memory_budget.h). Returns 0 if the chip
// has no PSRAM, or if the build reserves it for allocations that request PSRAM
// by name. On the desktop, returns the simulated device's value.
std::size_t HeapPsramBytes() noexcept;

// Sets the board up before the application runs: its power, its charger, its
// clock, and its front light. Most boards also log the parts that they found.
// On the X4, the Eegoread A4, and the Metalio E-Ink 4, this function also
// begins to check the press of Power that started the board
// (hw/power_on_hold.h). In a T5 firmware for first light, it runs that
// procedure too (docs/t5.md).
void BringUpBoard() noexcept;

}  // namespace bn::hw
