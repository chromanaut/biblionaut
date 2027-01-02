#include <esp_random.h>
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
#include "epub/xml.h"
#include "gray_check.h"
#ifdef BN_BOOK_VIEWER
#include "reader_fonts.h"
#endif
#include "hw/platform.h"
#include "partition_check.h"
#ifdef BN_GLYPH_TRIAL
#include "picture_trial.h"
#endif
#include "app/app.h"
#include "app/screen_switcher.h"
#include "app/viewers.h"
#include "render_check.h"
#include "settings/version.h"
#include "trials/controls_viewer.h"
#include "trials/drawing_viewer.h"
#ifdef BN_BOOK_RESPONSIVENESS
#include "responsiveness.h"
#endif
#ifdef BN_BOOK_TOUR
#include "tour_command.h"
#endif
#include "window_check.h"

namespace {

// The largest object that a setup function may allocate for a check or a viewer
// (checks/setup.h, app/viewers.h). The function allocates the object as one block
// of the heap, whose largest free block on an ESP32-C3 is not much larger
// (docs/checks.md, The largest block the heap can allocate). Every firmware
// compiles all of these asserts, whichever check or viewer it has, so CI checks
// every class.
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
static_assert(sizeof(bn::reader::ScreenSwitcher) <= kMostInOnePiece,
              "the screen switcher with the book viewer is larger than the largest block the heap can allocate");
static_assert(sizeof(bn::reader::ControlsViewer) <= kMostInOnePiece,
              "the controls viewer is larger than the largest block the heap can allocate");
static_assert(sizeof(bn::reader::DrawingViewer) <= kMostInOnePiece,
              "the drawing viewer is larger than the largest block the heap can allocate");

// Console output uses the ROM's printf, which has no buffer. Do not use the C
// library's buffered output: an off-by-one in this toolchain's picolibc (fputc
// and similar functions) can write one byte past the stream's buffer and corrupt
// the heap.
//
// Use the ROM's printf only before the diagnostic stream starts, and to report a
// failure. It bypasses the serial driver, so its output could land in the middle
// of a frame.
void OnHeapFailure(const bn::core::HeapFailure& failure) noexcept {
  if (!failure.fatal) {
    esp_rom_printf("heap allocation failed: %u bytes, alignment %u\n", static_cast<unsigned>(failure.size),
                   static_cast<unsigned>(failure.alignment));
    return;
  }
  // The caller cannot handle the failure, and core would call abort() next. Stop
  // here instead, so that the crash report has the size of the failed request.
  static char message[64];
  std::snprintf(message, sizeof(message), "out of memory: %u bytes, alignment %u", static_cast<unsigned>(failure.size),
                static_cast<unsigned>(failure.alignment));
  esp_system_abort(message);
}

// Logs to the console that an earlier run crashed. The application later sends
// the whole report on the diagnostic stream.
void AnnounceSavedCrash() noexcept {
  const bn::core::CrashReport* report = bn::hw::SystemCrashStore().Saved();
  if (report == nullptr) {
    return;
  }
  // Log no addresses. They may belong to an earlier firmware, and a person would
  // look them up in this one.
  esp_rom_printf("Crash report saved %u restart(s) ago: %s, in task %s. bn-trace decodes the whole report.\n",
                 static_cast<unsigned>(report->bootsSince), report->reason.data(), report->task.data());
}

// Gives the XML parsers a different salt at each start, so that nobody can write
// a book that makes their hash tables slow (docs/xml.md). With the radio off, the
// chip guarantees only pseudo-random numbers. But the bootloader has mixed
// electrical noise into them, so a book's author cannot predict them.
void SaltXmlParsers() noexcept {
  bn::epub::XmlParser::Salt salt{};
  esp_fill_random(salt.data(), salt.size());
  bn::epub::XmlParser::SetSalt(salt);
}

}  // namespace

