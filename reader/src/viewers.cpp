#include "reader/viewers.h"

#include <algorithm>
#include <cstdint>
#include <new>
#include <optional>
#include <string_view>

#include "epub/memory_budget.h"
#include "layout/reading_choices.h"
#include "reader/app.h"
#include "reader/book_viewer.h"
#include "reader/built_in_tables.h"
#include "reader/controls_viewer.h"
#include "reader/drawing_viewer.h"
#include "reader/shell.h"
#include "reader/text_viewer.h"

namespace bn::reader {

namespace {

// Gives the application a viewer to show, and returns the viewer if the
// application took it. The application destroys a viewer that it does not
// take.
template <typename Viewer>
Viewer* Shown(App& app, Viewer* viewer) noexcept {
  return app.Show(viewer) ? viewer : nullptr;
}

}  // namespace

const DrawingViewer* ViewDrawings(App& app, std::string_view folder, bool tour) noexcept {
  const Services& device = app.Device();
  DrawingViewer* viewer =
      Shown(app, new (std::nothrow) DrawingViewer(device.display, device.clock, device.storage, app.Stream(), folder));
  if (viewer != nullptr && tour) {
    viewer->Tour();
  }
  return viewer;
}

const TextViewer* ViewText(App& app, bool tour) noexcept {
  const Services& device = app.Device();
  TextViewer* viewer = Shown(app, new (std::nothrow) TextViewer(device.display, device.clock, device.storage,
                                                                app.Stream(), device.fonts, kDefaultLanguage));
  if (viewer != nullptr && tour) {
    viewer->Tour();
  }
  return viewer;
}

const ControlsViewer* ViewControls(App& app) noexcept {
  const Services& device = app.Device();
  ControlsViewer* viewer =
      Shown(app, new (std::nothrow) ControlsViewer(device.display, device.clock, app.Stream(), device.fonts));
  if (viewer != nullptr) {
    viewer->UseButtonRow(device.buttonRow);
  }
  return viewer;
}

const BookViewer* ViewBook(App& app, bool tour, std::string_view justify, std::optional<std::uint32_t> margin,
                           bool chrome, std::optional<std::uint64_t> sleepAfterUs) noexcept {
  Shell* shell = ViewBookShell(app, tour, justify, margin, chrome, sleepAfterUs);
  return shell == nullptr ? nullptr : &shell->Book();
}

Shell* ViewBookShell(App& app, bool tour, std::string_view justify, std::optional<std::uint32_t> margin, bool chrome,
                     std::optional<std::uint64_t> sleepAfterUs) noexcept {
  layout::Justification justification = layout::Justification::kRagged;
  if (justify == "book") {
    justification = layout::Justification::kAsTheBook;
  } else if (justify == "justified") {
    justification = layout::Justification::kJustified;
  } else if (!justify.empty() && justify != "ragged") {
    return nullptr;
  }
  const Services& device = app.Device();
  const auto pixels = static_cast<std::uint16_t>(std::min<std::uint32_t>(margin.value_or(kBookMargin), 65535));
  Shell* shell =
      Shown(app, new (std::nothrow) Shell(device.display, device.clock, device.storage, app.Stream(), device.fonts,
                                          kDefaultLanguage, pixels, epub::BudgetForPsram(device.heapPsramBytes)));
  if (shell == nullptr) {
    return nullptr;
  }
  BookViewer* const viewer = &shell->Book();
  if (tour) {
    viewer->Tour();
  }
  if (margin) {
    viewer->UseGivenMargin();
  }
  viewer->ShowPageChrome(chrome);
  viewer->UseSizeDensity(device.pixelsPerInch);
  viewer->UseFastBookSelection(device.fastBookSelection);
  viewer->UseFastChapters(device.fastChapters);
  if (device.halfAtStart) {
    shell->StartWithHalfRefresh();
  }
  viewer->ShowBattery(&app.Battery());
  shell->Device().UseWallClock(device.wallClock);
  shell->Device().UseLight(device.light);
  shell->Device().UseHaptics(device.haptics);
  viewer->ObserveMemory(device.memory);
#ifdef BN_PICTURE_JOBS
  if (device.jobs) {
    viewer->UseJobs(*device.jobs);
  }
#endif
#ifdef BN_IMPORT_JOBS
  if (device.importJobs) {
    viewer->UseImportJobs(*device.importJobs);
  }
#endif
  viewer->SetPowerControls(device.power.Controls());
  viewer->UseButtonRow(device.buttonRow);
  viewer->NameDevice(device.deviceName, device.serialNumber);
  viewer->SleepAfter(sleepAfterUs.value_or(BookViewer::kSleepAfterUs));
  // An alignment asked for wins over the one the settings keep.
  if (!justify.empty()) {
    viewer->Justify(justification);
  }
  // Without PSRAM, the importer does not fit beside the viewer.
  if (device.heapPsramBytes < epub::kLeastPsramBytes) {
    viewer->GiveUpMemoryToImport();
  }
  return shell;
}

}  // namespace bn::reader
