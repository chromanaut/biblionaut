#include "import.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <string>
#include <vector>

#include "core/block_file.h"
#include "core/storage.h"
#include "draw/picture_size.h"
#include "epub/book_files.h"
#include "epub/bundle.h"
#include "epub/chapter_import.h"
#include "epub/css.h"
#include "epub/css_rules.h"
#include "epub/document_sheets.h"
#include "epub/memory_budget.h"
#include "epub/xml.h"
#include "support/device_budget.h"
#include "support/one_file.h"
#include "support/open_zip.h"
#include "support/text.h"

// bn-bundle import: imports a book's chapters into segments of its bundle,
// with the code that the firmware imports with.

namespace bn::tools {

namespace {

using core::StorageStatus;
using epub::BundleChapter;
using epub::BundleStatus;
using epub::ChapterImporter;
using epub::ChapterState;
using epub::ImportStatus;

// A reason as one word: "not-XML".
std::string ReasonWord(std::uint8_t reason) {
  std::string word = epub::ImportReasonName(static_cast<epub::ImportReason>(reason));
  std::ranges::replace(word, ' ', '-');
  return word;
}

// A chapter's state as one word, its name with hyphens for spaces:
// "cut-short".
std::string StateWord(ChapterState state) {
  std::string word = epub::ChapterStateName(state);
  std::ranges::replace(word, ' ', '-');
  return word;
}

}  // namespace

int ImportChapters(const std::string& bookPath, const std::string& bundlePath, const std::string& which,
                   std::size_t rulesBytes) {
  OpenZip book(bookPath);
  if (!book.Open()) {
    return 1;
  }
  epub::ZipBookFiles files(book.archive, book.entries, book.reader);

  // The code that finds a document's sheets, and the table that they go
  // into, in the memory that the device that BN_DEVICE names provides, or the
  // X4.
  const epub::MemoryBudget budget = DeviceBudget().value_or(epub::kBudgetWithoutPsram);
  std::vector<std::uint8_t> xmlMemory(budget.xmlBytes);
  epub::XmlParser xml(xmlMemory);

  std::vector<std::uint8_t> rulesMemory(rulesBytes != 0 ? rulesBytes : budget.rulesBytes);
  epub::CssRules rules(rulesMemory);
  epub::CssReader css;
  std::vector<char> names(epub::DocumentSheets::kNamesBytes);
  std::vector<std::uint8_t> style(epub::DocumentSheets::kStyleBytes);
  epub::DocumentSheets sheets(files, xml, css, rules, names, style);
  sheets.BeginBook();

  // The bundle, which the import adds to.
  OneNewFile changed(bundlePath);
  alignas(4) static std::array<std::uint8_t, 4096> bundleBuffer{};
  alignas(4) static std::array<std::uint8_t, 4096> page{};
  core::BlockFile file(bundleBuffer);
  epub::Bundle bundle(page);
  if (changed.Start() != StorageStatus::kOk ||
      file.Open(changed, "/bundle", core::OpenMode::kUpdate) != StorageStatus::kOk) {
    std::fprintf(stderr, "error: cannot change %s\n", bundlePath.c_str());
    return 1;
  }
  if (const BundleStatus status = bundle.Open(file); status != BundleStatus::kOk) {
    std::fprintf(stderr, "error: %s: %s\n", bundlePath.c_str(), epub::BundleStatusName(status));
    return 1;
  }

  // Which chapter a link leads to, and which picture a file is.
  std::vector<std::uint8_t> pathTable(bundle.Table(epub::BundleTable::kPaths).bytes);
  epub::BookPaths paths;
  if (bundle.Check(epub::BundleTable::kPaths) != BundleStatus::kOk ||
      bundle.ReadTable(epub::BundleTable::kPaths, 0, pathTable) != BundleStatus::kOk ||
      !paths.Use(bundle.Book().documents, bundle.Book().pictures, pathTable)) {
    std::fprintf(stderr, "error: %s: cannot read a table\n", bundlePath.c_str());
    return 1;
  }

  const std::size_t documents = bundle.Book().documents;
  std::size_t first = 0;
  std::size_t last = documents;
  if (which != "all") {
    char* end = nullptr;
    const unsigned long long number = std::strtoull(which.c_str(), &end, 10);
    if (which.empty() || end == nullptr || *end != '\0' || number >= documents) {
      std::fprintf(stderr, "error: the bundle has no chapter %s\n", which.c_str());
      return 1;
    }
    first = static_cast<std::size_t>(number);
    last = first + 1;
  }

  // The book's own language: the third of the bundle's strings. Each string
  // is a length in two bytes followed by its bytes.
  std::vector<std::uint8_t> strings(bundle.Table(epub::BundleTable::kStrings).bytes);
  if (bundle.ReadTable(epub::BundleTable::kStrings, 0, strings) != BundleStatus::kOk) {
    std::fprintf(stderr, "error: %s: cannot read a table\n", bundlePath.c_str());
    return 1;
  }
  std::string language;
  std::size_t at = 0;
  for (std::size_t i = 0; i < 3 && at + 2 <= strings.size(); ++i) {
    const std::size_t length = strings[at] | (static_cast<std::size_t>(strings[at + 1]) << 8U);
    at += 2;
    if (i == 2 && at + length <= strings.size()) {
      language.assign(strings.begin() + static_cast<std::ptrdiff_t>(at),
                      strings.begin() + static_cast<std::ptrdiff_t>(at + length));
    }
    at += length;
  }

  // Which of the book's pictures a file is, with each picture opened where
  // the bundle records it, and the sizer, which reads a picture's size with
  // draw's picture readers.
  epub::BundlePictures pictures(paths, bundle, files);
  static draw::PictureSizes sizer;

  alignas(4) static std::array<std::uint8_t, ChapterImporter::kWorkBytes> work{};
  alignas(4) static std::array<std::uint8_t, epub::kCharacterSetBytes> characters{};
  ChapterImporter importer(rules, work, characters);
  std::size_t mostParser = 0;
  std::size_t mostRules = 0;
  for (std::size_t number = first; number < last; ++number) {
    const std::expected<epub::BundleFile, BundleStatus> read = bundle.ReadSpine(number);
    if (!read) {
      std::fprintf(stderr, "error: %s: %s\n", bundlePath.c_str(), epub::BundleStatusName(read.error()));
      return 1;
    }
    const epub::BundleFile& spine = *read;
    BundleChapter record;
    std::size_t steps = 0;
    std::string path = "-";
    if (!epub::ChapterWithoutDocument(spine, record)) {
      epub::ZipChapterDocument document(files, spine.entry);
      ImportStatus status =
          importer.Begin(document, sheets, xml, file, bundle.DataEnd(), language, &pictures, &sizer, &paths);
      while (status == ImportStatus::kOk && importer.Step()) {
        ++steps;
      }
      status = importer.Status();
      if (status != ImportStatus::kOk) {
        std::fprintf(stderr, "error: chapter %zu: %s\n", number, epub::ImportStatusName(status));
        return 1;
      }
      record = importer.Chapter();
      path = Printable(importer.Path());
      mostParser = std::max(mostParser, xml.Memory().HighWater());
      mostRules = std::max(mostRules, rules.Bytes());
    }
    if (const BundleStatus status = bundle.Commit(number, record); status != BundleStatus::kOk) {
      std::fprintf(stderr, "error: chapter %zu: %s\n", number, epub::BundleStatusName(status));
      return 1;
    }
    const bool imported = record.state == ChapterState::kWhole || record.state == ChapterState::kCutShort;
    std::printf(
        "chapter %zu %s reason=%s blocks=%u characters=%u bytes=%u left_out=%u dropped=%u entities_left_out=%u "
        "held_left_out=%u too_deep=%u cascade_too_deep=%u languages=%zu pictures=%u pictures_unknown=%u "
        "pictures_alone=%u pictures_sized=%u links=%u links_to_notes=%u links_outside=%u rules_chosen=%u "
        "rules_left_out=%u steps=%zu path=%s\n",
        number, StateWord(record.state).c_str(), ReasonWord(record.reason).c_str(),
        static_cast<unsigned>(record.blocks), static_cast<unsigned>(record.characters),
        static_cast<unsigned>(record.segmentBytes), static_cast<unsigned>(record.leftOut),
        static_cast<unsigned>(imported ? importer.Dropped() : 0),
        static_cast<unsigned>(imported ? importer.LeftOut(epub::ImportLeftOut::kEntity) : 0),
        static_cast<unsigned>(imported ? importer.LeftOut(epub::ImportLeftOut::kHeld) : 0),
        static_cast<unsigned>(imported ? importer.Blocks().Styles().LeftOut(epub::StyleLeftOut::kTooDeep) : 0),
        static_cast<unsigned>(imported ? importer.CascadeTooDeep() : 0),
        imported ? importer.Blocks().Styles().Languages() : 0,
        static_cast<unsigned>(imported ? importer.PicturesWritten() : 0),
        static_cast<unsigned>(imported ? importer.PicturesUnknown() : 0),
        static_cast<unsigned>(imported ? importer.PicturesAlone() : 0),
        static_cast<unsigned>(imported ? importer.PicturesSized() : 0),
        static_cast<unsigned>(imported ? importer.LinksWritten() : 0),
        static_cast<unsigned>(imported ? importer.LinksToNotes() : 0),
        static_cast<unsigned>(imported ? importer.LinksOutside() : 0),
        static_cast<unsigned>(imported && importer.ChoseRules() ? 1 : 0),
        static_cast<unsigned>(imported ? importer.RulesLeftOut() : 0), steps, path.c_str());
  }

  // An empty table of rules uses a few bytes too, which are all that a book
  // uses if none of its spine is a document.
  mostRules = std::max(mostRules, rules.Bytes());

  // The memory that the import was given to work in, and how much it used
  // of the two regions whose use depends on the book.
  const std::size_t buffers = book.directoryBuffer.size() + book.entryBuffer.size() + bundleBuffer.size();
  const std::size_t finder = names.size() + style.size();
  std::printf(
      "memory work=%zu parser=%zu parser_used=%zu rules=%zu rules_used=%zu window=%zu buffers=%zu sheets=%zu "
      "page=%zu all=%zu\n",
      work.size(), xmlMemory.size(), mostParser, rulesMemory.size(), mostRules, book.window.size(), buffers, finder,
      page.size(),
      work.size() + xmlMemory.size() + rulesMemory.size() + book.window.size() + buffers + finder + page.size());
  return 0;
}

}  // namespace bn::tools
