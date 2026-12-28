#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <string_view>
#include <thread>

#include "app/default_services.h"
#include "checks/power_check.h"
#include "checks/setup.h"
#include "core/heap.h"
#include "desktop/panel_window.h"
#include "desktop/sim_display.h"
#include "desktop/sim_power.h"
#include "hw/platform.h"
#include "reader/app.h"
#include "reader/drawing_viewer.h"
#include "reader/version.h"
#include "reader/viewers.h"

namespace {

void OnHeapFailure(const bn::core::HeapFailure& failure) noexcept {
  std::fprintf(stderr, "heap allocation failed: %zu bytes, alignment %zu%s\n", failure.size, failure.alignment,
               failure.fatal ? " (fatal)" : "");
}

void PrintUsage(const char* program) {
  std::fprintf(stderr,
               "usage: %s [--run-ms N] [--window]\n"
               "  --run-ms N   run for N milliseconds (default: start and exit; with\n"
               "               --window, run until the window is closed)\n"
               "  --window     show the panel in a window, and read the buttons from the\n"
               "               keyboard as well as from BN_INPUT (needs a build configured\n"
               "               with -DBN_DESKTOP_WINDOW=ON)\n"
               "Set BN_SERIAL_OUT to a file name to capture the diagnostic stream.\n"
               "Set BN_TURN_PAUSE_MS to how long the loop waits before each turn, in\n"
               "milliseconds (10); 0 runs the turns one after another.\n"
               "Set BN_PLANE_CHECK to read back and check the panel's planes whenever the\n"
               "panel becomes idle.\n"
               "Set BN_STORAGE to a folder that stands in for the SD card, and\n"
               "BN_STORAGE_CHECK to test the folder at start and at each (scripted) press\n"
               "of Power.\n"
               "Set BN_BOOK_CHECK instead to read every EPUB in that folder's books folder\n"
               "from end to end, at the same moments; set BN_BOOK_CHECK_BRIEF as well to\n"
               "only open each one, and read none of them in full.\n"
               "Set BN_LAYOUT_CHECK instead to time the layout code, and to lay out the\n"
               "text in that folder's layout folder in lines, at the same moments.\n"
               "Set BN_PAGES_CHECK instead to lay out the chapters of the bundles in that\n"
               "folder's .biblionaut/bundles folder in pages, and time them, at the same\n"
               "moments: the book viewer and the import check make bundles there, and\n"
               "bn-bundle card-path says where to copy one that bn-bundle made.\n"
               "Set BN_IMPORT_CHECK instead to make a bundle of every EPUB in that folder's\n"
               "books folder and import every chapter of it, at the same moments: the check\n"
               "writes the bundles in the folder's imported folder, or in the one that\n"
               "BN_IMPORT_CHECK_FOLDER names (/.biblionaut/bundles, the book viewer's).\n"
               "Set BN_DRAWINGS instead to show the SVG, PNG, JPEG and GIF files in that\n"
               "folder's drawings folder in place of the test pattern, with Down and Up\n"
               "moving from one to the next; set BN_DRAWING_TOUR as well to have the viewer\n"
               "go through them twice with no button presses.\n"
               "Set BN_TEXT instead to a fonts image (made by bn-font) to lay out the text\n"
               "of that folder's layout/paragraphs.txt in its faces a page at a time:\n"
               "Right and Left turn the page, Confirm changes the size and Back changes the\n"
               "face; set BN_TEXT_TOUR as well to have the viewer show two pages in each\n"
               "face at each size with no button presses.\n"
               "Set BN_CONTROLS instead to a fonts image to show a page of two sliders\n"
               "that set nothing: Up and Right raise the marked one, Down and Left lower\n"
               "it, and Confirm marks the other; on a device with a touch panel, a click\n"
               "or a drag on a slider sets it.\n"
               "Set BN_BOOK instead to a fonts image to read the EPUBs in that folder's\n"
               "books folder a page at a time. The viewer opens the last book read, or else\n"
               "the library, where Down and Up move the mark and Confirm opens the marked\n"
               "book. In a book, Down and Up turn the page, Right and Left go to the next\n"
               "and the previous chapter, and Confirm opens the menu, where Back goes up\n"
               "one list and, from the top list, closes the menu. The viewer writes what it\n"
               "makes of each book, the places in the books and the settings to that\n"
               "folder's .biblionaut folder. Set BN_BOOK_TOUR as well to have the viewer\n"
               "show some pages of each book with no button presses; BN_BOOK_JUSTIFY to\n"
               "ragged, book or justified for how the viewer justifies lines at first\n"
               "(book follows the book's own setting; if the variable is not set, as the\n"
               "settings on the card keep, or ragged);\n"
               "BN_BOOK_MARGIN to override the saved margin in pixels (default 8, at most a\n"
               "quarter of the panel's narrower side, 120 on an X4); and BN_BOOK_LINES to\n"
               "off for pages without the book's title above and the chapter's below.\n"
               "BN_BOOK_SLEEP_MS sets how long after the last press the device goes to\n"
               "sleep by itself when BN_ON_BATTERY is set (600000; 0 for never).\n"
               "The line above shows the battery's charge when BN_ON_BATTERY is set\n"
               "(below): 86%% at the default 4000 mV.\n"
               "Set BN_POWER_CHECK to awake, light or clock to record in that folder what\n"
               "uses the battery (BN_BATTERY_MV sets the battery's voltage in millivolts,\n"
               "BN_ON_BATTERY simulates running on the battery, and BN_BATTERY_MA gives\n"
               "it a gauge that measures that current in milliamps, negative while the\n"
               "battery discharges).\n"
               "BN_POWER_CHECK_LINE_MS sets how often the check writes a line (60000),\n"
               "BN_POWER_CHECK_AWAKE_MS how long it keeps the device awake at the start\n"
               "(60000), BN_POWER_CHECK_STOP_MV the voltage below which it switches the\n"
               "device off (3400), BN_POWER_CHECK_TURN_MS how often it turns a page in\n"
               "every other phase (0, never), and BN_POWER_CHECK_PHASE_MS how long each\n"
               "phase lasts (900000). BN_POWER_CHECK_BUSY_LINES has it alternate, on the\n"
               "battery, that many lines for which a device keeps its processor busy (0,\n"
               "never) with BN_POWER_CHECK_IDLE_LINES lines for which it does not (5).\n"
               "Set BN_CLOCK to the time at which the simulated device's clock starts\n"
               "(2026-12-24 13:45:10, or now for the computer's own time); without it the\n"
               "clock is not set, and an X4 has none.\n",
               program);
}

// Reads into `value` the number that an environment variable holds, or
// `otherwise` if it is not set. Returns false if it is set to something that
// is not a number.
bool NumberFrom(const char* name, std::uint64_t otherwise, std::uint64_t& value) {
  value = otherwise;
  // NOLINTNEXTLINE(concurrency-mt-unsafe): read before any other thread exists.
  const char* text = std::getenv(name);
  if (text == nullptr) {
    return true;
  }
  char* end = nullptr;
  const long long number = std::strtoll(text, &end, 10);
  if (end == text || *end != '\0' || number < 0) {
    return false;
  }
  value = static_cast<std::uint64_t>(number);
  return true;
}

// Reads the settings that BN_POWER_CHECK and its companion variables
// specify. Returns false if one of them cannot be parsed.
bool PowerCheckSettings(const char* mode, bn::checks::PowerCheck::Settings& settings) {
  const std::string_view name(mode);
  if (name == "awake") {
    settings.mode = bn::core::PowerMode::kAwake;
  } else if (name == "light") {
    settings.mode = bn::core::PowerMode::kLightSleep;
  } else if (name == "clock") {
    settings.mode = bn::core::PowerMode::kLowClock;
  } else {
    return false;
  }
  std::uint64_t lineMs = 0;
  std::uint64_t awakeMs = 0;
  std::uint64_t stopMv = 0;
  std::uint64_t turnMs = 0;
  std::uint64_t phaseMs = 0;
  std::uint64_t busyLines = 0;
  std::uint64_t idleLines = 0;
  constexpr std::uint64_t kMostLines = 10'000;
  if (!NumberFrom("BN_POWER_CHECK_LINE_MS", 60'000, lineMs) || lineMs == 0 ||
      !NumberFrom("BN_POWER_CHECK_AWAKE_MS", 60'000, awakeMs) || !NumberFrom("BN_POWER_CHECK_STOP_MV", 3400, stopMv) ||
      stopMv > 10'000 || !NumberFrom("BN_POWER_CHECK_TURN_MS", 0, turnMs) ||
      !NumberFrom("BN_POWER_CHECK_PHASE_MS", 900'000, phaseMs) || phaseMs == 0 ||
      !NumberFrom("BN_POWER_CHECK_BUSY_LINES", 0, busyLines) || busyLines > kMostLines ||
      !NumberFrom("BN_POWER_CHECK_IDLE_LINES", 5, idleLines) || idleLines > kMostLines) {
    return false;
  }
  settings.lineUs = lineMs * 1000;
  settings.awakeAtStartUs = awakeMs * 1000;
  settings.stopMillivolts = static_cast<std::uint32_t>(stopMv);
  settings.turnEveryUs = turnMs * 1000;
  settings.phaseUs = phaseMs * 1000;
  settings.keepBusy = &bn::hw::KeepProcessorBusy;
  settings.busyLines = static_cast<std::uint32_t>(busyLines);
  settings.idleLines = static_cast<std::uint32_t>(idleLines);
  return true;
}

// What the environment requests for every run.
struct Checks {
  bool planes = false;
  bool storage = false;
  bool books = false;
  bool booksBrief = false;
  bool layout = false;
  bool pages = false;
  // The import check, and the folder for its bundles, if one is given.
  bool import = false;
  std::string_view importFolder;
  bool drawings = false;
  bool drawingTour = false;
  // Text shown in the faces of the fonts image that BN_TEXT names, and
  // whether the viewer pages through it on its own.
  bool text = false;
  bool textTour = false;
  // A page of controls, in the faces of the fonts image that BN_CONTROLS
  // names.
  bool controls = false;
  // The card's books shown in the faces of the fonts image that BN_BOOK
  // names, and whether the viewer pages through them on its own.
  bool book = false;
  bool bookTour = false;
  const char* justify = nullptr;        // How the book viewer justifies lines at first, or null.
  std::optional<std::uint32_t> margin;  // The pixels it leaves around the text, if not the application's default.
  bool lines = true;                    // Whether it draws the lines above and below each page.
  // How long after the last press the device goes to sleep by itself, if
  // not after the viewer's own default.
  std::optional<std::uint64_t> sleepAfterUs;
  // The power check, which records what the battery is used for, and its
  // settings.
  bool power = false;
  bn::checks::PowerCheck::Settings powerSettings;
};

// How long the application runs: until the window is closed, or until a
// time.
struct Limit {
  bool untilClosed = false;
  std::chrono::steady_clock::time_point deadline;

  bool Over() const { return !untilClosed && std::chrono::steady_clock::now() >= deadline; }
};

// How one run of the application ended.
enum class Ended : std::uint8_t {
  kOver,    // The time was up, or the window was closed.
  kAsleep,  // The device was put to sleep.
};

// One run of the application, from its start to its end.
Ended Run(const bn::reader::Services& services, const Checks& checks, bn::hw::PanelWindow* window, const Limit& limit) {
  bn::reader::App app(services);
  if (checks.planes) {
    bn::hw::CheckPanelPlanes();
  }
  if (checks.storage) {
    bn::checks::CheckStorage(app);
  }
  if (checks.books) {
    bn::checks::CheckBooks(app, checks.booksBrief);
  }
  if (checks.layout) {
    bn::checks::CheckLayout(app);
  }
  if (checks.pages) {
    bn::checks::CheckPages(app);
  }
  if (checks.import) {
    bn::checks::CheckImport(app, checks.importFolder);
  }
  if (checks.drawings) {
    bn::reader::ViewDrawings(app, bn::reader::DrawingViewer::kFolder, checks.drawingTour);
  }
  if (checks.text) {
    bn::reader::ViewText(app, checks.textTour);
  }
  if (checks.controls) {
    bn::reader::ViewControls(app);
  }
  if (checks.book) {
    // main() checked the name before the run.
    bn::reader::ViewBook(app, checks.bookTour, checks.justify != nullptr ? checks.justify : "", checks.margin,
                         checks.lines, checks.sleepAfterUs);
  }
  if (checks.power) {
    bn::checks::CheckPower(app, checks.powerSettings);
  }
  app.Start();
  while (!limit.Over()) {
    app.Tick();
    if (app.Asleep()) {
      return Ended::kAsleep;  // The application has already sent everything.
    }
    if (window != nullptr && !window->Pump()) {
      break;
    }
    // As on the device: a pause before each turn, none while work is waiting
    // except for one now and then, and the hardware layer makes the pause.
    if (app.PauseUs() > 0) {
      bn::hw::WaitForTurn(app.Idle());
    }
  }
  app.Tick();
  app.Flush();
  return app.Asleep() ? Ended::kAsleep : Ended::kOver;
}

// With the device asleep and no application running, waits for Power to be
// held, as a device waits for it, ignoring every other button. Returns false
// if the time runs out, or the window is closed, first.
bool WaitForPower(bn::core::Input& input, bn::hw::PanelWindow* window, const Limit& limit) {
  while (!limit.Over()) {
    if (window != nullptr && !window->Pump()) {
      return false;
    }
    bn::core::InputEvent event{};
    while (input.Next(event)) {
      if (event.kind == bn::core::InputEventKind::kHold && event.button == bn::core::Button::kPower) {
        return true;
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return false;
}

}  // namespace

int main(int argc, char** argv) {
  long runMs = 0;
  bool runMsGiven = false;
  bool withWindow = false;
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--run-ms") == 0 && i + 1 < argc) {
      char* end = nullptr;
      runMs = std::strtol(argv[++i], &end, 10);
      runMsGiven = true;
      if (end == nullptr || *end != '\0' || runMs < 0) {
        PrintUsage(argv[0]);
        return 2;
      }
    } else if (std::strcmp(argv[i], "--window") == 0) {
      withWindow = true;
    } else {
      PrintUsage(argv[0]);
      return 2;
    }
  }

  bn::core::SetHeapFailureHandler(OnHeapFailure);

  // NOLINTBEGIN(concurrency-mt-unsafe): read once, before any other thread exists.
  const char* importFolder = std::getenv("BN_IMPORT_CHECK_FOLDER");
  const char* powerMode = std::getenv("BN_POWER_CHECK");
  Checks checks{.planes = std::getenv("BN_PLANE_CHECK") != nullptr,
                .storage = std::getenv("BN_STORAGE_CHECK") != nullptr,
                .books = std::getenv("BN_BOOK_CHECK") != nullptr,
                .booksBrief = std::getenv("BN_BOOK_CHECK_BRIEF") != nullptr,
                .layout = std::getenv("BN_LAYOUT_CHECK") != nullptr,
                .pages = std::getenv("BN_PAGES_CHECK") != nullptr,
                .import = std::getenv("BN_IMPORT_CHECK") != nullptr,
                .importFolder = importFolder != nullptr ? std::string_view(importFolder) : std::string_view(),
                .drawings = std::getenv("BN_DRAWINGS") != nullptr,
                .drawingTour = std::getenv("BN_DRAWING_TOUR") != nullptr,
                .text = std::getenv("BN_TEXT") != nullptr,
                .textTour = std::getenv("BN_TEXT_TOUR") != nullptr,
                .controls = std::getenv("BN_CONTROLS") != nullptr,
                .book = std::getenv("BN_BOOK") != nullptr,
                .bookTour = std::getenv("BN_BOOK_TOUR") != nullptr,
                .justify = std::getenv("BN_BOOK_JUSTIFY"),
                .margin = {},
                .lines = true,
                .sleepAfterUs = {},
                .power = powerMode != nullptr,
                .powerSettings = {}};
  const char* textImage = std::getenv("BN_TEXT");
  const char* bookImage = std::getenv("BN_BOOK");
  const char* controlsImage = std::getenv("BN_CONTROLS");
  const char* bookMargin = std::getenv("BN_BOOK_MARGIN");
  const char* bookLines = std::getenv("BN_BOOK_LINES");
  const char* bookSleep = std::getenv("BN_BOOK_SLEEP_MS");
  // NOLINTEND(concurrency-mt-unsafe)
  if (checks.power) {
    if (!PowerCheckSettings(powerMode, checks.powerSettings)) {
      std::fprintf(
          stderr, "BN_POWER_CHECK must be awake, light or clock, and the variables that go with it must be numbers.\n");
      return 2;
    }
    if (checks.drawings || checks.text || checks.controls || checks.book) {
      std::fprintf(stderr,
                   "BN_POWER_CHECK records the test pattern's refreshes, so it cannot run with BN_DRAWINGS, BN_TEXT, "
                   "BN_CONTROLS or BN_BOOK.\n");
      return 2;
    }
  }
  if (static_cast<int>(checks.storage) + static_cast<int>(checks.books) + static_cast<int>(checks.layout) +
          static_cast<int>(checks.pages) + static_cast<int>(checks.import) + static_cast<int>(checks.drawings) +
          static_cast<int>(checks.text) + static_cast<int>(checks.controls) + static_cast<int>(checks.book) >
      1) {
    std::fprintf(stderr,
                 "BN_STORAGE_CHECK, BN_BOOK_CHECK, BN_LAYOUT_CHECK, BN_PAGES_CHECK, BN_IMPORT_CHECK, BN_DRAWINGS, "
                 "BN_TEXT, BN_CONTROLS and BN_BOOK conflict with each other: set only one of them.\n");
    return 2;
  }
  if (checks.justify != nullptr && std::string_view(checks.justify) != "ragged" &&
      std::string_view(checks.justify) != "book" && std::string_view(checks.justify) != "justified") {
    std::fprintf(stderr, "BN_BOOK_JUSTIFY: %s is not ragged, book or justified\n", checks.justify);
    return 2;
  }
  if (bookMargin != nullptr) {
    std::uint64_t pixels = 0;
    if (!NumberFrom("BN_BOOK_MARGIN", 0, pixels)) {
      std::fprintf(stderr, "BN_BOOK_MARGIN: %s is not a number of pixels\n", bookMargin);
      return 2;
    }
    checks.margin = static_cast<std::uint32_t>(std::min<std::uint64_t>(pixels, UINT32_MAX));
  }
  if (bookLines != nullptr) {
    if (std::string_view(bookLines) != "on" && std::string_view(bookLines) != "off") {
      std::fprintf(stderr, "BN_BOOK_LINES: %s is not on or off\n", bookLines);
      return 2;
    }
    checks.lines = std::string_view(bookLines) == "on";
  }
  if (bookSleep != nullptr) {
    std::uint64_t ms = 0;
    if (!NumberFrom("BN_BOOK_SLEEP_MS", 0, ms) || ms > UINT64_MAX / 1000) {
      std::fprintf(stderr, "BN_BOOK_SLEEP_MS: %s is not a number of milliseconds\n", bookSleep);
      return 2;
    }
    checks.sleepAfterUs = ms * 1000;
  }
  // The hardware layer reads the image, as it reads a device's partition.
  if ((checks.text || checks.controls || checks.book) && bn::hw::SystemFonts().Size() == 0) {
    const char* variable = checks.text ? "BN_TEXT" : (checks.controls ? "BN_CONTROLS" : "BN_BOOK");
    const char* image = checks.text ? textImage : (checks.controls ? controlsImage : bookImage);
    std::fprintf(stderr, "%s: cannot read %s, or it is empty\n", variable, image);
    return 2;
  }

  // Open the window first, so that the application receives the window's
  // buttons. The window shows the same simulated panel that exists without it.
  std::unique_ptr<bn::hw::PanelWindow> window;
  if (withWindow) {
    window = bn::hw::PanelWindow::Open(bn::hw::SystemClock(), bn::hw::SystemSimDisplay(), bn::hw::SystemSimPower(),
                                       bn::hw::SystemInput());
    if (window == nullptr) {
      return 1;
    }
  }
  bn::core::Input& buttons = window != nullptr ? window->Buttons() : bn::hw::SystemInput();
  std::printf("Biblionaut %s (%s)\n", bn::reader::Version(), bn::hw::PortName());
  if (window != nullptr) {
    std::printf("%s", bn::hw::PanelWindow::KeysHelp());
  }
  std::fflush(stdout);

  const Limit limit{.untilClosed = window != nullptr && !runMsGiven,
                    .deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(runMs)};
  // Each sleep ends a run, as it does on a device, and waking begins the
  // next. The desktop keeps what a device would lose in its sleep: the
  // panel's simulation, the scripted presses still to come, the counters.
  bn::core::StartCause cause = bn::hw::WhyStarted();
  while (Run(bn::app::DefaultServices(buttons, cause), checks, window.get(), limit) == Ended::kAsleep) {
    std::printf("Asleep: hold Power to wake the device.\n");
    std::fflush(stdout);
    if (!WaitForPower(buttons, window.get(), limit)) {
      break;
    }
    bn::hw::SystemSimPower().Wake();
    cause = bn::core::StartCause::kDeepSleep;
  }
  return 0;
}