extern "C" void app_main() {
  bn::core::SetHeapFailureHandler(OnHeapFailure);
  // PortName() detects the board before anything can drive a panel. The name is
  // the device's, such as "x4" or "x3", or "not a t5" if the T5's firmware runs on
  // another device. On the wrong device, the firmware drives no panel.
  esp_rom_printf("Biblionaut %s (%s)\n", bn::reader::Version(), bn::hw::PortName());
  bn::hw::BringUpBoard();
  AnnounceSavedCrash();
  SaltXmlParsers();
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
#ifdef BN_GLYPH_TRIAL
  if (!bn::firmware::PreparePictureTrial()) {
    return;
  }
#endif
#ifdef BN_BOOK_RESPONSIVENESS
  static bn::firmware::Responsiveness workload;
  if (!workload.Prepare()) {
    return;
  }
  auto& input = workload.Input();
#elif defined(BN_BOOK_VIEWER)
  auto& input = bn::hw::SystemInput();
#endif
#ifdef BN_BOOK_VIEWER
  auto* fonts = bn::firmware::OpenReaderFonts();
  if (!fonts) {
    return;
  }
  static bn::reader::App app(bn::app::DefaultServices(input, bn::hw::WhyStarted(), *fonts));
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
#ifdef BN_BOOK_TOUR
#ifdef BN_GLYPH_TRIAL
  constexpr bool kBookTour = false;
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
  auto* switcher = bn::reader::ViewBookSwitcher(app, kBookTour, "", std::nullopt, true, 0);
  if (!workload.Attach(app, switcher)) {
    return;
  }
#else
  auto* switcher = bn::reader::ViewBookSwitcher(app, kBookTour, "", std::nullopt, true, {});
  if (!switcher) {
    esp_rom_printf("There is not enough memory for the book viewer.\n");
    return;
  }
#endif
  bn::firmware::ConfigureReaderFonts(*switcher, app.Device().heapPsramBytes);
#if defined(BN_BOOK_RESPONSIVENESS) || defined(BN_GLYPH_TRIAL)
  // The scripted presses choose items of the menu, which buttons can do only on a
  // device with a row of buttons. Treat every board as such a device.
  switcher->Book().UseButtonRow(true);
#endif
#ifdef BN_GLYPH_TRIAL
  // Do nothing ahead, so that the next scripted press includes the cost of the
  // next page and of its import.
  switcher->Book().ShowPageChrome(false);
  switcher->OpenFirstIfMissing();
  switcher->Book().DrawAhead(false);
  switcher->Book().LayoutDuringRefresh([]() noexcept { return false; });
  switcher->Book().ImportAhead(bn::reader::BookViewer::ImportReach::kNothing);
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
#ifdef BN_BOOK_VIEWER
  bn::firmware::StartReaderFonts(*switcher, app.Stream());
#endif
#ifdef BN_BOOK_RESPONSIVENESS
  if (!workload.ApplyPressure(app)) {
    app.Stream().SendText("response: failed");
    app.Flush();
    return;
  }
#endif

  // The watchdog watches the loop from here on (sdkconfig.defaults has its
  // settings). If a turn does not return within CONFIG_ESP_TASK_WDT_TIMEOUT_S
  // seconds, the panic handler saves a crash report and restarts the chip. The
  // watchdog does not watch the start, because finding a card can take seconds.
  if (esp_task_wdt_add(nullptr) != ESP_OK) {
    esp_rom_printf("The watchdog rejected the application's task, so nothing will detect a hang.\n");
  }
  while (true) {
    // The application requests no pause while it has work, except a short one now
    // and then for the idle task, which the watchdog also watches
    // (App::PauseUs()). A button event or the end of a refresh ends the wait
    // early. The chip may sleep during the wait if the application is idle.
    if (app.PauseUs() > 0) {
      bn::hw::WaitForTurn(app.Idle());
    } else {
      taskYIELD();
    }
    app.Tick();
#if defined(BN_BOOK_RESPONSIVENESS) || defined(BN_GLYPH_TRIAL)
#ifdef BN_GLYPH_TRIAL
    if (bn::firmware::PictureTrialFinished(app, *switcher)) {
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
