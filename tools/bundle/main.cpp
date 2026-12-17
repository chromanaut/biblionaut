// bn-bundle: builds a book's bundle, the file that the firmware imports a
// book into, with the code that the firmware builds it with. It prints what
// a bundle holds, and what the import check reports about one
// (checks/import_check.h). It prints a chapter of a bundle as text, writes
// a chapter from that text, and finds a place in a chapter (chapter.h). It
// also prints which characters a book's chapters use, for bn-font
// (characters.h).

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "chapter.h"
#include "characters.h"
#include "core/block_file.h"
#include "core/checksum.h"
#include "core/inflate.h"
#include "core/storage.h"
#include "epub/book_bundle.h"
#include "epub/bundle.h"
#include "epub/chapter_import.h"
#include "epub/css_rules.h"
#include "epub/memory_budget.h"
#include "epub/package.h"
#include "epub/xml.h"
#include "epub/zip.h"
#include "import.h"
#include "reader/card_paths.h"
#include "support/device_budget.h"
#include "support/one_file.h"

namespace {

using bn::core::StorageStatus;
using bn::epub::BookBundleStatus;
using bn::epub::Bundle;
using bn::epub::BundleBook;
using bn::epub::BundleChapter;
using bn::epub::BundleFile;
using bn::epub::BundleStatus;
using bn::epub::BundleTable;
using bn::epub::PackageStatus;
using bn::epub::ZipStatus;
using bn::tools::Printable;

// The memory that the package reader and the XML parser receive: the budget
// of the device that BN_DEVICE names, so that the tool does not build a
// bundle of a book that the device cannot open. Without BN_DEVICE, the
// package reader receives more than any book needs for its manifest and its
// spine, and the parser receives what the X4 provides it.
constexpr bn::epub::MemoryBudget kWithoutDevice{.packageBytes = 1024UL * 1024UL,
                                                .xmlBytes = bn::epub::kBudgetWithoutPsram.xmlBytes,
                                                .rulesBytes = bn::epub::kBudgetWithoutPsram.rulesBytes};

// The versions of the importer's rules that a bundle built here records as
// the ones it was built under.
constexpr std::uint16_t kTextRules = bn::epub::kImportTextRules;
constexpr std::uint16_t kImporter = bn::epub::kImportVersion;

void PrintUsage(const char* program) {
  std::fprintf(stderr,
               "usage: %s make BOOK BUNDLE [--written SECONDS]\n"
               "       %s import BOOK BUNDLE NUMBER|all [--rules BYTES]\n"
               "       %s info BUNDLE\n"
               "       %s figures BUNDLE [--fonts IMAGE]\n"
               "       %s characters BUNDLE... [--fonts IMAGE]\n"
               "       %s chapter BUNDLE NUMBER\n"
               "       %s write-chapter BUNDLE NUMBER TEXT\n"
               "       %s find BUNDLE NUMBER block|characters|source|id VALUE\n"
               "       %s card-path PATH\n"
               "\n"
               "make reads the EPUB BOOK the way the firmware does and writes its bundle to\n"
               "BUNDLE: the book's strings, its spine, its pictures and its table of contents,\n"
               "with no chapter imported. It prints the numbers of documents, pictures and\n"
               "entries of the table of contents that it wrote, how many of the pictures are in\n"
               "the EPUB, how many passes through the EPUB's directory it made to find them, the\n"
               "bits that record what was amiss with the book, and the bundle's size in bytes.\n"
               "\n"
               "  --written SECONDS   the time to record as when the EPUB was last written, in\n"
               "                      place of the file's own time\n"
               "\n"
               "import reads the chapter NUMBER of the EPUB BOOK, from 0, or every chapter, the\n"
               "way the firmware does, writes each into BUNDLE, which make built from the book,\n"
               "and commits it. It prints a line for each chapter: how its import ended (whole,\n"
               "cut-short, refused, no-document) and why, its blocks and characters, the bytes\n"
               "of its segment, how many things the importer left out of it and of which kinds,\n"
               "how many of its blocks begin with a drop cap, how many languages it names, its\n"
               "pictures and links, whether the importer kept only the rules that it can use,\n"
               "because the table of rules has no room for all of the book's, how many of those\n"
               "had no room either, how many steps the import took, and the document's path.\n"
               "Then it prints a line with the memory that the import received, part by part,\n"
               "and the most that the import used of the parser's memory and of the table of\n"
               "rules.\n"
               "\n"
               "  --rules BYTES       the size of the table of rules, in place of the device's\n"
               "\n"
               "info reads a bundle and prints what it holds:\n"
               "\n"
               "  format, text rules, importer, made by\n"
               "                      the versions that the bundle was built under, and what\n"
               "                      built it\n"
               "  epub                the EPUB it was built from: its size, when it was last\n"
               "                      written, and the checksum of its ZIP directory\n"
               "  package             the checksum of its package, as bn-epub info prints it\n"
               "  amiss               what the bundle records as wrong with the book, or -\n"
               "  title, author, language, identifier\n"
               "                      as the book states them, or - for one it does not state\n"
               "  spine               the number of documents, and a line for each: + for a\n"
               "                      document in the main flow and - for a non-linear one, its\n"
               "                      media type, and where the file is in the EPUB as three\n"
               "                      numbers (the offset of its header, its size in bytes, and\n"
               "                      its checksum), or ? for a file that the EPUB does not have\n"
               "  pictures            the number of pictures, and a line for each: its media\n"
               "                      type and where it is, with \"cover\" after the cover; or ?\n"
               "  contents            the number of entries, and a line for each as bn-epub toc\n"
               "                      prints one\n"
               "  slot                the sequence number of the slot in force, the size of a\n"
               "                      slot in bytes, and where the segments begin and end\n"
               "  chapters            how many chapters are in each state\n"
               "  chapter N           for each imported chapter: its state, its blocks and\n"
               "                      characters, how many things were left out of it, its\n"
               "                      segment's length and offset, and its directory's length,\n"
               "                      offset in the segment and checksum\n"
               "  tables              for each of the four tables, whether it matches its\n"
               "                      checksum\n"
               "\n"
               "figures reads a bundle and prints, in the same words, what the import check logs\n"
               "about the bundle that a device builds from the same book, so that the two can be\n"
               "compared:\n"
               "\n"
               "  bundle              the numbers of documents, pictures and entries of the\n"
               "                      table of contents, the checksums of the package and of the\n"
               "                      EPUB's directory, and, if anything was wrong with the\n"
               "                      book, Amiss: and the bits that record what\n"
               "  chapter N           for each document of the spine: how its import ended\n"
               "                      (whole, cut short or refused and why, no document, not\n"
               "                      imported), and for an imported one, its blocks and\n"
               "                      characters, the bytes of its segment, how many things were\n"
               "                      left out of it, and the checksum of its directory\n"
               "  chapters            how many chapters are in each state, and what they hold\n"
               "                      together\n"
               "  read back           the bundle's size in bytes, the checksum of its chapters'\n"
               "                      records, and the checksum of everything after its first\n"
               "                      page (the page that records when the EPUB was last written\n"
               "                      and what built the bundle)\n"
               "  characters          how many characters the imported chapters use between\n"
               "                      them, in how many rows of 256, and with --fonts, a fonts\n"
               "                      image that bn-font builds, how many of those characters a\n"
               "                      page draws and how many of them no face of the image has;\n"
               "                      no line where a chapter's characters were not kept\n"
               "\n"
               "characters prints the characters that the imported chapters of the bundles use\n"
               "between them, as a preset for bn-font: a line beginning with # that states how\n"
               "many there are, and then a line that names those of them that a page draws (not\n"
               "a control character, nor one that is never drawn, such as a soft hyphen) and the\n"
               "characters that the firmware draws itself (Basic Latin, U+2010, U+2022, U+25AA,\n"
               "U+25E6 and U+FFFD). With --fonts, another line beginning with #, before the\n"
               "last, states how many of the characters drawn are in no face of the image, and\n"
               "which ones.\n"
               "\n"
               "chapter prints the chapter NUMBER of a bundle, from 0, as text: a line for each\n"
               "block, each item in a block, and each id, in the document's order, and lines\n"
               "beginning with # for what the chapter's record and directory record about it.\n"
               "\n"
               "write-chapter writes the chapter that the file TEXT describes, in the form that\n"
               "chapter prints, as the chapter NUMBER of the bundle, and commits it. It prints\n"
               "how many blocks and characters it wrote, the lengths of the segment and of its\n"
               "directory, how many things were left out, and how many pictures it wrote.\n"
               "\n"
               "find searches the chapter NUMBER for a place: with block, the block of that\n"
               "number; with characters, the block that a count of characters falls in; with\n"
               "source, the last block that began at or before that place in the source\n"
               "document; with id, that id. It prints where the place is: the block, where the\n"
               "block begins in the segment, the characters before it, where it began in the\n"
               "source, its kind and breaking bits as the index records them, and how far into\n"
               "the block the place is; \"end\" for the chapter's end, \"none\" for a place that the\n"
               "chapter does not have.\n"
               "\n"
               "card-path prints where the book viewer keeps the bundle of the EPUB at PATH on\n"
               "a card, such as /books/Dune.epub, and where it keeps the place where the book\n"
               "was left. A bundle that make and import build goes at the first path, on the\n"
               "card, with its EPUB at PATH.\n"
               "\n"
               "In a name, a backslash and any byte below a space are printed as \\xNN. Exits\n"
               "with 0 if it did what was requested, 1 if not.\n",
               program, program, program, program, program, program, program, program, program);
}

std::string Said(std::string_view text) { return text.empty() ? std::string("-") : Printable(text); }

int Make(const std::string& bookPath, const std::string& bundlePath, bool hasWritten, std::uint32_t written) {
  bn::tools::OneFile book(bookPath);
  alignas(4) static std::array<std::uint8_t, 4096> directoryBuffer{};
  alignas(4) static std::array<std::uint8_t, 4096> entryBuffer{};
  bn::core::BlockFile directory(directoryBuffer);
  bn::core::BlockFile entries(entryBuffer);
  if (book.Start() != StorageStatus::kOk ||
      directory.Open(book, "/book", bn::core::OpenMode::kRead) != StorageStatus::kOk ||
      entries.Open(book, "/book", bn::core::OpenMode::kRead) != StorageStatus::kOk) {
    std::fprintf(stderr, "error: cannot read %s\n", bookPath.c_str());
    return 1;
  }
  bn::epub::ZipArchive archive;
  if (const ZipStatus status = archive.Open(directory); status != ZipStatus::kOk) {
    std::fprintf(stderr, "error: %s: %s\n", bookPath.c_str(), bn::epub::ZipStatusName(status));
    return 1;
  }
  std::vector<std::uint8_t> window(bn::core::Inflater::kWindowBytes);
  bn::epub::ZipEntryReader reader(window);
  const bn::epub::MemoryBudget budget = bn::tools::DeviceBudget().value_or(kWithoutDevice);
  std::vector<std::uint8_t> xmlMemory(budget.xmlBytes);
  bn::epub::XmlParser xml(xmlMemory);
  std::vector<std::uint8_t> memory(budget.packageBytes);
  std::vector<std::uint8_t> lent(bn::tools::DeviceLentPackageBytes());
  bn::epub::Package package(memory, lent);
  if (const PackageStatus status = package.Read(archive, entries, reader, xml); status != PackageStatus::kOk) {
    std::fprintf(stderr, "error: %s: %s\n", bookPath.c_str(), bn::epub::PackageStatusName(status));
    return 1;
  }

  bn::tools::OneNewFile made(bundlePath);
  alignas(4) static std::array<std::uint8_t, 4096> bundleBuffer{};
  bn::core::BlockFile bundle(bundleBuffer);
  if (bundle.Open(made, "/bundle", bn::core::OpenMode::kCreate) != StorageStatus::kOk) {
    std::fprintf(stderr, "error: cannot write %s\n", bundlePath.c_str());
    return 1;
  }
  BundleBook about;
  about.textRules = kTextRules;
  about.importer = kImporter;
  about.epubModified = hasWritten ? written : book.Modified();
  const std::string_view madeBy = "bn-bundle";
  std::copy(madeBy.begin(), madeBy.end(), about.madeBy.begin());
  alignas(4) static std::array<std::uint8_t, 4096> page{};
  alignas(4) static std::array<std::uint8_t, 4096> records{};
  bn::epub::BookBundler bundler(page, records);
  const BookBundleStatus status = bundler.Make(package, archive, entries, reader, xml, bundle, about);
  if (status != BookBundleStatus::kOk) {
    std::fprintf(stderr, "error: %s: %s\n", bookPath.c_str(), bn::epub::BookBundleStatusName(status));
    return 1;
  }
  const BundleBook& madeBook = bundler.Book();
  std::printf("documents=%u pictures=%u pictures_present=%u contents=%u passes=%u amiss=%u bytes=%u\n",
              static_cast<unsigned>(madeBook.documents), static_cast<unsigned>(madeBook.pictures),
              static_cast<unsigned>(bundler.PicturesPresent()), static_cast<unsigned>(madeBook.contents),
              static_cast<unsigned>(bundler.Passes()), static_cast<unsigned>(madeBook.amiss),
              static_cast<unsigned>(bundle.Size()));
  return 0;
}

const char* KindName(std::uint8_t kind) {
  return kind <= std::to_underlying(bn::epub::MediaType::kFont)
             ? bn::epub::MediaTypeName(static_cast<bn::epub::MediaType>(kind))
             : "unknown";
}

// Where a file is in the EPUB, in the form in which bn-epub's checksum
// records an entry.
std::string Place(const BundleFile& file) {
  if ((file.flags & bn::epub::kBundleFilePresent) == 0) {
    return "?";
  }
  std::array<char, 48> text{};
  std::snprintf(text.data(), text.size(), "%u %u %08x", static_cast<unsigned>(file.entry.headerOffset),
                static_cast<unsigned>(file.entry.size), static_cast<unsigned>(file.entry.crc32));
  return text.data();
}

int Info(const std::string& path) {
  bn::tools::OneFile storage(path);
  alignas(4) static std::array<std::uint8_t, 4096> buffer{};
  alignas(4) static std::array<std::uint8_t, 4096> page{};
  bn::core::BlockFile file(buffer);
  if (storage.Start() != StorageStatus::kOk ||
      file.Open(storage, "/bundle", bn::core::OpenMode::kRead) != StorageStatus::kOk) {
    std::fprintf(stderr, "error: cannot read %s\n", path.c_str());
    return 1;
  }
  Bundle bundle(page);
  if (const BundleStatus status = bundle.Open(file); status != BundleStatus::kOk) {
    std::fprintf(stderr, "error: %s: %s\n", path.c_str(), bn::epub::BundleStatusName(status));
    return 1;
  }
  const BundleBook& book = bundle.Book();
  std::printf("format: %u\n", static_cast<unsigned>(bn::epub::kBundleFormat));
  std::printf("text rules: %u\n", static_cast<unsigned>(book.textRules));
  std::printf("importer: %u\n", static_cast<unsigned>(book.importer));
  const std::size_t madeByLength =
      static_cast<std::size_t>(std::find(book.madeBy.begin(), book.madeBy.end(), '\0') - book.madeBy.begin());
  std::printf("made by: %s\n", Said(std::string_view(book.madeBy.data(), madeByLength)).c_str());
  std::printf("epub: %u bytes, written %u, directory %08x\n", static_cast<unsigned>(book.epubBytes),
              static_cast<unsigned>(book.epubModified), static_cast<unsigned>(book.epubDirectoryChecksum));
  std::printf("package: %08x\n", static_cast<unsigned>(book.packageChecksum));
  std::string amiss;
  if ((book.amiss & bn::epub::kBundleContentsNotWhole) != 0) {
    amiss += "contents not whole";
  }
  if ((book.amiss & bn::epub::kBundlePackageCutShort) != 0) {
    amiss += amiss.empty() ? "package cut short" : ", package cut short";
  }
  std::printf("amiss: %s\n", amiss.empty() ? "-" : amiss.c_str());

  // The strings: each a length and its bytes.
  const auto readTable = [&bundle, &path](BundleTable table, std::vector<std::uint8_t>& bytes) {
    bytes.resize(bundle.Table(table).bytes);
    if (bundle.ReadTable(table, 0, bytes) != BundleStatus::kOk) {
      std::fprintf(stderr, "error: %s: cannot read a table\n", path.c_str());
      return false;
    }
    return true;
  };
  std::vector<std::uint8_t> bytes;
  if (!readTable(BundleTable::kStrings, bytes)) {
    return 1;
  }
  std::size_t at = 0;
  for (const char* name : {"title", "author", "language", "identifier"}) {
    std::string text;
    if (at + 2 <= bytes.size()) {
      const std::size_t length = bytes[at] | (static_cast<std::size_t>(bytes[at + 1]) << 8U);
      at += 2;
      if (at + length <= bytes.size()) {
        text.assign(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                    bytes.begin() + static_cast<std::ptrdiff_t>(at + length));
      }
      at += length;
    }
    std::printf("%s: %s\n", name, Said(text).c_str());
  }

  std::printf("spine: %u\n", static_cast<unsigned>(book.documents));
  for (std::size_t i = 0; i < book.documents; ++i) {
    BundleFile entry;
    if (bundle.ReadSpine(i, entry) != BundleStatus::kOk) {
      std::fprintf(stderr, "error: %s: cannot read a document's record\n", path.c_str());
      return 1;
    }
    std::printf("%c %s %s\n", (entry.flags & bn::epub::kBundleFileInRun) != 0 ? '+' : '-', KindName(entry.kind),
                Place(entry).c_str());
  }
  std::printf("pictures: %u\n", static_cast<unsigned>(book.pictures));
  for (std::size_t i = 0; i < book.pictures; ++i) {
    BundleFile entry;
    if (bundle.ReadPicture(i, entry) != BundleStatus::kOk) {
      std::fprintf(stderr, "error: %s: cannot read a picture's record\n", path.c_str());
      return 1;
    }
    if ((entry.flags & bn::epub::kBundleFilePresent) == 0) {
      std::printf("?\n");
    } else {
      std::printf("%s %s%s\n", KindName(entry.kind), Place(entry).c_str(),
                  (entry.flags & bn::epub::kBundleFileCover) != 0 ? " cover" : "");
    }
  }

  // The contents: each entry holds its depth, the fragment's length, the
  // document, the label's length, the fragment and the label.
  if (!readTable(BundleTable::kContents, bytes)) {
    return 1;
  }
  std::printf("contents: %u\n", static_cast<unsigned>(book.contents));
  at = 0;
  for (std::size_t i = 0; i < book.contents && at + 6 <= bytes.size(); ++i) {
    const std::size_t fragment = bytes[at + 1];
    const unsigned chapter = bytes[at + 2] | (static_cast<unsigned>(bytes[at + 3]) << 8U);
    const std::size_t label = bytes[at + 4] | (static_cast<std::size_t>(bytes[at + 5]) << 8U);
    if (at + 6 + fragment + label > bytes.size()) {
      break;
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): bytes as the characters they are.
    const char* text = reinterpret_cast<const char*>(bytes.data()) + at + 6;
    std::printf("%u\t%s\t%s\t%s\n", static_cast<unsigned>(bytes[at]),
                chapter == bn::epub::kBundleNoChapter ? "-" : std::to_string(chapter).c_str(),
                fragment == 0 ? "-" : Printable(std::string_view(text, fragment)).c_str(),
                Printable(std::string_view(text + fragment, label)).c_str());
    at += 6 + fragment + label;
  }

  std::printf("slot: sequence %u, %u bytes, segments from %u to %u\n", static_cast<unsigned>(bundle.Sequence()),
              static_cast<unsigned>(bn::epub::BundleSlotBytes(book.documents)),
              static_cast<unsigned>(bundle.DataBegin()), static_cast<unsigned>(bundle.DataEnd()));
  std::array<unsigned, 5> states{};
  for (std::size_t i = 0; i < book.documents; ++i) {
    BundleChapter chapter;
    if (bundle.ReadChapter(i, chapter) != BundleStatus::kOk) {
      std::fprintf(stderr, "error: %s: cannot read a chapter's record\n", path.c_str());
      return 1;
    }
    ++states.at(std::size_t{std::to_underlying(chapter.state)});
  }
  std::printf("chapters:");
  for (std::size_t state = 0; state < states.size(); ++state) {
    std::printf("%s %u %s", state == 0 ? "" : ",", states[state],
                bn::epub::ChapterStateName(static_cast<bn::epub::ChapterState>(state)));
  }
  std::printf("\n");
  // Then a line for each chapter that has a segment.
  for (std::size_t i = 0; i < book.documents; ++i) {
    BundleChapter chapter;
    if (bundle.ReadChapter(i, chapter) != BundleStatus::kOk) {
      std::fprintf(stderr, "error: %s: cannot read a chapter's record\n", path.c_str());
      return 1;
    }
    if (chapter.segmentBytes != 0) {
      std::printf(
          "chapter %zu: %s, %u blocks, %u characters, %u left out, %u bytes at %u, directory of %u at %u %08x\n", i,
          bn::epub::ChapterStateName(chapter.state), static_cast<unsigned>(chapter.blocks),
          static_cast<unsigned>(chapter.characters), static_cast<unsigned>(chapter.leftOut),
          static_cast<unsigned>(chapter.segmentBytes), static_cast<unsigned>(chapter.segmentOffset),
          static_cast<unsigned>(chapter.directoryBytes), static_cast<unsigned>(chapter.directoryOffset),
          static_cast<unsigned>(chapter.directoryChecksum));
    }
  }
  std::printf("tables:");
  bool whole = true;
  for (const BundleTable table :
       {BundleTable::kStrings, BundleTable::kSpine, BundleTable::kPictures, BundleTable::kContents}) {
    const BundleStatus status = bundle.Check(table);
    whole = whole && status == BundleStatus::kOk;
    std::printf(" %s", bn::epub::BundleStatusName(status));
  }
  std::printf("\n");
  return whole ? 0 : 1;
}

// A number and what it counts: "1 block", "2 blocks".
std::string Counted(std::uint64_t value, const char* one, const char* many) {
  return std::to_string(value) + (value == 1 ? one : many);
}

// A chapter's state, with the reason where it has one, as the import check
// reports it.
std::string Became(const BundleChapter& chapter) {
  std::string became = bn::epub::ChapterStateName(chapter.state);
  if (chapter.state == bn::epub::ChapterState::kCutShort || chapter.state == bn::epub::ChapterState::kRefused) {
    became += " (";
    became += bn::epub::ImportReasonName(static_cast<bn::epub::ImportReason>(chapter.reason));
    became += ')';
  }
  return became;
}

int Figures(const std::string& path, const std::string& fontsPath) {
  std::vector<std::uint8_t> fontBytes;
  bn::draw::FontImage fonts;
  if (std::string error; !fontsPath.empty() && !bn::tools::OpenFonts(fontsPath, fontBytes, fonts, error)) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return 1;
  }
  bn::tools::OneFile storage(path);
  alignas(4) static std::array<std::uint8_t, 4096> buffer{};
  alignas(4) static std::array<std::uint8_t, 4096> page{};
  bn::core::BlockFile file(buffer);
  if (storage.Start() != StorageStatus::kOk ||
      file.Open(storage, "/bundle", bn::core::OpenMode::kRead) != StorageStatus::kOk) {
    std::fprintf(stderr, "error: cannot read %s\n", path.c_str());
    return 1;
  }
  Bundle bundle(page);
  if (const BundleStatus status = bundle.Open(file); status != BundleStatus::kOk) {
    std::fprintf(stderr, "error: %s: %s\n", path.c_str(), bn::epub::BundleStatusName(status));
    return 1;
  }
  const BundleBook& book = bundle.Book();
  std::printf("bundle: %s%s%s of the contents; package %08x, directory %08x.",
              Counted(book.documents, " document, ", " documents, ").c_str(),
              Counted(book.pictures, " picture, ", " pictures, ").c_str(),
              Counted(book.contents, " entry", " entries").c_str(), static_cast<unsigned>(book.packageChecksum),
              static_cast<unsigned>(book.epubDirectoryChecksum));
  if (book.amiss != 0) {
    std::printf(" Amiss: %u.", static_cast<unsigned>(book.amiss));
  }
  std::printf("\n");

