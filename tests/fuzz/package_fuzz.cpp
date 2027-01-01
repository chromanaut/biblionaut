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
//   - the package has found every file that is there: a document whose path
//     is the name of an entry of the ZIP file is present, and is the first
//     entry of that name, and so is the cover, where it is a picture. In a book
//     that the target makes, the package finds the same documents, cover and
//     tables of contents with the ZIP file's entries in the reverse order;
//   - the title, author and language consist of whole characters, with no
//     line end, tab or two spaces in a row;
//   - the book's paths, copied into memory of exactly the size that
//     BookPaths reports (epub/import_sources.h), give each path the chapter
//     and the picture that the package gives it, once the package has
//     forgotten the book's files (ForgetFiles()) and its memory is
//     overwritten; the package then answers for no path, and keeps the cover
//     and the title;
//   - the second reading, in as much memory divided into two blocks, reports
//     what the first reported, uses as much memory, and gives each path the
//     same chapter and picture;
//   - a third reading, of the title and the author alone, needs no memory for
//     the book's files and reads no more from storage in a step. Where the
//     first reading read the whole package file, this one ends well too, and
//     each name that it gives is the one that the first gave. It leaves out
//     only what comes after the end of the first metadata. A cover that it finds
//     is the one that the first found, and it finds one wherever the first did,
//     but for a book whose metadata may name the cover after a picture of the
//     manifest (MayNameTheCoverLate()).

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
  std::vector<std::uint8_t> lentMemory;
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

// Whether the package file may name the cover after it has listed a picture, where
// the reading of the names alone may have no cover. `texts` is the container's text
// and then the package file's, because a container can name itself as the package
// file; it is empty where the target does not know them. The target cannot tell in a
// text of UTF-16, which has zero bytes.
bool MayNameTheCoverLate(std::string_view texts) {
  const std::size_t item = texts.find("item");
  return item == std::string_view::npos || texts.find("meta", item) != std::string_view::npos ||
         texts.find('\0') != std::string_view::npos;
}

// Reads the title, the author and the cover alone, through one file, and compares
// them with what the reading of the whole package gave.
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

// Goes through the directory of the ZIP file, and checks that the package has
// found each entry whose name is the path of a document or of the cover.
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
    // Where the ZIP file has a name twice, in any case, its first entry counts.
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
  // The spine may list a file again. CopyPathHashes() gives such a document
  // the first document's hash, which tells it from the others: it is missing
  // only if a document that lists its file first is.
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
    const std::expected<bn::epub::ZipEntry, ZipStatus> entry = reading.archive.ReadEntry(item.record);
    BN_FUZZ_CHECK(entry.has_value(), "a document's entry cannot be read again");
    const std::expected<std::size_t, ZipStatus> named = bn::epub::ReadZipEntryName(reading.book.entries, *entry, name);
    if (!made) {
      continue;  // In a ZIP file of the input's own bytes, the entry's own header may hold anything.
    }
    BN_FUZZ_CHECK(named && *named <= name.size(), "a document's entry has no name to read back");
    const std::size_t length = *named;
    // That name finds the document again: at this place, or at an earlier
    // place that holds the same file.
    const std::size_t place = package.SpineIndexOf(std::string_view(name.data(), length));
    BN_FUZZ_CHECK(place <= i && spine[place].present && spine[place].record == item.record,
                  "a document is not found, at its first place, by the name of its own entry");
    // So does the name in another case of its ASCII letters.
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
  // A path that is not the book's, and one that is no path.
  BN_FUZZ_CHECK(package.SpineIndexOf("") == Package::kNotInSpine || package.SpineIndexOf("") < spine.size(),
                "a path was found at a place past the last document");
}

// Which chapter and which picture a path is, with whether the chapter is
// linear: 2 where the path is no chapter.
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

// Copies the table of the paths of the book that the package read, has the
// package forget the book's files, and checks that each path has the chapter
// and the picture that the package gave it. A package that has read no book has
// no paths. Returns what the package said of each path.
std::vector<Answer> CheckPaths(Reading& reading) {
  Package& package = reading.package;
  bn::epub::BookPaths paths;
  if (package.Status() != PackageStatus::kOk) {
    BN_FUZZ_CHECK(bn::test::PathsOf(package).empty(), "a package that read no book has paths");
    return {};
  }
  // The name of each entry of the ZIP file, which is the path of every file
  // that the book has, and a few names that are no file's.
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

// Gives the package its memory back for the next reading, with `lentFiles`
// files' worth of it in a block of its own.
void DivideMemory(Reading& reading, std::size_t lentFiles) {
  const std::size_t lentBytes = lentFiles * 16;
  BN_FUZZ_CHECK(lentBytes <= reading.packageMemory.size(), "the manifest of a book that was read is over the memory");
  reading.packageMemory = std::vector<std::uint8_t>(reading.packageMemory.size() - lentBytes, 0xEE);
  reading.lentMemory = std::vector<std::uint8_t>(lentBytes, 0xEE);
  reading.package.UseMemory(reading.packageMemory, reading.lentMemory);
  BN_FUZZ_CHECK(reading.package.Title().empty() && reading.package.Cover() == nullptr,
                "a package given other memory still answered for the book it had read");
}

// Reads the book again, as `reading` read it and `said` reports it, from a ZIP
// file with the same entries in the reverse order, and checks that the package
// finds the same files in it.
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

  // Reads the book again with the same objects, which have all been used once.
  // A book that was read is read again in as much memory in two blocks, the
  // second with room for some or all of the manifest's files.
  DivideMemory(reading, first.status == PackageStatus::kOk ? file.size() % (std::size_t{first.manifestItems} + 1) : 0);
  const Said second = ReadPackage(reading, file.size());
  BN_FUZZ_CHECK(second == first, "a second reading of the same book did not say what the first said");
  BN_FUZZ_CHECK(reading.package.MemoryUsed() == used, "a second reading of the same book used other memory");
  BN_FUZZ_CHECK(CheckPaths(reading) == answers, "a path is another chapter or picture after a second reading");
  return 0;
}
