#include "picture_trial.h"

#include <esp_rom_sys.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "core/input.h"
#include "core/log_line.h"
#include "core/storage.h"
#include "epub/place_file.h"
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
static_assert(reader::kBooksFolder == "/.bn-runtime/books" && reader::kReaderFolder == "/.bn-runtime/.biblionaut");
constexpr std::size_t kLastPage = 4;
constexpr std::size_t kSavedChapter = 0;
#else
constexpr std::size_t kLastPage = 5;
constexpr std::size_t kSavedChapter = 1;
static_assert(reader::kBooksFolder == "/.bn-pictures/books" && reader::kReaderFolder == "/.bn-pictures/.biblionaut");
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
#ifdef BN_RUNTIME_BOOK
  if (GlyphTrialCommand() != "BN-RUNTIME") {
    esp_rom_printf("Runtime trial needs BN-RUNTIME, optionally followed by RESUME.\n");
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
  app.Stream().SendText(line.View());

  // The idle viewer has finished its delayed progress write. The next
  // boot must open directly on this same line.
  if (GlyphTrialResumes() || book.Shown() >= kLastPage) {
    epub::PlaceFile file(app.Device().storage);
    const auto saved = file.Read(PlacePath());
    const bool match = saved && book.Chapter() == kSavedChapter && first.into != 0 &&
                       saved->chapter == book.Chapter() && saved->block == first.block && saved->into == first.into;
    app.Stream().SendText(match ? "picture trial: saved place matches" : "picture trial: wrong place");
    return true;
  }
  const auto now = app.Device().clock.NowUs();
  auto button = core::Button::kDown;
#ifdef BN_RUNTIME_BOOK
  if (book.Shown() == 3) {
    button = core::Button::kUp;
  }
#endif
  shell.OnInput({.timeUs = now, .button = button, .kind = core::InputEventKind::kPress});
  shell.OnInput({.timeUs = now, .button = button, .kind = core::InputEventKind::kRelease});
  return false;
}

}  // namespace bn::firmware
