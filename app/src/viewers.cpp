#include "app/viewers.h"

#include <algorithm>
#include <cstdint>
#include <new>
#include <optional>
#include <string_view>

#include "app/app.h"
#include "app/screen_switcher.h"
#include "books/built_in_tables.h"
#include "epub/memory_budget.h"
#include "layout/reading_choices.h"
#include "reader/book_viewer.h"
#include "trials/controls_viewer.h"
#include "trials/drawing_viewer.h"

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
  ScreenSwitcher* switcher = ViewBookSwitcher(app, tour, justify, margin, chrome, sleepAfterUs);
  return switcher == nullptr ? nullptr : &switcher->Book();
}

ScreenSwitcher* ViewBookSwitcher(App& app, bool tour, std::string_view justify, std::optional<std::uint32_t> margin,
                                 bool chrome, std::optional<std::uint64_t> sleepAfterUs) noexcept {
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
  ScreenSwitcher* switcher = Shown(
      app, new (std::nothrow) ScreenSwitcher(device.display, device.clock, device.storage, app.Stream(), device.fonts,
                                             kDefaultLanguage, pixels, epub::BudgetForPsram(device.heapPsramBytes)));
  if (switcher == nullptr) {
    return nullptr;
  }
  BookViewer* const viewer = &switcher->Book();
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
    switcher->StartWithHalfRefresh();
  }
  switcher->WatchInput(device.input);
  viewer->ShowBattery(&app.Battery());
  switcher->Device().UseWallClock(device.wallClock);
  switcher->Device().UseLight(device.light);
  switcher->Device().UseHaptics(device.haptics);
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
  return switcher;
}

}  // namespace bn::reader
