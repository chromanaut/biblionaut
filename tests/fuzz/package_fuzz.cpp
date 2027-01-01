// The fuzz target for the package reader (epub/package.h) and for the table of
// a book's paths (BookPaths in epub/import_sources.h).
//
// The input:
//
//   byte 0   bit 0:        0: the target builds the book; 1: the rest is the
//                          ZIP file
//            bits 1 and 2: how much memory the package has
//            bit 3:        how much memory the XML parser has
//            bits 4 to 6:  for a book that the target builds: compress the
//                          files, reverse their order, and end the ZIP file
//                          with a comment
//
//   then, for a book that the target builds:
//
//   2 bytes    the length of the container, low byte first
//   that many  META-INF/container.xml
//   the rest   OEBPS/content.opf, the package file
//
// The target puts these two files into a valid ZIP file, for the reason that
// MakeBook() gives (fuzz_book.h). It adds the files in kOtherFiles, for the
// package to name.
//
// The target reads the whole package twice, and the title, the author, and the
// cover once (kNamesAndCover). It checks that:
//
//   - each pass ends with a status that it may end with, and never reports a
//     valid ZIP file as unreadable;
//   - a step reads at most five blocks (kMostStorageForAStep) and makes at most
//     kComparesPerStep comparisons. The books here are too small for the
//     exceptions that the header allows;
//   - the package reports nothing about the book until the pass has finished;
//   - a book that the package has read has documents, and they fit in the
//     package's memory. If the target built the book, SpineIndexOf() finds each
//     document that the ZIP file has by the name of its entry, in any case of
//     its ASCII letters;
//   - the package finds every document and the cover if the ZIP file has them,
//     each as the first entry of that name. If the target built the book, the
//     package finds the same files with the entries in reverse order;
//   - the title, the author, and the language are whole characters with no
//     line end, tab, or double space;
//   - BookPaths, with a table of exactly BundlePathsBytes(), gives each path
//     the same chapter and picture as the package did, after the package
//     forgot its files (ForgetFiles()) and the target overwrote its memory. The
//     package then knows no path, and keeps the title and the cover;
//   - the second pass, with the same memory divided into two blocks, gives the
//     same results and uses as much memory;
//   - the pass for the names needs no memory for files. If the first pass read
//     the whole package file, this pass succeeds, and every name and the cover
//     that it finds equal those of the first pass. It may miss a cover only if
//     MayNameTheCoverLate().

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "book_paths.h"
#include "epub/import_sources.h"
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

// The other files of a book that the target builds. The seeds' package files
// name them, and so do most inputs that the engine derives from the seeds.
constexpr std::array<std::string_view, 9> kOtherFiles = {
    "OEBPS/toc.ncx",    "OEBPS/nav.xhtml",   "OEBPS/cover.jpg", "OEBPS/ch1.xhtml", "OEBPS/text/ch2.xhtml",
    "OEBPS/ch 3.xhtml", "OEBPS/notes.xhtml", "OEBPS/style.css", "ch4.xhtml"};

// Returns a number of steps that no book of `bookBytes` bytes needs. The target
// treats a pass that takes more as endless.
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

// The results of a pass, to compare two passes.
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
  std::vector<std::uint8_t> lentMemory;
  Package package{packageMemory};
};

// Reads the whole package, and checks each step against its bounds.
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

// Returns whether the package file may name the cover after it lists a picture.
// The pass for the names may then miss the cover. `texts` is the text of the
// container and then of the package file, because a container can name itself
// as the package file. If the target did not build the book, `texts` is empty,
// and the function returns true. It also returns true for a text with a zero
// byte, such as one in UTF-16, which it cannot search.
bool MayNameTheCoverLate(std::string_view texts) {
  const std::size_t item = texts.find("item");
  return item == std::string_view::npos || texts.find("meta", item) != std::string_view::npos ||
         texts.find('\0') != std::string_view::npos;
}