  std::array<unsigned, 5> states{};
  std::uint64_t blocks = 0;
  std::uint64_t characters = 0;
  std::uint64_t leftOut = 0;
  std::uint64_t segmentBytes = 0;
  std::uint32_t records = 0;
  for (std::size_t i = 0; i < book.documents; ++i) {
    BundleChapter chapter;
    if (bundle.ReadChapter(i, chapter) != BundleStatus::kOk) {
      std::fprintf(stderr, "error: %s: cannot read a chapter's record\n", path.c_str());
      return 1;
    }
    ++states.at(std::size_t{std::to_underlying(chapter.state)});
    blocks += chapter.blocks;
    characters += chapter.characters;
    leftOut += chapter.leftOut;
    segmentBytes += chapter.segmentBytes;
    std::array<std::uint8_t, bn::epub::kBundleChapterBytes> stored{};
    bn::epub::StoreBundleChapter(chapter, stored);
    records = bn::core::Crc32(stored, records);
    std::printf("chapter %zu: %s", i, Became(chapter).c_str());
    if (chapter.state == bn::epub::ChapterState::kWhole || chapter.state == bn::epub::ChapterState::kCutShort) {
      std::printf(", %s%s%u bytes, %u left out, directory %08x",
                  Counted(chapter.blocks, " block, ", " blocks, ").c_str(),
                  Counted(chapter.characters, " character, ", " characters, ").c_str(),
                  static_cast<unsigned>(chapter.segmentBytes), static_cast<unsigned>(chapter.leftOut),
                  static_cast<unsigned>(chapter.directoryChecksum));
    }
    std::printf("\n");
  }
  // The states in the order the import check prints them, with the chapters
  // not imported last, and only if there are any.
  std::printf("chapters:");
  const char* between = " ";
  for (const bn::epub::ChapterState state :
       {bn::epub::ChapterState::kWhole, bn::epub::ChapterState::kCutShort, bn::epub::ChapterState::kRefused,
        bn::epub::ChapterState::kNotDocument, bn::epub::ChapterState::kNotImported}) {
    const unsigned count = states.at(std::size_t{std::to_underlying(state)});
    if (state != bn::epub::ChapterState::kNotImported || count != 0) {
      std::printf("%s%u %s", between, count, bn::epub::ChapterStateName(state));
      between = ", ";
    }
  }
  std::printf("; %s%s%llu left out; segments of %llu bytes.\n", Counted(blocks, " block, ", " blocks, ").c_str(),
              Counted(characters, " character, ", " characters, ").c_str(), static_cast<unsigned long long>(leftOut),
              static_cast<unsigned long long>(segmentBytes));

