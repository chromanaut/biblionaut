#include <esp_rom_sys.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "core/crash.h"
#include "core/heap.h"
#include "crash_test.h"
#include "gray_check.h"
#include "hw/platform.h"
#include "partition_check.h"
#include "reader/app.h"
#include "window_check.h"
#ifdef BN_DRAWING_VIEWER
#include "reader/drawing_viewer.h"
#endif

namespace {

// Plain console output goes through the ROM printf: it is unbuffered and does
// not touch the C library's buffered stdio. This toolchain's picolibc has an
// off-by-one in its buffered put path (fputc and friends) that can write one
// byte past the stream buffer and corrupt the heap.
//
// It is only used before the diagnostic stream starts and for fatal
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
  // puts the size that could not be had into the crash report.
  static char message[64];
  std::snprintf(message, sizeof(message), "out of memory: %u bytes, alignment %u", static_cast<unsigned>(failure.size),
                static_cast<unsigned>(failure.alignment));
  esp_system_abort(message);
}

// Says on the console that an earlier run crashed. The report itself goes
// out on the diagnostic stream once the application starts.
void AnnounceSavedCrash() noexcept {
  const bn::core::CrashReport* report = bn::hw::SystemCrashStore().Saved();
  if (report == nullptr) {
    return;
  }
  // No addresses here: they would be read as belonging to this firmware,
  // and the crash may have been in an earlier one.
  esp_rom_printf("Crash report saved %u restart(s) ago: %s, in task %s. bn-trace shows all of it.\n",
                 static_cast<unsigned>(report->bootsSince), report->reason.data(), report->task.data());
}

}  // namespace