// Reads only the title, the author, and the cover, with one BlockFile for both
// the directory and the entries, and compares them with those of `whole`.
void CheckNames(std::span<const std::uint8_t> file, std::size_t parserBytes, const Package& whole,
                std::string_view texts) {
  Reading reading(file, 0, parserBytes);
  BN_FUZZ_CHECK(reading.archive.Open(reading.book.directory) == ZipStatus::kOk || whole.Status() != PackageStatus::kOk,
                "a book that was read could not be opened again");
  Package& package = reading.package;
  bool more = package.Begin(reading.archive, reading.book.directory, reading.book.reader, reading.xml,
                            bn::epub::PackageExtent::kNamesAndCover) == PackageStatus::kOk;
  std::size_t steps = 0;
  while (more) {
    const std::size_t mark = reading.book.Mark();
    more = package.Step();
    BN_FUZZ_CHECK(reading.book.BytesSince(mark) <= bn::fuzz::kMostStorageForAStep,
                  "one step of reading the names read more from storage than a step may");
    BN_FUZZ_CHECK(++steps <= MostSteps(file.size()), "the reading of the names does not end");
  }
  CheckText(package.Title(), 256);
  CheckText(package.Author(), 128);
  BN_FUZZ_CHECK(package.Spine().empty() && package.MemoryUsed() == 0, "a reading of the names kept files");
  BN_FUZZ_CHECK(package.Nav() == nullptr && package.Ncx() == nullptr, "a reading of the names found a table");
  BN_FUZZ_CHECK(package.CoverPicture() == Package::kNotPicture ||
                    (package.Cover() != nullptr && package.CoverPicture() < package.Pictures()),
                "the cover is not one of the pictures");
  if (whole.Status() != PackageStatus::kOk || whole.CutShort()) {
    return;
  }
  BN_FUZZ_CHECK(package.Status() == PackageStatus::kOk, "the names of a book that was read could not be read");
  BN_FUZZ_CHECK((package.Title().empty() || package.Title() == whole.Title()) &&
                    (package.Author().empty() || package.Author() == whole.Author()),
                "the names read alone are not the package's");
  if (package.Cover() == nullptr) {
    BN_FUZZ_CHECK(whole.Cover() == nullptr || MayNameTheCoverLate(texts),
                  "the reading of the names alone missed the package's cover");
    return;
  }
  BN_FUZZ_CHECK(whole.Cover() != nullptr && whole.CoverType() == package.CoverType() &&
                    whole.CoverPicture() == package.CoverPicture() && whole.Pictures() == package.Pictures(),
                "the cover found alone is not the package's");
  BN_FUZZ_CHECK(whole.Cover()->headerOffset == package.Cover()->headerOffset &&
                    whole.Cover()->size == package.Cover()->size && whole.Cover()->crc32 == package.Cover()->crc32,
                "the cover found alone is another file");
}

