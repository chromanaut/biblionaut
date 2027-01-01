#pragma once

#include "app/app.h"
#include "core/byte_map.h"
#include "core/input.h"
#include "core/start.h"
#include "hw/platform.h"
#include "hw/refresh_policy.h"

namespace bn::app {

// Returns the services of the hardware layer that this build links
// (hw/platform.h), for the application. Only an entry point may call this,
// because the application itself does not link a hardware layer.
//
// The desktop calls this for each run. Its `input` reads the window's buttons if
// there is a window. It passes StartCause::kDeepSleep for a run that follows a
// sleep.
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

// Returns the same with the hardware layer's own input and start cause.
inline reader::Services DefaultServices() noexcept { return DefaultServices(hw::SystemInput(), hw::WhyStarted()); }

}  // namespace bn::app