extern "C" void app_main() {
  bn::core::SetHeapFailureHandler(OnHeapFailure);
  esp_rom_printf("Biblionaut %s (%s)\n", bn::reader::Version(), bn::hw::PortName());
  // Found before anything can drive the panel. A firmware in a device it
  // was not built for runs, so that it can be flashed over, but leaves the
  // panel alone.
  if (std::strcmp(bn::hw::DeviceFound(), bn::hw::DeviceBuiltFor()) != 0) {
    esp_rom_printf("This is an %s, and this firmware is for the %s: it leaves the panel alone.\n",
                   bn::hw::DeviceFound(), bn::hw::DeviceBuiltFor());
  }
  AnnounceSavedCrash();
  bn::firmware::AnnounceCrashTest();
  bn::firmware::RunPartitionCheck();
  bn::firmware::RunWindowCheck();
  bn::firmware::RunGrayCheck();

  static bn::reader::App app(bn::reader::DefaultServices());
#ifdef BN_PLANE_CHECK
  esp_rom_printf("Plane check build: the panel's planes are read back whenever it comes to rest.\n");
  app.CheckPanelPlanes();
#endif
#ifdef BN_STORAGE_CHECK
  esp_rom_printf("Storage check build: the SD card is written to at start and at each press of Power.\n");
  app.CheckStorage();
#endif
#ifdef BN_BOOK_CHECK
#ifdef BN_BOOK_CHECK_BRIEF
  esp_rom_printf(
      "Book check build, brief: every book on the SD card is opened at start and at each press of "
      "Power, and none is read through.\n");
  app.CheckBooks(true);
#else
  esp_rom_printf("Book check build: every book on the SD card is read at start and at each press of Power.\n");
  app.CheckBooks();
#endif
  if (app.BookChecker() == nullptr) {
    esp_rom_printf("There is not the memory for the book check: it will not run.\n");
  }
#endif
#ifdef BN_LAYOUT_CHECK
  esp_rom_printf("Layout check build: the layout code is timed at start and at each press of Power.\n");
  app.CheckLayout();
  if (app.LayoutChecker() == nullptr) {
    esp_rom_printf("There is not the memory for the layout check: it will not run.\n");
  }
#endif
#ifdef BN_PAGES_CHECK
  esp_rom_printf(
      "Pages check build: the bundles in /pages on the SD card are set in pages at start and at each press of "
      "Power.\n");
  app.CheckPages();
  if (app.PagesChecker() == nullptr) {
    esp_rom_printf("There is not the memory for the pages check: it will not run.\n");
  }
#endif
#ifdef BN_IMPORT_CHECK
  esp_rom_printf(
      "Import check build: every book under /books on the SD card is made a bundle, written to the card, at start "
      "and at each press of Power.\n");
  app.CheckImport(BN_IMPORT_CHECK_FOLDER);
  if (app.ImportChecker() == nullptr) {
    esp_rom_printf("There is not the memory for the import check: it will not run.\n");
  }
#endif
#ifdef BN_DRAWING_VIEWER
  esp_rom_printf(
      "Drawing viewer build: the SVG, PNG and JPEG files in /drawings on the SD card are shown, Down and Up going "
      "from one to the next.\n");
#ifdef BN_DRAWING_TOUR
  esp_rom_printf("Drawing tour: each drawing is shown once, by itself, and timed.\n");
  app.ViewDrawings(bn::reader::DrawingViewer::kFolder, true);
#else
  app.ViewDrawings(bn::reader::DrawingViewer::kFolder);
#endif
  if (app.DrawingsViewer() == nullptr) {
    esp_rom_printf("There is not the memory for the drawing viewer: it will not run.\n");
  }
#endif
#ifdef BN_TEXT_VIEWER
  esp_rom_printf(
      "Text viewer build: the text of /layout/paragraphs.txt on the SD card is shown in the faces of the fonts "
      "partition's image, Right and Left turning the page, Confirm changing the size and Back the face.\n");
  if (bn::hw::SystemFonts().Size() == 0) {
    esp_rom_printf("This device's flash has no fonts partition: flash the firmware's partition table.\n");
  }
#ifdef BN_TEXT_TOUR
  esp_rom_printf("Text tour: two pages in each face at each size are shown, by itself, and timed.\n");
  app.ViewText(true);
#else
  app.ViewText();
#endif
  if (app.TextsViewer() == nullptr) {
    esp_rom_printf("There is not the memory for the text viewer: it will not run.\n");
  }
#endif
#ifdef BN_BOOK_VIEWER
  esp_rom_printf(
      "Book viewer build: the books in the bundles of /pages on the SD card are shown in the faces of the fonts "
      "partition's image, Down and Up turning the page, Right and Left going to the chapter after and the one "
      "before, Confirm changing the size and, held, the face, and Back going to the next book.\n");
  if (bn::hw::SystemFonts().Size() == 0) {
    esp_rom_printf("This device's flash has no fonts partition: flash the firmware's partition table.\n");
  }
#ifdef BN_BOOK_TOUR
  esp_rom_printf("Book tour: some pages of each book are shown, by itself, and timed.\n");
  static_cast<void>(app.ViewBook(true));
#else
  static_cast<void>(app.ViewBook());
#endif
  if (app.BooksViewer() == nullptr) {
    esp_rom_printf("There is not the memory for the book viewer: it will not run.\n");
  }
#endif
  app.Start();

  // From here on the loop is watched. Each turn reports to the watchdog,
  // and if none does for CONFIG_ESP_TASK_WDT_TIMEOUT_S seconds, because
  // something a turn called has not come back, the firmware stops in the
  // panic handler with a crash report that says where it was, and restarts
  // (sdkconfig.defaults has the settings). Starting is not watched: the
  // panel takes seconds over its first picture, and a card over being
  // found.
  if (esp_task_wdt_add(nullptr) != ESP_OK) {
    esp_rom_printf("The watchdog would not take the application's task: a hang will not be noticed.\n");
  }
  while (true) {
    // A pause before each turn, as long as the application asks: none while
    // it has work waiting, but for one now and then. (The buttons are read,
    // and presses timed, by the hardware layer on its own schedule.)
    const std::uint64_t pauseUs = app.PauseUs();
    if (pauseUs > 0) {
      vTaskDelay(std::max<TickType_t>(1, pdMS_TO_TICKS(pauseUs / 1000)));
    } else {
      taskYIELD();
    }
    app.Tick();
    bn::firmware::RunCrashTest(app);
    (void)esp_task_wdt_reset();
  }
}