// Walks the ZIP file's directory, and checks that the package found each entry
// whose name is the path of a document or of the cover.
void CheckWhatIsThere(Reading& reading) {
  const Package& package = reading.package;
  const std::span<const SpineItem> spine = package.Spine();
  std::vector<bool> met(spine.size());
  bool coverMet = false;
  std::array<char, bn::epub::kMaxBookPath> name{};
  bn::epub::ZipArchive::Cursor cursor;
  for (;;) {
    const std::uint32_t record = reading.archive.RecordOffset(cursor);
    bn::epub::ZipEntry entry;
    const ZipStatus status = reading.archive.Next(cursor, entry, name);
    if (status != ZipStatus::kOk && status != ZipStatus::kUnsupported) {
      break;
    }
    if (status == ZipStatus::kUnsupported || entry.nameLength > name.size()) {
      continue;  // The package skips an entry that it cannot read, or whose name is longer than any path.
    }
    const std::string_view path(name.data(), entry.nameLength);
    // If the ZIP file has a name twice, in any case, its first entry counts.
    const std::size_t place = package.SpineIndexOf(path);
    if (place != Package::kNotInSpine && !met[place]) {
      met[place] = true;
      BN_FUZZ_CHECK(spine[place].present && spine[place].record == record,
                    "a document whose file is in the ZIP file is missing, or is another entry");
    }
    if (package.PictureOf(path).isCover && !coverMet) {
      coverMet = true;
      BN_FUZZ_CHECK(package.Cover() != nullptr && package.Cover()->headerOffset == entry.headerOffset,
                    "the cover is in the ZIP file and is missing, or is another entry");
    }
  }
  // The spine may list a file more than once. CopyPathHashes() gives each
  // later document of such a file the hash of the spine's first document,
  // which identifies these later documents here. A later document may be
  // missing only if the first document of the same file is missing too.
  constexpr std::size_t kHashBytes = Package::kPathHashBytes;
  std::vector<std::uint8_t> documents(spine.size() * kHashBytes);
  BN_FUZZ_CHECK(package.CopyPathHashes(0, documents), "a book that was read has no hashes of its paths");
  bool firstMissing = false;
  bool againMissing = false;
  for (std::size_t i = 0; i < spine.size(); ++i) {
    const std::span<const std::uint8_t> hash = std::span<const std::uint8_t>(documents).subspan(i * kHashBytes);
    const bool again = i > 0 && std::equal(documents.begin(), documents.begin() + kHashBytes, hash.begin());
    (again ? againMissing : firstMissing) |= !spine[i].present;
  }
  BN_FUZZ_CHECK(firstMissing || !againMissing, "a document is missing whose file another document has found");
}

// Checks what the package reports after it has read a book.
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
    const std::expected<bn::epub::ZipEntry, ZipStatus> entry = reading.archive.ReadEntry(item.record);
    BN_FUZZ_CHECK(entry.has_value(), "a document's entry cannot be read again");
    const std::expected<std::size_t, ZipStatus> named = bn::epub::ReadZipEntryName(reading.book.entries, *entry, name);
    if (!made) {
      continue;  // In an arbitrary ZIP file, the entry's own header may have any name.
    }
    BN_FUZZ_CHECK(named && *named <= name.size(), "a document's entry has no name to read back");
    const std::size_t length = *named;
    // That name must find this document, or an earlier one with the same file.
    const std::size_t place = package.SpineIndexOf(std::string_view(name.data(), length));
    BN_FUZZ_CHECK(place <= i && spine[place].present && spine[place].record == item.record,
                  "a document is not found, at its first place, by the name of its own entry");
    // The name with the case of each ASCII letter swapped must find the same
    // document.
    bn::fuzz::SwapAsciiCase(std::span(name).first(length));
    BN_FUZZ_CHECK(package.SpineIndexOf(std::string_view(name.data(), length)) == place,
                  "a document is not found, at its first place, by the name of its own entry in another case");
  }
  for (const bn::epub::ZipEntry* entry : {package.Cover(), package.Nav(), package.Ncx()}) {
    if (entry != nullptr && made) {
      BN_FUZZ_CHECK(bn::epub::ReadZipEntryName(reading.book.entries, *entry, name).has_value(),
                    "the cover or a table of contents has an entry with no name to read back");
    }
  }
  CheckWhatIsThere(reading);
  // An empty path.
  BN_FUZZ_CHECK(package.SpineIndexOf("") == Package::kNotInSpine || package.SpineIndexOf("") < spine.size(),
                "a path was found at a place past the last document");
}

// The chapter and the picture that a path belongs to. `linear` is 2 if the path
// is not a chapter's.
struct Answer {
  std::size_t chapter = 0;
  unsigned linear = 2;
  std::size_t picture = 0;
  bool operator==(const Answer& other) const = default;
};

