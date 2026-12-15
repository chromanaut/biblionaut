// The fuzz target for the package reader (epub/package.h).
//
// The input:
//
//   byte 0   bit 0:        0, the target makes the book; 1, the rest is the book
//            bits 1 and 2: how much memory the package has
//            bit 3:        how much memory the XML parser has
//            bit 4:        in a book the target makes, the files are compressed
//            bit 5:        and are in the ZIP file in reverse order
//            bit 6:        and the ZIP file ends with a comment
//
//   then, for a book the target makes:
//
//   2 bytes    the length of what follows, low byte first
//   that many  META-INF/container.xml
//   the rest   OEBPS/content.opf, the package file
//
//   The target makes a sound ZIP file of those two files and of a few files
//   that a package may name (kOtherFiles below), because nearly every
//   change to a ZIP file made of the input's own bytes would fail at an
//   entry's checksum. For a book that is the input's own bytes, the rest is
//   the ZIP file.
//
// The target reads the package a step at a time, twice. What has to hold,
// whatever the bytes are:
//
//   - the reading ends, with a status it can return, and the package never
//     reports a sound ZIP file as unreadable;
//   - no step reads more from storage than a step may (five blocks), or
//     makes more comparisons than kComparesPerStep: the blocks here are too
//     small for one document or one entry of the directory to need more;
//   - the package reports nothing about the book until the reading has
//     finished;
//   - a book that was read has documents. They and its manifest fit in the
//     memory the package was given. Each document that is in the ZIP file
//     can be found again, as the same file, by the name of its entry, in
//     any case of its ASCII letters;
//   - the title, author and language consist of whole characters, with no
//     line end, tab or two spaces in a row;
//   - once the package moves its records into memory of exactly the size
//     it reports (KeptBytes(), Relocate()), it answers as before, and the
//     memory it left can be overwritten; given other memory (UseMemory()),
//     it answers for no book;
//   - the second reading reports what the first reported.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "epub/package.h"
#include "epub/xml.h"
#include "epub/zip.h"
#include "fuzz_book.h"
#include "fuzz_support.h"

namespace {

using bn::epub::Package;
using bn::epub::PackageStatus;
using bn::epub::SpineItem;
using bn::epub::ZipStatus;

constexpr std::array<std::size_t, 4> kPackageMemoryBytes = {24576, 4096, 512, 64};
constexpr std::array<std::size_t, 2> kParserMemoryBytes = {32768, 12288};

// The files that a book the target makes holds besides its container and
// its package, for a package to name. The kept inputs name them, and most
// of the inputs that the engine derives from those still do.
constexpr std::array<std::string_view, 9> kOtherFiles = {
    "OEBPS/toc.ncx",    "OEBPS/nav.xhtml",   "OEBPS/cover.jpg", "OEBPS/ch1.xhtml", "OEBPS/text/ch2.xhtml",
    "OEBPS/ch 3.xhtml", "OEBPS/notes.xhtml", "OEBPS/style.css", "ch4.xhtml"};

// Whoever makes a book can make its reading take as many steps as they
// like, but not an endless number: a book of `bookBytes` bytes cannot need
// more steps than this.
constexpr std::size_t MostSteps(std::size_t bookBytes) noexcept { return 2048 * (bookBytes + 64); }

std::vector<std::uint8_t> MadeBook(bn::fuzz::Input& input, unsigned choices) {
  const std::span<const std::uint8_t> container = input.Take(input.Number16());
  const std::span<const std::uint8_t> package = input.Rest();
  std::vector<bn::fuzz::BookFile> files;
  files.emplace_back("mimetype", bn::fuzz::BytesOfText("application/epub+zip"));
  files.emplace_back("META-INF/container.xml", std::vector<std::uint8_t>(container.begin(), container.end()));
  files.emplace_back("OEBPS/content.opf", std::vector<std::uint8_t>(package.begin(), package.end()));
  for (const std::string_view name : kOtherFiles) {
    files.emplace_back(std::string(name), bn::fuzz::BytesOfText("what this file holds is of no interest here"));
  }
  return bn::fuzz::MakeBook(files, (choices & 0x10U) != 0, (choices & 0x20U) != 0, (choices & 0x40U) != 0);
}

void CheckText(std::string_view text, std::size_t most) {
  BN_FUZZ_CHECK(text.size() <= most, "a piece of what the book says of itself is longer than there is room for");
  BN_FUZZ_CHECK(bn::fuzz::IsWholeCharacters(text), "a piece of what the book says of itself is cut inside a character");
  BN_FUZZ_CHECK(text.find_first_of("\t\n\r") == std::string_view::npos && text.find("  ") == std::string_view::npos &&
                    !text.starts_with(' '),
                "a piece of what the book says of itself has a run of spaces or line ends left in it");
}

// What a reading reported, to compare with what another reports.
struct Said {
  PackageStatus status = PackageStatus::kOk;
  std::size_t documents = 0;
  std::uint32_t manifestItems = 0;
  std::uint32_t unknownSpineItems = 0;
  std::string title;

