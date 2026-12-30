#include <esp_rom_sys.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstdint>
#include <cstdio>
#include <optional>

#include "app/default_services.h"
#include "checks/book_check.h"
#include "checks/import_check.h"
#include "checks/layout_check.h"
#include "checks/pages_check.h"
#include "checks/power_check.h"
#include "checks/setup.h"
#include "checks/storage_check.h"
#include "clock_check.h"
#include "core/crash.h"
#include "core/heap.h"
#include "crash_test.h"
#include "gray_check.h"
#ifdef BN_GLYPH_TRIAL
#include "glyph_trial.h"
#endif
#include "hw/platform.h"
#include "partition_check.h"
#ifdef BN_READER_PICTURES
#include "picture_trial.h"
#endif
#include "reader/app.h"
#include "reader/controls_viewer.h"
#include "reader/drawing_viewer.h"
#include "reader/shell.h"
#include "reader/text_viewer.h"
#include "reader/version.h"
#include "reader/viewers.h"
#include "render_check.h"
#ifdef BN_BOOK_RESPONSIVENESS
#include "responsiveness.h"
#endif
#ifdef BN_BOOK_TOUR
#include "tour_command.h"
#endif
#include "window_check.h"

namespace {

// The most the firmware may request from the heap in one block at start. The
// object that a setup function allocates whole there for the application, a
// check or a viewer (checks/setup.h, reader/viewers.h), is one block. The
// memory each one works in besides comes from separate allocations, none
// larger. The heap's largest region is what the firmware's static RAM
// leaves of the first 256 KiB of an ESP32-C3's RAM
// (app/firmware/size-limits keeps static RAM within its limit, about 74 KB),
// minus what the hardware layer allocates before the application starts.
// So a block of 128 KiB leaves room for both. The asserts below hold every
// class that those functions allocate this way to the limit, whichever build
// switch enables it, so that the firmwares CI builds check them all.
constexpr std::size_t kMostInOnePiece = 131072;
static_assert(sizeof(bn::checks::BookCheck) <= kMostInOnePiece,
              "the book check is larger than the largest block the heap can allocate");
static_assert(sizeof(bn::checks::LayoutCheck) <= kMostInOnePiece,
              "the layout check is larger than the largest block the heap can allocate");
static_assert(sizeof(bn::checks::PagesCheck) <= kMostInOnePiece,
              "the pages check is larger than the largest block the heap can allocate");
static_assert(sizeof(bn::checks::ImportCheck) <= kMostInOnePiece,
              "the import check is larger than the largest block the heap can allocate");
static_assert(sizeof(bn::checks::StorageCheck) <= kMostInOnePiece,
              "the storage check is larger than the largest block the heap can allocate");
static_assert(sizeof(bn::checks::PowerCheck) <= kMostInOnePiece,
              "the power check is larger than the largest block the heap can allocate");
static_assert(sizeof(bn::reader::Shell) <= kMostInOnePiece,
              "the shell with the book viewer is larger than the largest block the heap can allocate");
static_assert(sizeof(bn::reader::TextViewer) <= kMostInOnePiece,
              "the text viewer is larger than the largest block the heap can allocate");
static_assert(sizeof(bn::reader::ControlsViewer) <= kMostInOnePiece,
              "the controls viewer is larger than the largest block the heap can allocate");
static_assert(sizeof(bn::reader::DrawingViewer) <= kMostInOnePiece,
              "the drawing viewer is larger than the largest block the heap can allocate");

// Plain console output uses the ROM printf: it is unbuffered and does not touch
// the C library's buffered stdio. This toolchain's picolibc has an off-by-one
// in its buffered put path (fputc and friends) that can write one byte past the
// stream buffer and corrupt the heap.
//
// The firmware uses it only before the diagnostic stream starts and for fatal
// conditions: ROM output bypasses the serial driver, so printing while frames
// are being sent could land in the middle of one.
void OnHeapFailure(const bn::core::HeapFailure& failure) noexcept {
  if (!failure.fatal) {
    esp_rom_printf("heap allocation failed: %u bytes, alignment %u\n", static_cast<unsigned>(failure.size),
                   static_cast<unsigned>(failure.alignment));
    return;
  }
  // Nothing can be returned to the caller, so the firmware stops here. Doing
  // it with this message, instead of leaving it to the abort() that follows,
  // puts the size that could not be allocated into the crash report.
  static char message[64];
  std::snprintf(message, sizeof(message), "out of memory: %u bytes, alignment %u", static_cast<unsigned>(failure.size),
                static_cast<unsigned>(failure.alignment));
  esp_system_abort(message);
}

// Logs to the console that an earlier run crashed. The application sends the
// report itself on the diagnostic stream once it starts.
void AnnounceSavedCrash() noexcept {
  const bn::core::CrashReport* report = bn::hw::SystemCrashStore().Saved();
  if (report == nullptr) {
    return;
  }
  // No addresses here: anyone reading them would take them as belonging to
  // this firmware, and the crash may have been in an earlier one.
  esp_rom_printf("Crash report saved %u restart(s) ago: %s, in task %s. bn-trace decodes the whole report.\n",
                 static_cast<unsigned>(report->bootsSince), report->reason.data(), report->task.data());
}

}  // namespace

