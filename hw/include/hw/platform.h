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

// The desktop port (hw/desktop) and the device hardware layer implement
// these functions, and hw/panel holds the panel code that both use. In the
// device layer, hw/esp32 holds the code that every supported device shares
// through ESP-IDF, and hw/parts the drivers of parts that more than one board
// has. hw/xteink holds the further code that the X4 and the X3 share, and
// hw/x4 and hw/x3 the code specific to each. hw/t5, hw/papers3 and
// hw/metalio4plus hold the code for LilyGo's T5 S3 Pro Lite, M5Stack's
// PaperS3 and Metalio's E-Ink 4 Plus, each of which is built as a separate
// firmware, and hw/s3panel the panel code that those three share.
// hw/eegoreada4 holds the code for Eegoread's A4 and A4 Lite, which share a
// firmware, and hw/metalio4 the code for Metalio's E-Ink 4. Only code under hw/ and app/firmware may include ESP-IDF or
// FreeRTOS headers. All other code reaches the hardware through interfaces
// that core declares and these functions return.

// The monotonic clock of this device.
core::Clock& SystemClock() noexcept;

// The shared executor, started on first use. Null when disabled or if the
// worker could not start. Only the application loop may submit work.
enum class JobUse : std::uint8_t { kPictures, kImports };
core::JobExecutor* SystemJobs(JobUse use = JobUse::kPictures) noexcept;

// Minimum stack bytes left on the device worker. Sample outside timed work
// and only after a successful SystemJobs call. Zero on the desktop.
unsigned JobStackFree() noexcept;

// The lock and task numbering the tracer uses on this device.
core::TraceSync& SystemTraceSync() noexcept;

// The diagnostic serial line: USB on a device. On the desktop it writes to
// the file named by the BN_SERIAL_OUT environment variable, and discards its
// output when that variable is not set.
core::ByteSink& SystemSerial() noexcept;

// How much heap and stack this device has left.
core::MemoryProbe& SystemMemoryProbe() noexcept;

// The report of the last crash, kept across restarts. On a device, calling
// this also arms the crash handler's use of the store, so call it early. The
// desktop has no crashes to report. It produces a fake report when the
// BN_FAKE_CRASH environment variable is set, so that the path a report takes
// can be exercised.
core::CrashStore& SystemCrashStore() noexcept;

// The e-ink panel, which shows pictures (core/display.h). It is a PlanePanel
// over the controller below (hw/plane_panel.h). On the T5, the PaperS3 and
// the Metalio E-Ink 4 Plus it is a LevelPanel over the board's controller of
// four levels (hw/level_panel.h). All drawing code uses this.
core::Display& SystemDisplay() noexcept;

// Makes the panel read its planes back and check them whenever it is idle
// after something has changed them (hw::PlanePanel::CheckPlanes()). Call
// this before anything starts the panel.
void CheckPanelPlanes() noexcept;

// The panel's controller, with its two planes. On a device, it is the
// controller of the device that the firmware is running on: the X4's, the
// X3's, the Eegoread A4's or the Metalio E-Ink 4's. The T5, the PaperS3 and
// the Metalio E-Ink 4 Plus have no such controller: there it is a stand-in
// that fails to start and accepts nothing
// (hw/s3panel/absent_panel.h). On the desktop it is a simulation
// that keeps the two planes in memory and computes what a real panel would
// show. When the BN_DISPLAY_OUT environment variable is set, the simulation
// saves that picture at every refresh as BN_DISPLAY_OUT-001.png, -002.png
// and so on, with the traces that earlier pictures leave if
// BN_DISPLAY_GHOSTS is set. It simulates the panel of the device that BN_DEVICE names, an
// X4 by default (hw/desktop/device_profile.h), and takes as long over a
// refresh as that device's panel does; BN_DISPLAY_SPEED=20 makes it twenty
// times faster. Only code that checks the controller itself drives it
// directly. No code may use both this and SystemDisplay().
hw::PlaneController& SystemPlaneController() noexcept;

// The buttons. The desktop has none, but the BN_INPUT environment variable
// can script presses there, each at a time in milliseconds after the start:
// "2000:down,2600:down,4000:confirm". A third field sets how long the button
// is held, also in milliseconds ("5000:power:1500"). The button names are
// back, confirm, left, right, up, down and power.
core::Input& SystemInput() noexcept;

// Where files are kept: the SD card on a device. On the desktop it is the
// folder named by the BN_STORAGE environment variable. When that variable is
// not set, there is no storage, as on a device with no card in it.
core::Storage& SystemStorage() noexcept;

// The bytes of the fonts image (draw/font.h). On a device they are the
// flash partition called `fonts`, and the firmware reads a range of it by
// mapping that range into the processor's address space. A device whose
// flash has no such partition has no bytes. On the desktop they are the file
// that the environment variable BN_CONTROLS names, or else BN_BOOK, or none
// if neither is set. The desktop can map as much of the file at once as the
// simulated device can (hw/desktop/device_profile.h).
core::ByteMap& SystemFonts() noexcept;

// Why this run began: what the hardware reports ended the previous run. On
// the desktop every run begins with power coming on.
core::StartCause WhyStarted() noexcept;

// What the hardware reports of the start beyond WhyStarted(), to help find
// out what ended the previous run. On a device it is the chip's own reason
// for its last reset, by its number and what that means, and whether the
// chip was in light sleep or awake when the reset came, where a mark kept
// through the reset records that (`chip reset 0x10: RTC watchdog, the core
// and the RTC; in light sleep`). It is empty on the desktop. Make the first
// call at start, from one task.
const char* StartDetail() noexcept;