Answer AnswerOf(const Package& package, std::string_view path) {
  const std::size_t chapter = package.SpineIndexOf(path);
  const std::size_t picture = package.PictureOf(path).index;
  Answer answer{.chapter = bn::epub::kNoChapterNumber, .picture = std::min<std::size_t>(picture, 65535)};
  if (chapter < bn::epub::kNoChapterNumber) {
    answer.chapter = chapter;
    answer.linear = package.Spine()[chapter].linear ? 1 : 0;
  }
  return answer;
}

Answer AnswerOf(const bn::epub::BookPaths& paths, std::string_view path) {
  bool linear = false;
  Answer answer{.chapter = paths.ChapterNumber(path, linear), .picture = paths.PictureNumber(path)};
  if (answer.chapter != bn::epub::kNoChapterNumber) {
    answer.linear = linear ? 1 : 0;
  }
  return answer;
}

// Copies the package's table of paths, makes the package forget the book's
// files, and overwrites its memory. Checks that BookPaths, which reads the
// table, then gives each path the same answer as the package did. Returns these
// answers, or none if the package did not read a book.
std::vector<Answer> CheckPaths(Reading& reading) {
  Package& package = reading.package;
  bn::epub::BookPaths paths;
  if (package.Status() != PackageStatus::kOk) {
    BN_FUZZ_CHECK(bn::test::PathsOf(package).empty(), "a package that read no book has paths");
    return {};
  }
  // The names of the ZIP file's entries, which are the paths of the book's
  // files, and a few paths that hardly any book has.
  std::vector<std::string> asked = {"", "OEBPS", "no-such-file.xhtml"};
  std::array<char, bn::epub::kMaxBookPath> name{};
  bn::epub::ZipArchive::Cursor cursor;
  bn::epub::ZipEntry entry;
  while (asked.size() < 300) {
    const ZipStatus status = reading.archive.Next(cursor, entry, name);
    if (status != ZipStatus::kOk && status != ZipStatus::kUnsupported) {
      break;
    }
    if (entry.nameLength <= name.size()) {
      asked.emplace_back(name.data(), entry.nameLength);
    }
  }
  std::vector<Answer> before;
  before.reserve(asked.size());
  for (const std::string& path : asked) {
    before.push_back(AnswerOf(package, path));
  }
  const std::string title(package.Title());
  const bool cover = package.Cover() != nullptr;
  const std::vector<std::uint8_t> table = bn::test::PathsOf(package);
  const std::size_t documents = package.Spine().size();
  const std::size_t pictures = package.Pictures();
  BN_FUZZ_CHECK(table.size() == bn::epub::BundlePathsBytes(documents, pictures) && table.size() <= package.MemoryUsed(),
                "a book's table of paths has another size than its files need");
  BN_FUZZ_CHECK(bn::test::PathsOf(package, 6 + (asked.size() % 7)) == table, "a table copied in parts is another");
  BN_FUZZ_CHECK(paths.Use(documents, pictures, table), "a book's table of paths was refused");
  package.ForgetFiles();
  std::ranges::fill(reading.packageMemory, std::uint8_t{0x55});
  std::ranges::fill(reading.lentMemory, std::uint8_t{0x55});
  for (std::size_t i = 0; i < asked.size(); ++i) {
    BN_FUZZ_CHECK(AnswerOf(paths, asked[i]) == before[i], "a path is another chapter or picture than the package said");
    BN_FUZZ_CHECK(package.SpineIndexOf(asked[i]) == Package::kNotInSpine &&
                      package.PictureOf(asked[i]).index == Package::kNotPicture,
                  "a package that forgot the book's files still answered for one");
  }
  BN_FUZZ_CHECK(package.Spine().empty() && package.Pictures() == 0, "a package that forgot the book's files has some");
  BN_FUZZ_CHECK(package.Title() == title && (package.Cover() != nullptr) == cover,
                "a package forgot more than the book's files");
  return before;
}

