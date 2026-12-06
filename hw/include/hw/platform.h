#pragma once

#include <cstddef>

#include "core/byte_map.h"
#include "core/byte_sink.h"
#include "core/clock.h"
#include "core/crash.h"
#include "core/display.h"
#include "core/input.h"
#include "core/memory_probe.h"
#include "core/power.h"
#include "core/start.h"
#include "core/storage.h"
#include "core/trace.h"
#include "hw/plane_controller.h"

namespace bn::hw {

// Implemented by the desktop port (hw/desktop) and by the device hardware
// layer: hw/esp32 for what every supported device shares through ESP-IDF,
// hw/xteink for what the X4 and the X3 share beyond it, hw/x4 and hw/x3 for
// what is specific to one of them, and hw/t5 for LilyGo's T5 S3 Pro Lite,
// built as a firmware of its own. Only code under hw/ may include
// ESP-IDF or FreeRTOS headers; everything else reaches the hardware through
// interfaces declared in core and handed out here.

// The monotonic clock of this device.
core::Clock& SystemClock() noexcept;

// The lock and task numbering the tracer uses on this device.
core::TraceSync& SystemTraceSync() noexcept;

// The diagnostic serial line: USB on a device. On the desktop it is the file
// named by the BN_SERIAL_OUT environment variable, and is discarded when
// that is not set.
core::ByteSink& SystemSerial() noexcept;

// How much heap and stack this device has left.
core::MemoryProbe& SystemMemoryProbe() noexcept;

// The report of the last crash, kept across restarts. On a device, calling
// this also arms the crash handler's use of the store, so call it early. The
// desktop has no crashes to report; it makes one up when the BN_FAKE_CRASH
// environment variable is set, so the path a report takes can be exercised.
core::CrashStore& SystemCrashStore() noexcept;

// The e-ink panel, shown pictures (core/display.h): the panel over the
// controller below (hw/plane_panel.h), or on the T5 over its own
// controller of four levels (hw/level_panel.h). Whatever draws uses this.
core::Display& SystemDisplay() noexcept;

// Has the panel read its planes back whenever it comes to rest, and check
// them (hw::PlanePanel::CheckPlanes()). Call before anything starts it.
void CheckPanelPlanes() noexcept;

// The panel's controller, with its two planes: on a device, the controller
// of the device the firmware finds itself in, the X4's or the X3's. On the
// desktop it is a simulation that keeps the two planes in memory and works
// out what a real panel would show; when the BN_DISPLAY_OUT environment
// variable is set, it saves that picture at every refresh as
// BN_DISPLAY_OUT-001.png, -002.png and so on. It is the panel of the device
// BN_DEVICE names, an X4 by default (hw/desktop/device_profile.h), and takes
// as long over a refresh as that device's does; BN_DISPLAY_SPEED=20 makes it
// twenty times quicker. Only what checks the controller itself drives it
// directly; nothing is to use it and SystemDisplay() both.
hw::PlaneController& SystemPlaneController() noexcept;

// The buttons. The desktop has none: there the BN_INPUT environment variable
// can script some, as presses at times in milliseconds after the start,
// "2000:down,2600:down,4000:confirm"; a third field gives how long a button
// is held, also in milliseconds ("5000:power:1500"). The names are back,
// confirm, left, right, up, down and power.
core::Input& SystemInput() noexcept;

// Where files are kept: the SD card on a device. On the desktop it is the
// folder named by the BN_STORAGE environment variable, and when that is not
// set there is none, as on a device with no card in it.
core::Storage& SystemStorage() noexcept;

// The bytes of the fonts image (draw/font.h). On a device they are the
// flash partition called `fonts`, a stretch of which is read by being
// mapped into the processor's address space; a device whose flash has no
// such partition has no bytes. On the desktop they are the file the BN_TEXT
// environment variable names, none if it names none, with room to map as
// much of it at once as the device simulated has (hw/desktop/device_profile.h).
core::ByteMap& SystemFonts() noexcept;

// Why this run began: what the hardware says ended the one before. On the
// desktop every run begins with power coming on.
core::StartCause WhyStarted() noexcept;

// The battery, how the device spends idle time, putting it to sleep and
// switching it off (core/power.h).
//
// On a device it is the device found's: the X4 reads its battery and USB
// power, and the X3 nothing yet. No device can be put to sleep yet, and
// only the X4 spends idle time other than awake. On the desktop
// sleep is simulated: Sleep() notes that the device is asleep, and the
// desktop application ends the run and, when Power is pressed, begins a new
// one as after a deep sleep (app/desktop/main.cpp).
//
// The desktop has no battery: there the BN_BATTERY_MV environment variable
// gives the voltage it reads as (4000 if not set), and BN_ON_BATTERY, if
// set, has it say that no USB power is there. Switching it off ends the
// program.
core::Power& SystemPower() noexcept;

// Waits for the next turn of the application's loop, which is the task
// that calls this: a short while, or less if the port has made work for
// it in the meantime, as when a button event is ready. `idle` says the
// application has nothing in hand (reader::App::Idle()): a device that
// can sleep may then do so, and waits longer if that is what lets it.
void WaitForTurn(bool idle) noexcept;

// Short name of the port, for the boot banner and diagnostics: on a device,
// the device found ("x4", "x3" or "t5").
const char* PortName() noexcept;

// The device this is running in, as found when first asked: "x4", "x3" or
// "t5" on a device; on the desktop, the device it simulates (BN_DEVICE).
const char* DeviceFound() noexcept;

// How much PSRAM the heap gives an ordinary request (`new`, `malloc`): on a
// device, what the chip found at start, and none where there is none or
// the build keeps it for requests that ask for it by name; on the desktop,
// the PSRAM of the device it simulates. It says how much memory an import
// is given (epub/memory_budget.h).
std::size_t HeapPsramBytes() noexcept;

// At start, before the application, what bringing a board up asks: the
// T5 says on the console what of its parts it found and what they read,
// and a T5 firmware built for first light runs it (docs/t5.md); nothing on
// the others.
void BringUpBoard() noexcept;

}  // namespace bn::hw