// The battery, how the device spends idle time, and putting the device to
// sleep and switching it off (core/power.h).
//
// On a device it is the implementation for the device that the firmware is
// running on. What each device reads of its battery and its USB power, which
// devices can be put to sleep, and how each spends idle time are in
// docs/power.md. On the desktop, sleep is simulated: Sleep() records that
// the device is asleep, and the desktop application ends the run. When
// Power is held, the application begins a new run as if after a deep sleep
// (app/desktop/main.cpp).
//
// The desktop has no battery. There the BN_BATTERY_MV environment variable
// sets the voltage that the battery reads (4000 if not set), and
// BN_ON_BATTERY, if set, makes it report that no USB power is present.
// Switching the device off ends the program.
core::Power& SystemPower() noexcept;

// The front light (core/light.h); null on a device without one that the
// firmware drives. On a device, the T5's, of one color, and the Metalio
// E-Ink 4 Plus's, of two, are driven so far. On the desktop, a device that
// has a light (hw/desktop/device_profile.h) has one of one color that keeps
// the level it is set to and lights nothing.
core::Light* SystemLight() noexcept;

// The vibration motor (core/haptics.h); null on a device without one that the
// firmware drives. The two Metalio boards' are driven so far, and each
// board's input buzzes its motor as a finger lands on the page or on a drawn
// key (metalio4/input.cpp, metalio4plus/input.cpp). On the desktop, a device
// that has a motor (hw/desktop/device_profile.h) has one that keeps whether
// the buzz is on and buzzes nothing.
core::Haptics* SystemHaptics() noexcept;

// The clock that keeps the date and the time of day while the device is off
// (core/wall_clock.h); null on a device without one, as the X4 is, and on an
// X3 whose clock is a chip that the firmware does not know. On a device, call
// it only after BringUpBoard(), which starts the clock. On the desktop, a
// device that has a clock (hw/desktop/device_profile.h) has one that is not
// set, unless the BN_CLOCK environment variable gives the time that it starts
// at: "2026-12-24 13:45:10", or "now" for the computer's own time.
core::WallClock* SystemWallClock() noexcept;

// Whether Back, Confirm, Left and Right stand in a row below the page, in that
// order from the left, each under about a quarter of the page's width, as the
// X4's and the X3's do. A screen then says over each what it does there.
bool HasButtonRow() noexcept;

// Waits for the next turn of the application's loop, which runs in the task
// that calls this. The wait is short, or shorter if the port has work for
// the loop in the meantime, as when a button event is ready. `idle` means
// that the application has no work pending (reader::App::Idle()). A device
// that can sleep may then do so, and waits longer if that lets it sleep.
void WaitForTurn(bool idle) noexcept;

// Keeps every core of the processor busy from now on, or, with `busy` false,
// leaves them idle again, so that a device drains its battery faster. The
// power check uses it (checks/power_check.h). The application's loop goes on
// meanwhile, and may wait a tick longer for its turns. Returns false if the
// port cannot do it. Call it from one task. On the desktop, which has no
// battery to drain, it does nothing.
[[nodiscard]] bool KeepProcessorBusy(bool busy) noexcept;

// Short name for the boot banner and diagnostics. On hardware this probes
// the board on first use and reports a mismatch in the banner. Both A4
// variants report "eegoreada4". On the desktop it returns "desktop".
const char* PortName() noexcept;

// The maker and the model of the device, such as "Xteink X4", as the menu shows
// them. It is empty if the port did not recognize the board. On a device, call it
// only after BringUpBoard(). On the desktop it names the simulated device.
const char* DeviceName() noexcept;

// The nominal pixels per inch of the panel, including on the simulated device.
std::uint16_t PanelDensity() noexcept;

// The number that tells this device from others of its model: the MAC address
// that the chip's maker wrote into the chip, such as "00:00:5E:00:53:01". The
// chip's USB serial unit reports the same number. It is empty on the desktop, and
// on a device whose chip did not return it. Do not log it or send it in the
// diagnostic stream: it identifies one person's device, and people share
// captures. Make the first call at start, from one task.
const char* SerialNumber() noexcept;

// How much PSRAM the heap makes available to an ordinary request (`new`,
// `malloc`). On a device, this is the PSRAM that the chip found at start, or
// none where there is none or the build reserves it for requests that name
// it explicitly. On the desktop, it is the PSRAM of the simulated device.
// It determines how much memory an import receives (epub/memory_budget.h).
std::size_t HeapPsramBytes() noexcept;

// Does, at start and before the application runs, the work that bringing up
// a board needs. The T5, the PaperS3, the E-Ink 4 Plus, the Eegoread A4 and
// the E-Ink 4 log on the console which of their parts they found and what they read. A T5 firmware built
// for first light also runs the first-light procedure (docs/t5.md), and the
// E-Ink 4 Plus first starts its power port, which sets up its charger and
// connects its USB socket only while USB power is present
// (docs/metalio4plus.md). The X4, the Eegoread A4 and the E-Ink 4 begin to
// watch whether the reader holds Power long enough to start them
// (hw/power_on_hold.h), and settle that before their panel's first refresh.
// The X3 logs what its battery gauge and its clock report. Every board with a
// clock starts it here (SystemWallClock()).
void BringUpBoard() noexcept;

}  // namespace bn::hw