  // All of the file after its first page, which is the page that records
  // when the EPUB was written and what built the bundle.
  alignas(4) static std::array<std::uint8_t, 4096> read{};
  std::uint32_t rest = 0;
  for (std::uint32_t at = bn::epub::kBundlePageBytes; at < file.Size();) {
    const std::size_t size = std::min<std::size_t>(read.size(), file.Size() - at);
    const std::span<std::uint8_t> piece = std::span(read).first(size);
    if (!file.ReadAt(at, piece)) {
      std::fprintf(stderr, "error: cannot read %s\n", path.c_str());
      return 1;
    }
    rest = bn::core::Crc32(piece, rest);
    at += static_cast<std::uint32_t>(size);
  }
  std::printf("read back: %u bytes; records %08x, bundle %08x.\n", static_cast<unsigned>(file.Size()),
              static_cast<unsigned>(records), static_cast<unsigned>(rest));

  alignas(4) static std::array<std::uint8_t, bn::epub::kCharacterSetBytes> memory{};
  bn::epub::CharacterSet set(memory);
  std::size_t chapters = 0;
  std::size_t notKept = 0;
  if (std::string error; !bn::tools::AddBookCharacters(bundle, file, set, chapters, notKept, error)) {
    std::fprintf(stderr, "error: %s: %s\n", path.c_str(), error.c_str());
    return 1;
  }
  if (notKept > 0) {
    return 0;  // Its characters were not kept, and the import check reports nothing about them either.
  }
  std::array<char, bn::layout::kMostCharactersSaid> said{};
  const std::string_view line =
      bn::layout::SayCharacters(bn::tools::CharactersBeside(set, fontsPath.empty() ? nullptr : &fonts), said);
  std::printf("%.*s\n", static_cast<int>(line.size()), line.data());
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  const std::string command = argc > 1 ? argv[1] : "";
  if (command == "info" && argc == 3) {
    return Info(argv[2]);
  }
  if (command == "figures" && (argc == 3 || (argc == 5 && std::strcmp(argv[3], "--fonts") == 0))) {
    return Figures(argv[2], argc == 5 ? argv[4] : "");
  }
  if (command == "characters" && argc >= 3) {
    return bn::tools::Characters(std::span<char* const>(argv + 2, static_cast<std::size_t>(argc - 2)));
  }
  if ((command == "chapter" && argc == 4) || (command == "write-chapter" && argc == 5) ||
      (command == "find" && argc == 6)) {
    char* end = nullptr;
    const unsigned long long number = std::strtoull(argv[3], &end, 10);
    if (end == nullptr || *end != '\0' || *argv[3] == '\0' || number > 65535) {
      PrintUsage(argv[0]);
      return 2;
    }
    if (command == "chapter") {
      return bn::tools::PrintChapter(argv[2], number);
    }
    if (command == "write-chapter") {
      return bn::tools::WriteChapter(argv[2], number, argv[4]);
    }
    return bn::tools::FindInChapter(argv[2], number, argv[4], argv[5]);
  }
  if (command == "import" && (argc == 5 || argc == 7)) {
    unsigned long long rules = 0;
    if (argc == 7) {
      char* end = nullptr;
      rules = std::strtoull(argv[6], &end, 10);
      if (std::strcmp(argv[5], "--rules") != 0 || end == nullptr || *end != '\0' || rules == 0 ||
          rules > bn::epub::CssRules::kMaxBytes) {
        PrintUsage(argv[0]);
        return 2;
      }
    }
    return bn::tools::ImportChapters(argv[2], argv[3], argv[4], static_cast<std::size_t>(rules));
  }
  if (command == "make" && (argc == 4 || argc == 6)) {
    std::uint32_t written = 0;
    if (argc == 6) {
      char* end = nullptr;
      const unsigned long long asked = std::strtoull(argv[5], &end, 10);
      if (std::strcmp(argv[4], "--written") != 0 || end == nullptr || *end != '\0' || asked > 0xFFFFFFFFULL) {
        PrintUsage(argv[0]);
        return 2;
      }
      written = static_cast<std::uint32_t>(asked);
    }
    return Make(argv[2], argv[3], argc == 6, written);
  }
  if (command == "card-path" && argc == 3 && bn::core::IsStoragePath(argv[2])) {
    const std::string name = bn::reader::BundleName(argv[2]);
    std::printf("%.*s/%s\n", static_cast<int>(bn::reader::kBundleFolder.size()), bn::reader::kBundleFolder.data(),
                name.c_str());
    std::printf("%.*s/%s\n", static_cast<int>(bn::reader::kPlaceFolder.size()), bn::reader::kPlaceFolder.data(),
                name.c_str());
    return 0;
  }
  PrintUsage(argv[0]);
  return 2;
}
