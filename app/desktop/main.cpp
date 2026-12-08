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

#include "core/heap.h"
#include "desktop/panel_window.h"
#include "desktop/sim_display.h"
#include "desktop/sim_power.h"
#include "hw/platform.h"
#include "reader/app.h"
#include "reader/drawing_viewer.h"

namespace {

void OnHeapFailure(const bn::core::HeapFailure& failure) noexcept {
  std::fprintf(stderr, "heap allocation failed: %zu bytes, alignment %zu%s\n", failure.size, failure.alignment,
               failure.fatal ? " (fatal)" : "");
}

void PrintUsage(const char* program) {
  std::fprintf(stderr,
               "usage: %s [--run-ms N] [--window]\n"
               "  --run-ms N   keep running for N milliseconds (default: start and exit;\n"
               "               with --window, until the window is closed)\n"
               "  --window     show the panel in a window, and take the buttons from the\n"
               "               keyboard as well as from BN_INPUT (a build configured with\n"
               "               -DBN_DESKTOP_WINDOW=ON)\n"
               "Set BN_SERIAL_OUT to a file name to capture the diagnostic stream.\n"
               "Set BN_TURN_PAUSE_MS to how long the loop waits before each turn, in\n"
               "milliseconds (10): 0 has the turns come one after another.\n"
               "Set BN_PLANE_CHECK to have the panel's planes read back and checked\n"
               "whenever it comes to rest.\n"
               "Set BN_STORAGE to a folder to stand for the SD card, and BN_STORAGE_CHECK\n"
               "to have it put through its paces at start and at each (scripted) press\n"
               "of Power.\n"
               "Set BN_BOOK_CHECK instead to have every EPUB in that folder's books folder\n"
               "read from end to end, at the same moments; and BN_BOOK_CHECK_BRIEF with it\n"
               "to have each only opened, and none read through.\n"
               "Set BN_LAYOUT_CHECK instead to have the layout code timed, and the text in\n"
               "that folder's layout folder set in lines, at the same moments.\n"
               "Set BN_PAGES_CHECK instead to have the chapters of the bundles in that\n"
               "folder's pages folder set in pages and timed, at the same moments.\n"
               "Set BN_IMPORT_CHECK instead to have every EPUB in that folder's books folder\n"
               "made a bundle and every chapter of it imported, at the same moments: the\n"
               "bundles go in the folder's imported folder, or in the one that\n"
               "BN_IMPORT_CHECK_FOLDER names (/pages).\n"
               "Set BN_DRAWINGS instead to have the SVG, PNG, JPEG and GIF files in that\n"
               "folder's drawings folder shown in place of the test pattern, Down and Up\n"
               "going from one to the next; and BN_DRAWING_TOUR as well to have it go\n"
               "round them twice by itself.\n"
               "Set BN_TEXT to a fonts image (made by bn-font) instead to have the text of\n"
               "that folder's layout/paragraphs.txt set in its faces a page at a time:\n"
               "Right and Left turn the page, Confirm changes the size and Back the face;\n"
               "and BN_TEXT_TOUR as well to have it go through two pages in each face at\n"
               "each size by itself.\n"
               "Set BN_BOOK to a fonts image instead to have the books in the bundles of\n"
               "that folder's pages folder (made by bn-bundle) shown a page at a time:\n"
               "Down and Up turn the page, Right and Left go to the chapter after and the\n"
               "one before, Confirm changes the size and, held, the face, and Back goes to\n"
               "the next book and, held, justifies lines the next way; BN_BOOK_TOUR as well\n"
               "to have it go through some pages of each book by itself; BN_BOOK_JUSTIFY\n"
               "as ragged, book or justified for how it justifies lines to begin with (as\n"
               "the book says, for book; ragged unless it is set); and BN_BOOK_MARGIN as\n"
               "the pixels it leaves round the text (8; a quarter of the panel's narrower\n"
               "side at the most, 120).\n"
               "Set BN_POWER_CHECK to awake, light or clock to have a record kept in that\n"
               "folder of what is done with the battery (BN_BATTERY_MV, and BN_ON_BATTERY).\n"
               "BN_POWER_CHECK_LINE_MS is how often it writes a line (60000),\n"
               "BN_POWER_CHECK_AWAKE_MS how long it holds the device awake at the start\n"
               "(60000), and BN_POWER_CHECK_STOP_MV the voltage it switches off under (3400).\n",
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

// Reads the settings that BN_POWER_CHECK and its companion variables ask
// for. Returns false if one of them cannot be parsed.
bool PowerCheckSettings(const char* mode, bn::reader::PowerCheck::Settings& settings) {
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
  if (!NumberFrom("BN_POWER_CHECK_LINE_MS", 60'000, lineMs) || lineMs == 0 ||
      !NumberFrom("BN_POWER_CHECK_AWAKE_MS", 60'000, awakeMs) || !NumberFrom("BN_POWER_CHECK_STOP_MV", 3400, stopMv) ||
      stopMv > 10'000) {
    return false;
  }
  settings.lineUs = lineMs * 1000;
  settings.awakeAtStartUs = awakeMs * 1000;
  settings.stopMillivolts = static_cast<std::uint32_t>(stopMv);
  return true;
}

// The services for one run: `services` with different buttons and a
// different start cause.
bn::reader::Services ForRun(const bn::reader::Services& services, bn::core::Input& input,
                            bn::core::StartCause startCause) {
  return bn::reader::Services{.clock = services.clock,
                              .traceSync = services.traceSync,
                              .serial = services.serial,
                              .memory = services.memory,
                              .crash = services.crash,
                              .display = services.display,
                              .input = input,
                              .storage = services.storage,
                              .fonts = services.fonts,
                              .power = services.power,
                              .startCause = startCause,
                              .heapPsramBytes = services.heapPsramBytes};
}

// What the environment asks for in every run.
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
  // The card's books shown in the faces of the fonts image that BN_BOOK
  // names, and whether the viewer pages through them on its own.
  bool book = false;
  bool bookTour = false;
  const char* justify = nullptr;        // How the book viewer justifies lines at first, or null.
  std::optional<std::uint32_t> margin;  // The pixels it leaves around the text, if not the reader's.
  // The power check, which records what the battery is used for, and its
  // settings.
  bool power = false;
  bn::reader::PowerCheck::Settings powerSettings;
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
    app.CheckStorage();
  }
  if (checks.books) {
    app.CheckBooks(checks.booksBrief);
  }
  if (checks.layout) {
    app.CheckLayout();
  }
  if (checks.pages) {
    app.CheckPages();
  }
  if (checks.import) {
    app.CheckImport(checks.importFolder);
  }
  if (checks.drawings) {
    app.ViewDrawings(bn::reader::DrawingViewer::kFolder, checks.drawingTour);
  }
  if (checks.text) {
    app.ViewText(checks.textTour);
  }
  if (checks.book) {
    // main() checked the name before the run.
    static_cast<void>(app.ViewBook(checks.bookTour, checks.justify != nullptr ? checks.justify : "", checks.margin));
  }
  if (checks.power) {
    app.CheckPower(checks.powerSettings);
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
// pressed, ignoring every other button. Returns false if the time runs out,
// or the window is closed, first.
bool WaitForPower(bn::core::Input& input, bn::hw::PanelWindow* window, const Limit& limit) {
  while (!limit.Over()) {
    if (window != nullptr && !window->Pump()) {
      return false;
    }
    bn::core::InputEvent event{};
    while (input.Next(event)) {
      if (event.kind == bn::core::InputEventKind::kPress && event.button == bn::core::Button::kPower) {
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
                .book = std::getenv("BN_BOOK") != nullptr,
                .bookTour = std::getenv("BN_BOOK_TOUR") != nullptr,
                .justify = std::getenv("BN_BOOK_JUSTIFY"),
                .margin = {},
                .power = powerMode != nullptr,
                .powerSettings = {}};
  const char* textImage = std::getenv("BN_TEXT");
  const char* bookImage = std::getenv("BN_BOOK");
  const char* bookMargin = std::getenv("BN_BOOK_MARGIN");
  // NOLINTEND(concurrency-mt-unsafe)
  if (checks.power) {
    if (!PowerCheckSettings(powerMode, checks.powerSettings)) {
      std::fprintf(stderr, "BN_POWER_CHECK must be awake, light or clock, and the numbers that go with it numbers.\n");
      return 2;
    }
    if (checks.drawings || checks.text || checks.book) {
      std::fprintf(stderr,
                   "BN_POWER_CHECK records the test pattern's refreshes: not with BN_DRAWINGS, BN_TEXT or BN_BOOK.\n");
      return 2;
    }
  }
  if (static_cast<int>(checks.storage) + static_cast<int>(checks.books) + static_cast<int>(checks.layout) +
          static_cast<int>(checks.pages) + static_cast<int>(checks.import) + static_cast<int>(checks.drawings) +
          static_cast<int>(checks.text) + static_cast<int>(checks.book) >
      1) {
    std::fprintf(stderr,
                 "BN_STORAGE_CHECK, BN_BOOK_CHECK, BN_LAYOUT_CHECK, BN_PAGES_CHECK, BN_IMPORT_CHECK, BN_DRAWINGS, "
                 "BN_TEXT and BN_BOOK would get in each other's way: set one of them.\n");
    return 2;
  }
  if (checks.justify != nullptr && std::string_view(checks.justify) != "ragged" &&
      std::string_view(checks.justify) != "book" && std::string_view(checks.justify) != "justified") {
    std::fprintf(stderr, "BN_BOOK_JUSTIFY: %s is none of ragged, book and justified\n", checks.justify);
    return 2;
  }
  if (bookMargin != nullptr) {
    std::uint64_t pixels = 0;
    if (!NumberFrom("BN_BOOK_MARGIN", 0, pixels)) {
      std::fprintf(stderr, "BN_BOOK_MARGIN: %s is no number of pixels\n", bookMargin);
      return 2;
    }
    checks.margin = static_cast<std::uint32_t>(std::min<std::uint64_t>(pixels, UINT32_MAX));
  }
  // The hardware layer reads the image, as it reads a device's partition.
  if ((checks.text || checks.book) && bn::hw::SystemFonts().Size() == 0) {
    std::fprintf(stderr, "%s: cannot read %s, or there is nothing in it\n", checks.text ? "BN_TEXT" : "BN_BOOK",
                 checks.text ? textImage : bookImage);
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
  const bn::reader::Services defaults = bn::reader::DefaultServices();
  bn::core::Input& buttons = window != nullptr ? window->Buttons() : defaults.input;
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
  bn::core::StartCause cause = defaults.startCause;
  while (Run(ForRun(defaults, buttons, cause), checks, window.get(), limit) == Ended::kAsleep) {
    std::printf("Asleep: Power wakes it.\n");
    std::fflush(stdout);
    if (!WaitForPower(buttons, window.get(), limit)) {
      break;
    }
    bn::hw::SystemSimPower().Wake();
    cause = bn::core::StartCause::kDeepSleep;
  }
  return 0;
}
