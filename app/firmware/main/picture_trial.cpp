#include "picture_trial.h"

#include <esp_rom_sys.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

#include "core/input.h"
#include "core/log_line.h"
#ifdef BN_RUNTIME_SIZES
#include "core/slot_file.h"
#include "settings/reader_settings.h"
#include "settings/settings_file.h"
#endif
#include "core/storage.h"
#include "epub/place_file.h"
#ifdef BN_RUNTIME_MIXED
#include "font/mixed_page.h"
#endif
#include "app/app.h"
#include "app/screen_switcher.h"
#include "books/card_paths.h"
#include "books/tour_cache.h"
#include "glyph_trial.h"
#include "hw/platform.h"
#include "reader/book_viewer.h"
#ifdef BN_RUNTIME_SIZES
#include "ui/glyph_panel.h"
#endif

namespace bn::firmware {
namespace {

using core::StorageStatus;
#ifdef BN_RUNTIME_BOOK
#ifdef BN_RUNTIME_MIXED
#ifdef BN_RUNTIME_SIZES
static_assert(reader::kBooksFolder == "/.bn-sizes/books" && reader::kReaderFolder == "/.bn-sizes/.biblionaut");
constexpr const char* kCommand = "BN-SIZES";
#else
static_assert(reader::kBooksFolder == "/.bn-mixed/books" && reader::kReaderFolder == "/.bn-mixed/.biblionaut");
constexpr const char* kCommand = "BN-MIXED";
#endif
constexpr std::size_t kBackAfter = 2;
#else
constexpr const char* kCommand = "BN-RUNTIME";
constexpr std::size_t kBackAfter = 3;
static_assert(reader::kBooksFolder == "/.bn-runtime/books" && reader::kReaderFolder == "/.bn-runtime/.biblionaut");
#endif
constexpr std::size_t kLastPage = 4;
constexpr std::size_t kSavedChapter = 0;
#else
constexpr std::size_t kLastPage = 5;
constexpr std::size_t kSavedChapter = 1;
static_assert(reader::kBooksFolder == "/.bn-pictures/books" && reader::kReaderFolder == "/.bn-pictures/.biblionaut");
#endif
#ifdef BN_RUNTIME_SIZES
// On resume, turn back to the first page that needs two more sizes,
// then forward again to leave the saved passage in place.
constexpr std::size_t kResumePages = 3;
#else
constexpr std::size_t kResumePages = 1;
#endif
constexpr std::string_view kName = "reader.epub";
// NOLINTBEGIN(portability-no-assembler): labels of the embedded EPUB.
extern const std::uint8_t kBook[] asm("reader_epub");
extern const std::uint32_t kBookBytes asm("reader_epub_length");
// NOLINTEND(portability-no-assembler)

std::string PlacePath() {
  return std::string(reader::kPlaceFolder) + "/" + reader::BundleName(reader::BookPath(kName));
}

bool Remove(core::Storage& card, std::string_view path) noexcept {
  const auto status = card.Remove(path);
  return status == StorageStatus::kOk || status == StorageStatus::kNotFound;
}

#ifdef BN_RUNTIME_SIZES
bool ChangeFamily() noexcept { return GlyphTrialCommand() == "BN-RUNS-SD-MENU"; }

// Only the disposable trial folder uses this setting. A resume must
// pick up the previous tour's size and book without rewriting either.
bool PrepareSize(core::Storage& card) noexcept {
  const reader::BodySize requested{GlyphTrialSize(), hw::PanelDensity()};
  reader::SettingsFile file(card);
  if (GlyphTrialResumes()) {
    const auto saved = file.Read(reader::kSettingsPath);
    const bool sans = ChangeFamily() || GlyphTrialCommand().ends_with("-SANS");
    return saved && saved->bodySize == requested && saved->Book() == reader::BookPath(kName) &&
           saved->kind == (sans ? draw::FaceRole::kSans : draw::FaceRole::kSerif);
  }
  const auto made = core::MakeDirectories(card, reader::kReaderFolder);
  if (made != StorageStatus::kOk && made != StorageStatus::kExists) {
    return false;
  }
  reader::ReaderSettings settings;
  if (UsesSizeMenu()) {
    settings.margin = 24;  // Match the desktop menu fixture.
  }
  if (GlyphTrialCommand().ends_with("-SANS")) {
    settings.kind = draw::FaceRole::kSans;
  }
  settings.bodySize = requested;
  return file.Write(reader::kSettingsPath, settings) == core::SlotStatus::kOk;
}

// The desktop menu test records the same six pages, then reopens the last.
// Equal consecutive sizes indicate a page turn rather than a menu change.
constexpr std::array<std::uint16_t, 6> kBodies = {30, 29, 31, 30, 30, 31};
#endif

bool StartBook(core::Storage& card) noexcept {
  if (card.Start() != StorageStatus::kOk) {
    return false;
  }
  const auto path = reader::BookPath(kName);
  if (GlyphTrialResumes()) {
    const std::expected<core::FileInfo, StorageStatus> book = card.Stat(path);
    return book && book->size == kBookBytes && card.Stat(reader::kSettingsPath).has_value() &&
           card.Stat(PlacePath()).has_value();
  }
  const auto made = core::MakeDirectories(card, reader::kBooksFolder);
  if (made != StorageStatus::kOk && made != StorageStatus::kExists) {
    return false;
  }
  const std::expected<core::FileHandle, StorageStatus> opened = card.Open(path, core::OpenMode::kCreate);
  if (!opened) {
    return false;
  }
  const core::FileHandle file = *opened;
  const bool wrote =
      card.WriteAt(file, 0, {kBook, kBookBytes}) == StorageStatus::kOk && card.Sync(file) == StorageStatus::kOk;
  card.Close(file);
  return wrote && Remove(card, reader::kSettingsPath) && Remove(card, PlacePath()) &&
         reader::ClearTourCache(card, "BOOK reader.epub") == StorageStatus::kOk;
}

void Press(const reader::App& app, reader::ScreenSwitcher& switcher, core::Button button) noexcept {
  const auto now = app.Device().clock.NowUs();
  switcher.OnInput({.timeUs = now, .button = button, .kind = core::InputEventKind::kPress});
  switcher.OnInput({.timeUs = now, .button = button, .kind = core::InputEventKind::kRelease});
}

#ifdef BN_RUNTIME_SIZES
// Drive one idle screen at a time. Send adjacent steps together to exercise
// the same coalescing as a reader pressing twice during a refresh.
bool MenuStep(reader::App& app, reader::ScreenSwitcher& switcher) noexcept {
  const auto& book = switcher.Book();
  if (book.Shown() == 0 || book.Shown() >= kBodies.size() || GlyphTrialResumes()) {
    return false;
  }
  const auto from = kBodies[book.Shown() - 1];
  const auto to = kBodies[book.Shown()];
  if (from == to || (book.Size() != from && book.Size() != to)) {
    return false;
  }
  if (!book.TextOpen()) {
    if (book.ShownMenuLabel(book.ShownMenuMark()) != "Text") {
      return false;
    }
    const bool leaving = book.Size() == to;
    app.Stream().SendText(leaving ? "menu trial: return to book" : "menu trial: open Text");
    Press(app, switcher, leaving ? core::Button::kBack : core::Button::kConfirm);
    return true;
  }
  // Switch the real typeface control on the first preview. A failed
  // switch must stop the script instead of repeatedly sending Right.
  if (ChangeFamily() && book.Role() != draw::FaceRole::kSans) {
    static bool asked = false;
    if (asked || book.Shown() != 1 || book.ShownMenuMark() != 0 || book.ShownMenuText(0).label != "Typeface") {
      return false;
    }
    asked = true;
    app.Stream().SendText("menu trial: change family");
    Press(app, switcher, core::Button::kRight);
    return true;
  }
  if (book.ShownMenuMark() == 0) {
    Press(app, switcher, core::Button::kDown);
    return true;
  }
  if (book.ShownMenuText(book.ShownMenuMark()).label != "Size") {
    return false;
  }
  if (book.Size() == to) {
    unsigned sample = 0;
    unsigned labels = 0;
    for (const auto& glyph : book.Glyphs()) {
      using Kind = ui::GlyphPanel::Placed::Kind;
      if (glyph.kind == Kind::kStored) {
        ++sample;
      } else if (glyph.kind == Kind::kGlyph) {
        ++labels;
      }
    }
    if (sample == 0 || labels == 0) {
      return false;
    }
    core::LogLine line;
    line.Text("menu trial: preview ").Number(to).Text(" runtime ").Number(sample).Text(" installed ").Number(labels);
    app.Stream().SendText(line.View());
    Press(app, switcher, core::Button::kBack);
    return true;
  }
  app.Stream().SendText("menu trial: change size");
  for (auto size = from; size != to;) {
    Press(app, switcher, size < to ? core::Button::kRight : core::Button::kLeft);
    size = size < to ? size + 1 : size - 1;
  }
  return true;
}
#endif

}  // namespace

bool PreparePictureTrial() noexcept {
#ifdef BN_RUNTIME_SIZES
  if (GlyphTrialCommand() != kCommand && !UsesDemandSizes()) {
    esp_rom_printf(
        "Use BN-MENU, BN-SIZES, BN-DEMAND, BN-DEMAND-22, BN-DEMAND-38, "
#ifdef BN_BUILTIN_FONTS
        "BN-GLYPHS-SD, BN-GLYPHS-SD-SANS, BN-GLYPHS-RAM-SD, BN-GLYPHS-RAM-SD-SANS, "
        "BN-GLYPHS-RAM-SD-METRIC[-FIFO|-CLOCK|-SIZE][-SANS|-28], "
        "BN-GLYPHS-RAM-SD-METRIC-SIZE[-FIXED|-SPLIT|-WIDE|-BATCH|-KEEP], "
        "BN-GLYPHS-RAM[-SD-METRIC-FIFO]-32 or -38, "
        "BN-GLYPHS-RAM-SD-JOIN, BN-GLYPHS-RAM-SD-JOIN-SANS, "
        "BN-GLYPHS-HOT, BN-GLYPHS-HOT-SANS, BN-GLYPHS-RAM-HOT, BN-GLYPHS-RAM-HOT-SANS, "
        "BN-GLYPHS, BN-GLYPHS-SANS, BN-GLYPHS-RAM, BN-GLYPHS-RAM-SANS, "
        "BN-RUNS, BN-RUNS-SANS, BN-RUNS-SD[-22|-38][-SANS], BN-RUNS-SD-MENU, BN-SCALED, BN-SCALED-SANS, "
#endif
        "or (with a seed) BN-BODY, optionally followed by "
        "RESUME.\n");
    return false;
  }
#elif defined(BN_RUNTIME_BOOK)
  if (GlyphTrialCommand() != kCommand) {
    esp_rom_printf("Runtime trial needs %s, optionally followed by RESUME.\n", kCommand);
    return false;
  }
#else
  if (GlyphTrialCommand() != "BN-IMAGE" && GlyphTrialCommand() != "BN-METRICS") {
    esp_rom_printf("Picture trial needs BN-IMAGE or BN-METRICS, optionally followed by RESUME.\n");
    return false;
  }
#endif
  if (!StartBook(hw::SystemStorage())) {
    esp_rom_printf("Picture trial could not prepare the test book.\n");
    return false;
  }
#ifdef BN_RUNTIME_SIZES
  if (!PrepareSize(hw::SystemStorage())) {
    esp_rom_printf("Picture trial could not prepare the requested size.\n");
    return false;
  }
#endif
  return true;
}

bool PictureTrialFinished(reader::App& app, reader::ScreenSwitcher& switcher) noexcept {
  const auto& book = switcher.Book();
  if (!book.Idle()) {
    return false;
  }
#ifdef BN_RUNTIME_SIZES
  if (UsesSizeMenu() && book.MenuOpen()) {
    if (MenuStep(app, switcher)) {
      return false;
    }
    app.Stream().SendText("picture trial: wrong menu or preview");
    return true;
  }
#endif
  // Each press must show another page. Stop if the book ends too early.
  static std::size_t shown = 0;
  if (!book.HasPage() || book.BookName() != kName || book.Shown() == shown) {
    app.Stream().SendText("picture trial: missing page");
    return true;
  }
  shown = book.Shown();
  const auto first = book.First();
  const auto next = book.Next();
  core::LogLine line;
  line.Text("picture trial: page ")
      .Number(book.Shown())
      .Text(" chapter ")
      .Number(book.Chapter() + 1)
      .Text(" at ")
      .Number(first.block)
      .Text("+")
      .Number(first.into)
      .Text(" next ")
      .Number(next.block)
      .Text("+")
      .Number(next.into)
      .Text(" imports ")
      .Number(book.ChaptersImported());
#ifdef BN_RUNTIME_MIXED
  const auto picture = font_tool::MixedPage::Illustration(switcher.Book().Pictures());
  if (!picture) {
    app.Stream().SendText("picture trial: could not read the illustration");
    return true;
  }
  line.Text(" illustration ").Hex8(*picture);
#endif
#ifdef BN_RUNTIME_SIZES
  const bool changing = UsesSizeMenu() && !GlyphTrialResumes();
  if (changing ? (book.Shown() == 0 || book.Shown() > kBodies.size() || book.Size() != kBodies[book.Shown() - 1])
               : book.Size() != GlyphTrialSize()) {
    app.Stream().SendText("picture trial: wrong size");
    return true;
  }
  if (ChangeFamily() &&
      book.Role() != (changing && book.Shown() == 1 ? draw::FaceRole::kSerif : draw::FaceRole::kSans)) {
    app.Stream().SendText("picture trial: wrong family");
    return true;
  }
  line.Text(" body ").Number(book.Size());
#endif
  app.Stream().SendText(line.View());

  // The idle viewer has finished its delayed progress write. The next
  // boot must open directly on this same line.
  const bool resumed = GlyphTrialResumes() && book.Shown() == 1;
  auto last = GlyphTrialResumes() ? kResumePages : kLastPage;
#ifdef BN_RUNTIME_SIZES
  if (UsesSizeMenu()) {
    last = changing ? kBodies.size() : 1;
  }
#endif
  const bool finished = book.Shown() >= last;
  if (resumed || finished) {
    epub::PlaceFile file(app.Device().storage);
    const auto saved = file.Read(PlacePath());
    const bool match = saved && book.Chapter() == kSavedChapter && first.into != 0 &&
                       saved->chapter == book.Chapter() && saved->block == first.block && saved->into == first.into;
    if (!match || finished) {
      app.Stream().SendText(match ? "picture trial: saved place matches" : "picture trial: wrong place");
      return true;
    }
    app.Stream().SendText("picture trial: resumed place matches");
  }
#ifdef BN_RUNTIME_SIZES
  if (changing) {
    Press(app, switcher, book.Size() == kBodies[book.Shown()] ? core::Button::kDown : core::Button::kConfirm);
    return false;
  }
#endif
  auto button = core::Button::kDown;
#ifdef BN_RUNTIME_BOOK
  if (book.Shown() == (GlyphTrialResumes() ? 1U : kBackAfter)) {
    button = core::Button::kUp;
  }
#endif
  Press(app, switcher, button);
  return false;
}

}  // namespace bn::firmware