extern "C" void app_main() {
  bn::core::SetHeapFailureHandler(OnHeapFailure);
  // The port's name is the device that was found: an X4 or an X3 in their
  // firmware. Another board's firmware names that board, or "not a t5" (and
  // so on) on any other device. It is known before anything can drive the
  // panel, because each firmware decides by it which panel to drive, or
  // whether to drive one at all.
  esp_rom_printf("Biblionaut %s (%s)\n", bn::reader::Version(), bn::hw::PortName());
  bn::hw::BringUpBoard();
  AnnounceSavedCrash();
  bn::firmware::AnnounceCrashTest();
  bn::firmware::RunPartitionCheck();
  bn::firmware::RunRenderCheck();
  bn::firmware::RunWindowCheck();
  bn::firmware::RunGrayCheck();
  bn::firmware::RunClockCheck();

#ifdef BN_BOOK_TOUR
  if (bn::firmware::RunTourCommand()) {
    return;
  }
#endif
#ifdef BN_READER_PICTURES
  if (!bn::firmware::PreparePictureTrial()) {
    return;
  }
#endif
#ifdef BN_BOOK_RESPONSIVENESS
  static bn::firmware::Responsiveness workload;
  if (!workload.Prepare()) {
    return;
  }
  static bn::reader::App app(bn::app::DefaultServices(workload.Input(), bn::hw::WhyStarted()));
#elif defined(BN_RUNTIME_BOOK)
  auto* fonts = bn::firmware::PrepareRuntimeFonts();
  if (!fonts) {
    esp_rom_printf("Runtime trial could not measure the face.\n");
    return;
  }
  static bn::reader::App app(bn::app::DefaultServices(bn::hw::SystemInput(), bn::hw::WhyStarted(), *fonts));
#else
  static bn::reader::App app(bn::app::DefaultServices());
#endif
#ifdef BN_PLANE_CHECK
  esp_rom_printf("Plane check build: the firmware reads back the panel's planes whenever the panel becomes idle.\n");
  bn::hw::CheckPanelPlanes();
#endif
#ifdef BN_STORAGE_CHECK
  esp_rom_printf("Storage check build: the check writes to the SD card at start and at each press of Power.\n");
  if (bn::checks::CheckStorage(app) == nullptr) {
    esp_rom_printf("There is not enough memory for the storage check, so it will not run.\n");
  }
#endif
#ifdef BN_BOOK_CHECK
#ifdef BN_BOOK_CHECK_BRIEF
  esp_rom_printf(
      "Book check build, brief: the check opens every book on the SD card at start and at each press of "
      "Power, and reads none of them in full.\n");
  constexpr bool kBookCheckBrief = true;
#else
  esp_rom_printf("Book check build: the check reads every book on the SD card at start and at each press of Power.\n");
  constexpr bool kBookCheckBrief = false;
#endif
  if (bn::checks::CheckBooks(app, kBookCheckBrief) == nullptr) {
    esp_rom_printf("There is not enough memory for the book check, so it will not run.\n");
  }
#endif
#ifdef BN_LAYOUT_CHECK
  esp_rom_printf("Layout check build: the check times the layout code at start and at each press of Power.\n");
  if (bn::checks::CheckLayout(app) == nullptr) {
    esp_rom_printf("There is not enough memory for the layout check, so it will not run.\n");
  }
#endif
#ifdef BN_PAGES_CHECK
  esp_rom_printf(
      "Pages check build: the check lays out the bundles in /.biblionaut/bundles on the SD card in pages at start and "
      "at each press of Power.\n");
  if (bn::checks::CheckPages(app) == nullptr) {
    esp_rom_printf("There is not enough memory for the pages check, so it will not run.\n");
  }
#endif
#ifdef BN_IMPORT_CHECK
  esp_rom_printf(
      "Import check build: the check imports every book under /books on the SD card into a bundle that it writes "
      "to the card, at start and at each press of Power.\n");
  if (bn::checks::CheckImport(app, BN_IMPORT_CHECK_FOLDER) == nullptr) {
    esp_rom_printf("There is not enough memory for the import check, so it will not run.\n");
  }
#endif
#ifdef BN_DRAWING_VIEWER
  esp_rom_printf(
      "Drawing viewer build: the viewer shows the SVG, PNG, JPEG and GIF files in /drawings on the SD card, and "
      "Down and Up move from one to the next.\n");
#ifdef BN_DRAWING_TOUR
  esp_rom_printf("Drawing tour: the viewer shows each drawing once, with no button presses, and times it.\n");
  constexpr bool kDrawingTour = true;
#else
  constexpr bool kDrawingTour = false;
#endif
  if (bn::reader::ViewDrawings(app, bn::reader::DrawingViewer::kFolder, kDrawingTour) == nullptr) {
    esp_rom_printf("There is not enough memory for the drawing viewer, so it will not run.\n");
  }
#endif
#ifdef BN_TEXT_VIEWER
  esp_rom_printf(
      "Text viewer build: the viewer shows the text of /layout/paragraphs.txt on the SD card in the faces of the "
      "fonts partition's image. Right and Left turn the page, Confirm changes the size and Back changes the face.\n");
  if (bn::hw::SystemFonts().Size() == 0) {
    esp_rom_printf("This device's flash has no fonts partition: flash the firmware's partition table.\n");
  }
#ifdef BN_TEXT_TOUR
  esp_rom_printf(
      "Text tour: the viewer shows two pages in each face at each size, with no button presses, and times them.\n");
  constexpr bool kTextTour = true;
#else
  constexpr bool kTextTour = false;
#endif
  if (bn::reader::ViewText(app, kTextTour) == nullptr) {
    esp_rom_printf("There is not enough memory for the text viewer, so it will not run.\n");
  }
#endif
#ifdef BN_CONTROLS_VIEWER
  esp_rom_printf(
      "Controls viewer build: the viewer shows a page of two sliders that set nothing, in the faces of the fonts "
      "partition's image. Up and Right raise the marked slider, Down and Left lower it, Confirm marks the other, and "
      "a finger on a touch panel sets a slider where it lands and slides.\n");
  if (bn::hw::SystemFonts().Size() == 0) {
    esp_rom_printf("This device's flash has no fonts partition: flash the firmware's partition table.\n");
  }
  if (bn::reader::ViewControls(app) == nullptr) {
    esp_rom_printf("There is not enough memory for the controls viewer, so it will not run.\n");
  }
#endif
#ifdef BN_BOOK_VIEWER
  esp_rom_printf(
      "Book viewer build: the viewer shows the books in /books on the SD card in the faces of the "
      "fonts partition's image. In the library, Down and Up move the mark and Confirm opens the marked book. "
      "In a book, Down and Up turn the page, Right and Left go to the next and the previous chapter, and "
      "Confirm opens the menu.\n");
  if (bn::hw::SystemFonts().Size() == 0) {
    esp_rom_printf("This device's flash has no fonts partition: flash the firmware's partition table.\n");
  }
#ifdef BN_BOOK_MARGIN
  // The margin the build was given, in place of the application's default.
  constexpr std::optional<std::uint32_t> kMargin = BN_BOOK_MARGIN;
#else
  constexpr std::optional<std::uint32_t> kMargin;
#endif
#ifdef BN_BOOK_TOUR
#ifdef BN_READER_PICTURES
  constexpr bool kBookTour = false;
#elif defined(BN_GLYPH_TRIAL)
  const bool kBookTour = !bn::firmware::GlyphTrialResumes();
#else
  constexpr bool kBookTour = true;
#endif
  if (kBookTour) {
    esp_rom_printf("Book tour: the viewer shows some pages of each book, with no button presses, and times them.\n");
  }
#else
  constexpr bool kBookTour = false;
#endif
#ifdef BN_BOOK_RESPONSIVENESS
  if (!workload.Attach(app, bn::reader::ViewBookShell(app, kBookTour, "", kMargin, true, 0))) {
    return;
  }
#elif defined(BN_GLYPH_TRIAL)
  auto* shell = bn::reader::ViewBookShell(app, kBookTour, "", kMargin, true, {});
  if (shell == nullptr) {
    esp_rom_printf("glyph trial: no room for the viewer.\n");
    return;
  }
#ifdef BN_RUNTIME_SIZES
  bn::firmware::AttachSizeMenu(*shell, app.Device().heapPsramBytes);
#endif
#ifdef BN_READER_PICTURES
  // Leave the next page and import for the next scripted press.
#ifdef BN_RUNTIME_BOOK
  shell->Book().ShowPageChrome(false);
#endif
  shell->OpenFirstIfMissing();
  shell->Book().DrawAhead(false);
  shell->Book().LayoutDuringRefresh([]() noexcept { return false; });
  shell->Book().ImportAhead(bn::reader::BookViewer::ImportReach::kNothing);
#endif
#else
  if (bn::reader::ViewBook(app, kBookTour, "", kMargin) == nullptr) {
    esp_rom_printf("There is not enough memory for the book viewer, so it will not run.\n");
  }
#endif
#endif
#ifdef BN_POWER_CHECK
  esp_rom_printf("Power check build (" BN_POWER_CHECK_NAME
                 "): the check records what uses the battery in "
                 "/biblionaut-power on the SD card.\n");
  bn::checks::PowerCheck::Settings power;
  power.mode = static_cast<bn::core::PowerMode>(BN_POWER_CHECK);
  power.stopMillivolts = BN_POWER_CHECK_STOP_MV;
  power.turnEveryUs = std::uint64_t{BN_POWER_CHECK_TURN_S} * 1'000'000;
#ifdef BN_POWER_CHECK_BUSY
  esp_rom_printf(
      "On the battery, the check keeps the processor busy most of the time, so that the battery drains faster.\n");
  power.keepBusy = &bn::hw::KeepProcessorBusy;
#endif
  if (bn::checks::CheckPower(app, power) == nullptr) {
    esp_rom_printf("There is not enough memory for the power check, so it will not run.\n");
  }
#endif
  app.Start();
#ifdef BN_GLYPH_TRIAL
  // Give the reader first choice of the heap's large blocks.
#if defined(BN_RUNTIME_BOOK) && !defined(CONFIG_SPIRAM) && !defined(BN_LIVE_FONTS)
  if (shell->WorkspaceBytes() == 0) {
    app.Stream().SendText("runtime trial: no workspace");
    app.Flush();
    return;
  }
#endif
  bn::firmware::StartGlyphTrial(*shell, app.Stream(), app.Device().heapPsramBytes);
#endif
#ifdef BN_BOOK_RESPONSIVENESS
  if (!workload.ApplyPressure(app)) {
    app.Stream().SendText("response: failed");
    app.Flush();
    return;
  }
#endif

  // From here on, the watchdog watches the loop. Each turn reports to the
  // watchdog. If no turn reports for CONFIG_ESP_TASK_WDT_TIMEOUT_S seconds,
  // because something a turn called has not returned, the firmware stops in
  // the panic handler with a crash report that shows where it was, and
  // restarts (sdkconfig.defaults has the settings). The watchdog does not
  // watch the start: the panel takes seconds to show its first picture, and
  // a card takes seconds to be found.
  if (esp_task_wdt_add(nullptr) != ESP_OK) {
    esp_rom_printf("The watchdog rejected the application's task, so nothing will detect a hang.\n");
  }
  while (true) {
    // A pause before each turn, if the application requests one: none
    // while it has work waiting, except for one now and then. The hardware
    // layer makes the pause. The layer ends the pause sooner if it has
    // something for the application, such as a button event or the panel
    // becoming idle. With no work pending, the layer may lengthen the
    // pause, and sleep through it if this firmware can sleep. (The hardware
    // layer reads the buttons, and times presses, on its own schedule.)
    if (app.PauseUs() > 0) {
      bn::hw::WaitForTurn(app.Idle());
    } else {
      taskYIELD();
    }
    app.Tick();
#if defined(BN_BOOK_RESPONSIVENESS) || defined(BN_READER_PICTURES)
#ifdef BN_READER_PICTURES
    if (bn::firmware::PictureTrialFinished(app, *shell)) {
#else
    if (workload.Finished(app)) {
#endif
      app.Flush();
      (void)esp_task_wdt_delete(nullptr);
      return;
    }
#endif
    bn::firmware::RunCrashTest(app);
    (void)esp_task_wdt_reset();
  }
}
