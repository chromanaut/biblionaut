#pragma once

#include "core/byte_map.h"
#include "core/input.h"
#include "core/start.h"
#include "hw/platform.h"
#include "hw/refresh_policy.h"
#include "reader/app.h"

namespace bn::app {

// The services of the hardware layer that this build links (hw/platform.h),
// in the form that the application takes them (reader::Services), with
// `input` for the buttons and `startCause` for why the run began.
//
// The entry points call this, because they are the code that links both the
// reader and a hardware layer: the firmware's app_main() and the desktop's
// main(). The reader links no hardware layer, so its code reaches the
// hardware only through the interfaces that an entry point or a test passes
// it.
//
// The desktop passes its window's buttons, and begins each run after a
// sleep as a device's wake from deep sleep. It calls this for every run,
// rather than copying the first run's services field by field, so that this
// function is the only code that lists them and no run can be left without
// one.
inline reader::Services DefaultServices(core::Input& input, core::StartCause startCause,
                                        core::ByteMap& fonts = hw::SystemFonts()) noexcept {
  return reader::Services{.clock = hw::SystemClock(),
                          .traceSync = hw::SystemTraceSync(),
                          .serial = hw::SystemSerial(),
                          .memory = hw::SystemMemoryProbe(),
                          .crash = hw::SystemCrashStore(),
                          .display = hw::SystemDisplay(),
                          .input = input,
                          .storage = hw::SystemStorage(),
                          .fonts = fonts,
                          .power = hw::SystemPower(),
                          .light = hw::SystemLight(),
                          .haptics = hw::SystemHaptics(),
                          .wallClock = hw::SystemWallClock(),
                          .jobs = hw::SystemJobs(),
#ifdef BN_IMPORT_JOBS
                          .importJobs = hw::SystemJobs(hw::JobUse::kImports),
#endif
                          .buttonRow = hw::HasButtonRow(),
                          .deviceName = hw::DeviceName(),
                          .serialNumber = hw::SerialNumber(),
                          .startCause = startCause,
                          .startDetail = hw::StartDetail(),
                          .heapPsramBytes = hw::HeapPsramBytes(),
                          .fastBookSelection = hw::SystemRefreshPolicy().fastBookSelection,
                          .fastChapters = hw::SystemRefreshPolicy().fastChapters,
                          .halfAtStart = hw::SystemRefreshPolicy().halfAtStart && core::EndedInOrder(startCause),
                          .pixelsPerInch = hw::PanelDensity()};
}

// The services of the hardware layer, with its own buttons and the cause
// that it reports for the start.
inline reader::Services DefaultServices() noexcept { return DefaultServices(hw::SystemInput(), hw::WhyStarted()); }

}  // namespace bn::app
