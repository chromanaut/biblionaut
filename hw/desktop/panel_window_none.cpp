// Replaces the window in a build without one (BN_DESKTOP_WINDOW off).
#include <cstdio>

#include "hw/desktop.h"

namespace bn::hw {

const char* PanelWindow::KeysHelp() noexcept { return ""; }

std::unique_ptr<PanelWindow> PanelWindow::Open() {
  std::fprintf(stderr, "this build has no window: configure it with -DBN_DESKTOP_WINDOW=ON (cmake --preset window)\n");
  return nullptr;
}

}  // namespace bn::hw
