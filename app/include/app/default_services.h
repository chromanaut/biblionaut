#pragma once

#include "hw/platform.h"
#include "reader/app.h"

namespace bn::app {

// The services of the hardware layer that this build links (hw/platform.h),
// in the form that the application takes them (reader::Services).
//
// The entry points call this, because they are the code that links both the
// reader and a hardware layer: the firmware's app_main() and the desktop's
// main(). The reader links no hardware layer, so its code reaches the
// hardware only through the interfaces that an entry point or a test passes
// it.
inline reader::Services DefaultServices() noexcept {
  return reader::Services{.clock = hw::SystemClock(),
                          .traceSync = hw::SystemTraceSync(),
                          .serial = hw::SystemSerial(),
                          .memory = hw::SystemMemoryProbe(),
                          .crash = hw::SystemCrashStore(),
                          .display = hw::SystemDisplay(),
                          .input = hw::SystemInput(),
                          .storage = hw::SystemStorage(),
                          .fonts = hw::SystemFonts(),
                          .power = hw::SystemPower(),
                          .light = hw::SystemLight(),
                          .startCause = hw::WhyStarted(),
                          .startDetail = hw::StartDetail(),
                          .heapPsramBytes = hw::HeapPsramBytes()};
}

}  // namespace bn::app
