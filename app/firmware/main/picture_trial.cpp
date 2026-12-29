#include "picture_trial.h"

#include <esp_rom_sys.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "core/input.h"
#include "core/log_line.h"
#ifdef BN_RUNTIME_SIZES
#include "core/slot_file.h"
#include "reader/reader_settings.h"
#include "reader/settings_file.h"
#endif
#include "core/storage.h"
#include "epub/place_file.h"
#ifdef BN_RUNTIME_MIXED
#include "font/mixed_page.h"
#endif
#include "glyph_trial.h"
#include "hw/platform.h"
#include "reader/app.h"
#include "reader/book_viewer.h"
#include "reader/card_paths.h"
#include "reader/shell.h"
#include "reader/tour_cache.h"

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
// Only the disposable trial folder uses this setting. A resume must
// pick up the previous tour's size and book without rewriting either.
bool PrepareSize(core::Storage& card) noexcept {
  reader::SettingsFile file(card);
  if (GlyphTrialResumes()) {
    const auto saved = file.Read(reader::kSettingsPath);
    return saved && saved->sizeStep == GlyphTrialSize().step && saved->Book() == reader::BookPath(kName);
  }
  const auto made = core::MakeDirectories(card, reader::kReaderFolder);
  if (made != StorageStatus::kOk && made != StorageStatus::kExists) {
    return false;
  }
  reader::ReaderSettings settings;
  settings.sizeStep = GlyphTrialSize().step;
  return file.Write(reader::kSettingsPath, settings) == core::SlotStatus::kOk;
}
#endif

bool StartBook(core::Storage& card) noexcept {
  if (card.Start() != StorageStatus::kOk) {
    return false;
  }
  const auto path = reader::BookPath(kName);
  if (GlyphTrialResumes()) {
    core::FileInfo info;
    return card.Stat(path, info) == StorageStatus::kOk && info.size == kBookBytes &&
           card.Stat(reader::kSettingsPath, info) == StorageStatus::kOk &&
           card.Stat(PlacePath(), info) == StorageStatus::kOk;
  }
  const auto made = core::MakeDirectories(card, reader::kBooksFolder);
  if (made != StorageStatus::kOk && made != StorageStatus::kExists) {
    return false;
  }
  core::FileHandle file = core::kNoFile;
  if (card.Open(path, core::OpenMode::kCreate, file) != StorageStatus::kOk) {
    return false;
  }
  const bool wrote =
      card.WriteAt(file, 0, {kBook, kBookBytes}) == StorageStatus::kOk && card.Sync(file) == StorageStatus::kOk;
  card.Close(file);
  return wrote && Remove(card, reader::kSettingsPath) && Remove(card, PlacePath()) &&
         reader::ClearTourCache(card, "BOOK reader.epub") == StorageStatus::kOk;
}

}  // namespace

bool PreparePictureTrial() noexcept {
#ifdef BN_RUNTIME_SIZES
  if (GlyphTrialCommand() != kCommand && !UsesDemandSizes()) {
    esp_rom_printf(
        "Use BN-SIZES, BN-DEMAND, BN-DEMAND-22, BN-DEMAND-38 or (with a seed) BN-BODY, optionally followed by "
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

bool PictureTrialFinished(reader::App& app, reader::Shell& shell) noexcept {
  const auto& book = shell.Book();
  if (!book.Idle()) {
    return false;
  }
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
  const auto picture = font_tool::MixedPage::Illustration(shell.Book().Pictures());
  if (!picture) {
    app.Stream().SendText("picture trial: could not read the illustration");
    return true;
  }
  line.Text(" illustration ").Hex8(*picture);
#endif
#ifdef BN_RUNTIME_SIZES
  if (book.Size() != GlyphTrialSize().pixels) {
    app.Stream().SendText("picture trial: wrong size");
    return true;
  }
  line.Text(" body ").Number(book.Size());
#endif
  app.Stream().SendText(line.View());

  // The idle viewer has finished its delayed progress write. The next
  // boot must open directly on this same line.
  const bool resumed = GlyphTrialResumes() && book.Shown() == 1;
  const bool finished = book.Shown() >= (GlyphTrialResumes() ? kResumePages : kLastPage);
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
  const auto now = app.Device().clock.NowUs();
  auto button = core::Button::kDown;
#ifdef BN_RUNTIME_BOOK
  if (book.Shown() == (GlyphTrialResumes() ? 1U : kBackAfter)) {
    button = core::Button::kUp;
  }
#endif
  shell.OnInput({.timeUs = now, .button = button, .kind = core::InputEventKind::kPress});
  shell.OnInput({.timeUs = now, .button = button, .kind = core::InputEventKind::kRelease});
  return false;
}

}  // namespace bn::firmware
