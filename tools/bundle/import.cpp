#include "import.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "chapter.h"
#include "core/block_file.h"
#include "core/inflate.h"
#include "core/storage.h"
#include "draw/picture_size.h"
#include "epub/book_files.h"
#include "epub/bundle.h"
#include "epub/chapter_import.h"
#include "epub/css.h"
#include "epub/css_rules.h"
#include "epub/document_sheets.h"
#include "epub/memory_budget.h"
#include "epub/package.h"
#include "epub/xml.h"
#include "epub/zip.h"
#include "support/device_budget.h"
#include "support/one_file.h"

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

// The memory that the parser, the table of a book's rules and the package
// reader receive: the budget of the device that BN_DEVICE names. Without
// BN_DEVICE, the first two receive what the X4 provides them, and the
// package reader receives as much as any book could need, as `bn-bundle
// make` provides it, so that the pictures' numbers match the ones that the
// bundle was built with.
constexpr std::size_t kPackageBytes = 1024UL * 1024UL;
constexpr epub::MemoryBudget kWithoutDevice{.packageBytes = kPackageBytes,
                                            .xmlBytes = epub::kBudgetWithoutPsram.xmlBytes,
                                            .rulesBytes = epub::kBudgetWithoutPsram.rulesBytes};

// A reason as one word: "not-XML".
std::string ReasonWord(std::uint8_t reason) {
  std::string word = epub::ImportReasonName(static_cast<epub::ImportReason>(reason));
  std::replace(word.begin(), word.end(), ' ', '-');
  return word;
}

// A chapter's state as one word, its name with hyphens for spaces:
// "cut-short".
std::string StateWord(ChapterState state) {
  std::string word = epub::ChapterStateName(state);
  std::replace(word.begin(), word.end(), ' ', '-');
  return word;
}

}  // namespace

int ImportChapters(const std::string& bookPath, const std::string& bundlePath, const std::string& which,
                   std::size_t rulesBytes) {
  // The book, opened as the firmware opens it: the ZIP file twice, once for
  // its directory and once for its entries.
  OneFile book(bookPath);
  alignas(4) static std::array<std::uint8_t, 4096> directoryBuffer{};
  alignas(4) static std::array<std::uint8_t, 4096> entryBuffer{};
  core::BlockFile directory(directoryBuffer);
  core::BlockFile entries(entryBuffer);
  if (book.Start() != StorageStatus::kOk ||
      directory.Open(book, "/book", core::OpenMode::kRead) != StorageStatus::kOk ||
      entries.Open(book, "/book", core::OpenMode::kRead) != StorageStatus::kOk) {
    std::fprintf(stderr, "error: cannot read %s\n", bookPath.c_str());
    return 1;
  }
  epub::ZipArchive archive;
  if (const epub::ZipStatus status = archive.Open(directory); status != epub::ZipStatus::kOk) {
    std::fprintf(stderr, "error: %s: %s\n", bookPath.c_str(), epub::ZipStatusName(status));
    return 1;
  }
  std::vector<std::uint8_t> window(core::Inflater::kWindowBytes);
  epub::ZipEntryReader reader(window);
  epub::ZipBookFiles files(archive, entries, reader);

  // The code that finds a document's sheets, and the table that they go
  // into.
  const epub::MemoryBudget budget = DeviceBudget().value_or(kWithoutDevice);
  std::vector<std::uint8_t> xmlMemory(budget.xmlBytes);
  epub::XmlParser xml(xmlMemory);

  // The book's package, which maps a file to one of the book's pictures.
  // The tool reads it with a separate parser, so that the memory that the
  // import's parser reports as used is the import's alone.
  std::vector<std::uint8_t> packageMemory(budget.packageBytes);
  std::vector<std::uint8_t> lentMemory(DeviceLentPackageBytes());
  epub::Package package(packageMemory, lentMemory);
  std::vector<std::uint8_t> packageXmlMemory(budget.xmlBytes);
  epub::XmlParser packageXml(packageXmlMemory);
  if (const epub::PackageStatus status = package.Read(archive, entries, reader, packageXml);
      status != epub::PackageStatus::kOk) {
    std::fprintf(stderr, "error: %s: %s\n", bookPath.c_str(), epub::PackageStatusName(status));
    return 1;
  }
  // Which chapter a link leads to, and which picture a file is, copied out of
  // the package as the firmware copies them.
  std::vector<std::uint8_t> pathMemory(epub::BookPaths::BytesFor(package));
  epub::BookPaths paths;
  if (!paths.Take(package, pathMemory)) {
    std::fprintf(stderr, "error: %s: no memory to keep its paths\n", bookPath.c_str());
    return 1;
  }
  package.ForgetFiles();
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
    epub::BundleFile spine;
    if (const BundleStatus status = bundle.ReadSpine(number, spine); status != BundleStatus::kOk) {
      std::fprintf(stderr, "error: %s: %s\n", bundlePath.c_str(), epub::BundleStatusName(status));
      return 1;
    }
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

  // The memory that the import was given to work in, and how much it used
  // of the two regions whose use depends on the book.
  const std::size_t buffers = directoryBuffer.size() + entryBuffer.size() + bundleBuffer.size();
  const std::size_t finder = names.size() + style.size();
  std::printf(
      "memory work=%zu parser=%zu parser_used=%zu rules=%zu rules_used=%zu window=%zu buffers=%zu sheets=%zu "
      "page=%zu all=%zu\n",
      work.size(), xmlMemory.size(), mostParser, rulesMemory.size(), mostRules, window.size(), buffers, finder,
      page.size(),
      work.size() + xmlMemory.size() + rulesMemory.size() + window.size() + buffers + finder + page.size());
  return 0;
}

}  // namespace bn::tools