  bool operator==(const Said&) const = default;
};

struct Reading {
  Reading(std::span<const std::uint8_t> file, std::size_t packageBytes, std::size_t parserBytes)
      : book(file), parserMemory(parserBytes, 0xEE), packageMemory(packageBytes, 0xEE) {}

  bn::fuzz::Book book;
  bn::epub::ZipArchive archive;
  std::vector<std::uint8_t> parserMemory;
  bn::epub::XmlParser xml{parserMemory};
  std::vector<std::uint8_t> packageMemory;
  Package package{packageMemory};
};

// Reads the package of the book in `reading`, a step at a time.
Said ReadPackage(Reading& reading, std::size_t bookBytes) {
  Package& package = reading.package;
  bool more =
      package.Begin(reading.archive, reading.book.entries, reading.book.reader, reading.xml) == PackageStatus::kOk;
  std::size_t steps = 0;
  while (more) {
    const std::size_t mark = reading.book.Mark();
    more = package.Step();
    ++steps;
    BN_FUZZ_CHECK(reading.book.BytesSince(mark) <= bn::fuzz::kMostStorageForAStep,
                  "one step of reading a package read more from storage than a step may");
    BN_FUZZ_CHECK(package.Compares() <= Package::kComparesPerStep,
                  "one step of reading a package made more comparisons than a step may");
    BN_FUZZ_CHECK(steps <= MostSteps(bookBytes), "the reading of a package does not end");
    if (more) {
      BN_FUZZ_CHECK(package.Status() == PackageStatus::kOk && package.Spine().empty() && package.Cover() == nullptr &&
                        package.Nav() == nullptr && package.Ncx() == nullptr &&
                        package.SpineIndexOf("OEBPS/ch1.xhtml") == Package::kNotInSpine,
                    "something was said of a book before its reading was over");
    }
  }
  BN_FUZZ_CHECK(!package.Step(), "a reading that was over went on");
  return {.status = package.Status(),
          .documents = package.Spine().size(),
          .manifestItems = package.ManifestItems(),
          .unknownSpineItems = package.UnknownSpineItems(),
          .title = std::string(package.Title())};
}

// Checks everything that a package reports once it has read a book.
void CheckWhatWasRead(Reading& reading, bool made) {
  const Package& package = reading.package;
  const std::span<const SpineItem> spine = package.Spine();
  BN_FUZZ_CHECK(!spine.empty(), "a book was read that has no documents");
  BN_FUZZ_CHECK(!package.PackagePath().empty(), "a book was read whose package file has no path");
  BN_FUZZ_CHECK(package.MemoryUsed() <= reading.packageMemory.size() &&
                    (spine.size() * sizeof(SpineItem)) + (std::size_t{package.ManifestItems()} * 16) <=
                        reading.packageMemory.size(),
                "a package holds more than the memory it was given");

  std::array<char, bn::epub::kMaxBookPath> name{};
  for (std::size_t i = 0; i < spine.size(); ++i) {
    const SpineItem& item = spine[i];
    BN_FUZZ_CHECK(item.type <= bn::epub::MediaType::kFont, "a document has a kind there is not");
    if (!item.present) {
      continue;
    }
    std::size_t length = 0;
    const ZipStatus named = bn::epub::ReadZipEntryName(reading.book.entries, item.Entry(), name, length);
    if (!made) {
      continue;  // In a ZIP file of the input's own bytes, the entry's own header may hold anything.
    }
    BN_FUZZ_CHECK(named == ZipStatus::kOk && length <= name.size(), "a document's entry has no name to read back");
    // That name finds the document again: at this place, or at an earlier
    // place that holds the same file.
    const std::size_t place = package.SpineIndexOf(std::string_view(name.data(), length));
    BN_FUZZ_CHECK(place <= i && spine[place].present && spine[place].headerOffset == item.headerOffset,
                  "a document is not found, at its first place, by the name of its own entry");
    // So does the name in another case of its ASCII letters.
    bn::fuzz::SwapAsciiCase(std::span(name).first(length));
    BN_FUZZ_CHECK(package.SpineIndexOf(std::string_view(name.data(), length)) == place,
                  "a document is not found, at its first place, by the name of its own entry in another case");
  }
  for (const bn::epub::ZipEntry* entry : {package.Cover(), package.Nav(), package.Ncx()}) {
    if (entry != nullptr && made) {
      std::size_t length = 0;
      BN_FUZZ_CHECK(bn::epub::ReadZipEntryName(reading.book.entries, *entry, name, length) == ZipStatus::kOk,
                    "the cover or a table of contents has an entry with no name to read back");
    }
  }
  // A path that is not the book's, and one that is no path.
  BN_FUZZ_CHECK(package.SpineIndexOf("") == Package::kNotInSpine || package.SpineIndexOf("") < spine.size(),
                "a path was found at a place past the last document");
}

// What a package answers about the book it has read, as numbers, so that
// the answers can be compared once its records move to other memory.
std::vector<std::uint64_t> Answers(Reading& reading) {
  const Package& package = reading.package;
  std::vector<std::uint64_t> answers = {package.Spine().size(), package.Pictures(), package.ManifestItems()};
  std::array<char, bn::epub::kMaxBookPath> name{};
  const auto byName = [&](const bn::epub::ZipEntry& entry) {
    std::size_t length = 0;
    if (bn::epub::ReadZipEntryName(reading.book.entries, entry, name, length) == ZipStatus::kOk &&
        length <= name.size()) {
      const std::string_view path(name.data(), length);
      const Package::Picture picture = package.PictureOf(path);
      answers.insert(answers.end(), {package.SpineIndexOf(path), picture.index, std::uint64_t{picture.isCover}});
    }
  };
  for (const SpineItem& item : package.Spine()) {
    answers.insert(answers.end(), {item.headerOffset, item.size, std::uint64_t{item.present},
                                   std::uint64_t{item.linear}, std::uint64_t{std::to_underlying(item.type)}});
    if (item.present) {
      byName(item.Entry());
    }
  }
  for (const bn::epub::ZipEntry* entry : {package.Cover(), package.Nav(), package.Ncx()}) {
    answers.push_back(entry == nullptr ? ~std::uint64_t{0} : entry->headerOffset);
    if (entry != nullptr) {
      byName(*entry);
    }
  }
  return answers;
}

// Moves the records of the book that the package read into memory of
// exactly their size, checks that it answers as it did, and gives it its
// memory back for the next reading.
void CheckMove(Reading& reading) {
  Package& package = reading.package;
  const std::vector<std::uint64_t> before = Answers(reading);
  BN_FUZZ_CHECK(package.KeptBytes() <= reading.packageMemory.size(), "a package keeps more than its memory holds");
  // The allocator aligns a vector's bytes for any record.
  std::vector<std::uint8_t> kept(package.KeptBytes(), 0xEE);
  BN_FUZZ_CHECK(package.Relocate(kept), "a package that is not reading would not move into memory of its size");
  std::fill(reading.packageMemory.begin(), reading.packageMemory.end(), std::uint8_t{0x55});
  BN_FUZZ_CHECK(Answers(reading) == before, "a package answered otherwise once its records had moved");
  package.UseMemory(reading.packageMemory);
  BN_FUZZ_CHECK(package.Spine().empty() && package.Pictures() == 0 && package.Cover() == nullptr,
                "a package given other memory still answered for the book it had read");
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const unsigned choices = input.Byte();
  const bool made = (choices & 1U) == 0;
  std::vector<std::uint8_t> file;
  if (made) {
    file = MadeBook(input, choices);
  } else {
    const std::span<const std::uint8_t> rest = input.Rest();
    file.assign(rest.begin(), rest.end());
  }

  Reading reading(file, kPackageMemoryBytes[(choices >> 1U) & 3U], kParserMemoryBytes[(choices >> 3U) & 1U]);
  const ZipStatus opened = reading.archive.Open(reading.book.directory);
  BN_FUZZ_CHECK(!made || opened == ZipStatus::kOk, "a ZIP file the target made could not be opened");

  const Said first = ReadPackage(reading, file.size());
  if (made) {
    BN_FUZZ_CHECK(first.status != PackageStatus::kUnreadable, "a sound ZIP file was called unreadable");
  }
  CheckText(reading.package.Title(), 256);
  CheckText(reading.package.Author(), 128);
  CheckText(reading.package.Language(), 16);
  if (first.status == PackageStatus::kOk) {
    CheckWhatWasRead(reading, made);
  } else {
    BN_FUZZ_CHECK(first.status <= PackageStatus::kUnreadable, "a reading ended with a status there is not");
    BN_FUZZ_CHECK(first.documents == 0 || first.status != PackageStatus::kNoContainer,
                  "a book with no container has documents");
  }

  CheckMove(reading);

  // Reads the book again with the same objects, which have all been used once.
  const Said second = ReadPackage(reading, file.size());
  BN_FUZZ_CHECK(second == first, "a second reading of the same book did not say what the first said");
  return 0;
}