// Gives the package the same amount of memory for the next pass, but moves the
// room for `lentFiles` of the manifest's files into a second block.
void DivideMemory(Reading& reading, std::size_t lentFiles) {
  const std::size_t lentBytes = lentFiles * 16;
  BN_FUZZ_CHECK(lentBytes <= reading.packageMemory.size(), "the manifest of a book that was read is over the memory");
  reading.packageMemory = std::vector<std::uint8_t>(reading.packageMemory.size() - lentBytes, 0xEE);
  reading.lentMemory = std::vector<std::uint8_t>(lentBytes, 0xEE);
  reading.package.UseMemory(reading.packageMemory, reading.lentMemory);
  BN_FUZZ_CHECK(reading.package.Title().empty() && reading.package.Cover() == nullptr,
                "a package given other memory still answered for the book it had read");
}

// Reads the same book from `reversed`, a ZIP file with its entries in reverse
// order, and checks that the package finds the same files as in `reading`.
// `said` is what the first pass reported.
void CheckOtherOrder(const Reading& reading, std::span<const std::uint8_t> reversed, const Said& said) {
  Reading other(reversed, reading.packageMemory.size(), reading.parserMemory.size());
  BN_FUZZ_CHECK(other.archive.Open(other.book.directory) == ZipStatus::kOk,
                "a ZIP file the target made could not be opened in the reverse order");
  BN_FUZZ_CHECK(ReadPackage(other, reversed.size()) == said, "a book says something else with its files in reverse");
  const Package& package = reading.package;
  BN_FUZZ_CHECK(std::ranges::equal(package.Spine(), other.package.Spine(),
                                   [](const SpineItem& a, const SpineItem& b) {
                                     return a.present == b.present && a.type == b.type && a.linear == b.linear;
                                   }),
                "a document is found in one order of the ZIP file's entries and not in the other");
  BN_FUZZ_CHECK(
      (package.Cover() == nullptr) == (other.package.Cover() == nullptr) &&
          (package.Nav() == nullptr) == (other.package.Nav() == nullptr) &&
          (package.Ncx() == nullptr) == (other.package.Ncx() == nullptr),
      "the cover or a table of contents is found in one order of the ZIP file's entries and not in the other");
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const unsigned choices = input.Byte();
  const bool made = (choices & 1U) == 0;
  std::vector<std::uint8_t> file;
  std::vector<std::uint8_t> reversed;
  std::string texts;
  if (made) {
    bn::fuzz::Input both = input;
    static_cast<void>(both.Number16());
    const std::span<const std::uint8_t> bytes = both.Rest();
    texts.assign(bytes.begin(), bytes.end());
    bn::fuzz::Input again = input;
    reversed = MadeBook(again, choices ^ 0x20U);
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
    if (made) {
      CheckOtherOrder(reading, reversed, first);
    }
  } else {
    BN_FUZZ_CHECK(first.status <= PackageStatus::kUnreadable, "a reading ended with a status there is not");
    BN_FUZZ_CHECK(first.documents == 0 || first.status != PackageStatus::kNoContainer,
                  "a book with no container has documents");
  }

  CheckNames(file, kParserMemoryBytes[(choices >> 3U) & 1U], reading.package, texts);

  const std::size_t used = reading.package.MemoryUsed();
  const std::vector<Answer> answers = CheckPaths(reading);

  // The second pass reuses the same objects. If the first pass succeeded, the
  // second has as much memory in two blocks, and the second block has room for
  // none, some, or all of the manifest's files.
  DivideMemory(reading, first.status == PackageStatus::kOk ? file.size() % (std::size_t{first.manifestItems} + 1) : 0);
  const Said second = ReadPackage(reading, file.size());
  BN_FUZZ_CHECK(second == first, "a second reading of the same book did not say what the first said");
  BN_FUZZ_CHECK(reading.package.MemoryUsed() == used, "a second reading of the same book used other memory");
  BN_FUZZ_CHECK(CheckPaths(reading) == answers, "a path is another chapter or picture after a second reading");
  return 0;
}
