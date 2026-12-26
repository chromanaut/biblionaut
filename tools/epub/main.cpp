// bn-epub: prints what a book records about itself, read with the code
// that the firmware uses to read it: its title and author, its documents in
// reading order, where its cover and its tables of contents are, and the
// entries of a table of contents.

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/block_file.h"
#include "core/inflate.h"
#include "core/metrics.h"
#include "core/storage.h"
#include "epub/memory_budget.h"
#include "epub/package.h"
#include "epub/package_digest.h"
#include "epub/toc.h"
#include "epub/toc_digest.h"
#include "epub/xml.h"
#include "epub/zip.h"
#include "support/device_budget.h"
#include "support/one_file.h"

namespace {

using bn::core::StorageStatus;
using bn::epub::PackageStatus;
using bn::epub::TocKind;
using bn::epub::TocStatus;
using bn::epub::ZipStatus;

// More than any book needs, so that the memory a book uses is the memory it
// needs. Where BN_DEVICE names a device, the default is instead what that
// device's importer provides the package reader: its budget, and the memory
// that the importer lends it. --memory sets the amount, in one block.
constexpr std::size_t kDefaultMemoryBytes = 256UL * 1024UL;
// The memory the XML parser receives: what a device without PSRAM provides it.
constexpr std::size_t kXmlMemoryBytes = bn::epub::kBudgetWithoutPsram.xmlBytes;

void PrintUsage(const char* program) {
  std::fprintf(stderr,
               "usage: %s info FILE [--memory BYTES]\n"
               "       %s names FILE\n"
               "       %s toc FILE [--nav | --ncx] [--memory BYTES]\n"
               "\n"
               "info reads the package of the EPUB FILE the way the firmware does, and prints:\n"
               "\n"
               "  title, author, language   as the book states them\n"
               "  package                   the path of its package file\n"
               "  manifest                  the number of files it lists\n"
               "  cover                     its cover picture's media type and path, or - for\n"
               "                            none\n"
               "  nav, ncx                  the path of each table of contents, or - for none\n"
               "  spine                     the number of documents in the spine, and then a\n"
               "                            line for each in reading order: + for a document in\n"
               "                            the main flow and - for a non-linear one, its media\n"
               "                            type, and its path (? if it is not in the book)\n"
               "  checksum                  of all of the above (epub/package_digest.h): what\n"
               "                            a device's book check reports for the same book\n"
               "  memory                    the most memory the package reader used, in bytes\n"
               "  cost                      the counters after reading the package\n"
               "\n"
               "names reads only the title and the author, and finds the cover, as the library\n"
               "does for a book that has never been opened, and prints them and the cost.\n"
               "\n"
               "toc also reads the book's table of contents, and prints which kind it read\n"
               "(toc: nav, or toc: ncx), then a line for each entry, with tabs between the\n"
               "fields:\n"
               "\n"
               "  its depth, from 0; the document it links to, by its position in the spine\n"
               "  from 0, or - for none; the place within the document (the id after the\n"
               "  link's #), or - for its start; and its label\n"
               "\n"
               "and then the number of entries, a checksum of them (epub/toc_digest.h), which\n"
               "is what a device's book check reports for the same book, and the counters\n"
               "after reading the package and the table of contents.\n"
               "\n"
               "  --nav, --ncx    read that table of contents, where a book has both. Without\n"
               "                  either, toc reads the nav if the book has one, and the NCX\n"
               "                  if not\n"
               "  --memory BYTES  the memory for the package reader's manifest and spine\n"
               "                  (default: %zu, or what the device that BN_DEVICE names\n"
               "                  provides)\n"
               "\n"
               "In a path or a name, a backslash and any byte below a space are printed as\n"
               "\\xNN. Exits with 0 if it read what was requested, 1 if not.\n",
               program, program, program, kDefaultMemoryBytes);
}

// How much memory the package reader has: its own block, and one lent to it.
struct PackageMemory {
  std::size_t own = 0;
  std::size_t lent = 0;
};

// Text as the tool prints it: the tool writes as its number every byte
// that could confuse a program that reads the output line by line.
std::string Printable(std::string_view text) {
  std::string out;
  for (const char ch : text) {
    const auto byte = static_cast<unsigned char>(ch);
    if (byte < 0x20 || byte == '\\') {
      std::array<char, 8> escaped{};
      std::snprintf(escaped.data(), escaped.size(), "\\x%02X", static_cast<unsigned>(byte));
      out += escaped.data();
    } else {
      out += ch;
    }
  }
  return out;
}

// The path of an entry, read back from the file.
std::string PathOf(bn::core::BlockFile& file, const bn::epub::ZipEntry& entry) {
  std::vector<char> name(65536);
  std::size_t length = 0;
  if (bn::epub::ReadZipEntryName(file, entry, name, length) != ZipStatus::kOk || length > name.size()) {
    return "(unreadable)";
  }
  return Printable(std::string_view(name.data(), length));
}

// The line that says which file the book's cover is.
void PrintCover(const bn::epub::Package& package, bn::core::BlockFile& file) {
  if (package.Cover() != nullptr) {
    std::printf("cover: %s %s\n", bn::epub::MediaTypeName(package.CoverType()), PathOf(file, *package.Cover()).c_str());
  } else {
    std::printf("cover: -\n");
  }
}

// A book opened as the firmware opens one: twice, with its directory found
// and its package read.
struct Book {
  Book(const std::string& path, const PackageMemory& bytes)
      : storage(path), memory(bytes.own), lent(bytes.lent), package(memory, lent) {}

  // Opens the file and reads its package. If either fails, reports why and
  // returns false.
  bool Open(const std::string& path) {
    if (storage.Start() != StorageStatus::kOk ||
        directory.Open(storage, "/zip", bn::core::OpenMode::kRead) != StorageStatus::kOk ||
        entries.Open(storage, "/zip", bn::core::OpenMode::kRead) != StorageStatus::kOk) {
      std::fprintf(stderr, "error: cannot read %s\n", path.c_str());
      return false;
    }
    if (const ZipStatus status = archive.Open(directory); status != ZipStatus::kOk) {
      std::fprintf(stderr, "error: %s: %s\n", path.c_str(), bn::epub::ZipStatusName(status));
      return false;
    }
    const PackageStatus status = package.Read(archive, entries, reader, xml);
    // Record what reading the package cost before printing anything:
    // printing a path reads it back from the file, which costs a read that
    // is not part of reading the package.
    bn::core::DefaultMetrics().FormatLine(cost);
    if (status != PackageStatus::kOk) {
      std::fprintf(stderr, "error: %s: %s\n", path.c_str(), bn::epub::PackageStatusName(status));
      return false;
    }
    return true;
  }

  bn::tools::OneFile storage;
  std::array<std::uint8_t, 4096> directoryBuffer{};
  std::array<std::uint8_t, 4096> entryBuffer{};
  bn::core::BlockFile directory{directoryBuffer};
  bn::core::BlockFile entries{entryBuffer};
  bn::epub::ZipArchive archive;
  std::vector<std::uint8_t> window = std::vector<std::uint8_t>(bn::core::Inflater::kWindowBytes);
  bn::epub::ZipEntryReader reader{window};
  std::vector<std::uint8_t> xmlMemory = std::vector<std::uint8_t>(kXmlMemoryBytes);
  bn::epub::XmlParser xml{xmlMemory};
  std::vector<std::uint8_t> memory;
  std::vector<std::uint8_t> lent;
  bn::epub::Package package;
  std::array<char, 1024> cost{};
};

// A field that the book leaves empty is shown as "-", as is a file that the
// book does not have.
std::string Said(std::string_view text) { return text.empty() ? std::string("-") : Printable(text); }

// Reads the title and the author alone, with one buffer for the directory and
// for the entries, and no memory for the book's files.
int Names(const std::string& path) {
  Book book(path, {});
  if (book.storage.Start() != StorageStatus::kOk ||
      book.directory.Open(book.storage, "/zip", bn::core::OpenMode::kRead) != StorageStatus::kOk) {
    std::fprintf(stderr, "error: cannot read %s\n", path.c_str());
    return 1;
  }
  if (const ZipStatus status = book.archive.Open(book.directory); status != ZipStatus::kOk) {
    std::fprintf(stderr, "error: %s: %s\n", path.c_str(), bn::epub::ZipStatusName(status));
    return 1;
  }
  bn::epub::Package& package = book.package;
  if (package.Begin(book.archive, book.directory, book.reader, book.xml, bn::epub::PackageExtent::kNamesAndCover) ==
      PackageStatus::kOk) {
    while (package.Step()) {
    }
  }
  if (package.Status() != PackageStatus::kOk) {
    std::fprintf(stderr, "error: %s: %s\n", path.c_str(), bn::epub::PackageStatusName(package.Status()));
    return 1;
  }
  bn::core::DefaultMetrics().FormatLine(book.cost);
  std::printf("title: %s\n", Said(package.Title()).c_str());
  std::printf("author: %s\n", Said(package.Author()).c_str());
  PrintCover(package, book.directory);
  std::printf("cost: %s\n", book.cost.data());
  return 0;
}

int Info(const std::string& path, const PackageMemory& bytes) {
  Book book(path, bytes);
  if (!book.Open(path)) {
    return 1;
  }
  const bn::epub::Package& package = book.package;
  bn::core::BlockFile& entries = book.entries;
  // The entries of its documents, which the package leaves in the directory.
  std::vector<bn::epub::ZipEntry> documents(package.Spine().size());
  for (std::size_t i = 0; i < documents.size(); ++i) {
    if (package.Spine()[i].present &&
        book.archive.ReadEntry(package.Spine()[i].record, documents[i]) != ZipStatus::kOk) {
      std::fprintf(stderr, "error: cannot read %s\n", path.c_str());
      return 1;
    }
  }
  const std::expected<std::uint32_t, ZipStatus> checksum = bn::epub::PackageChecksum(package, book.archive);
  if (!checksum) {
    std::fprintf(stderr, "error: cannot read %s\n", path.c_str());
    return 1;
  }
  std::printf("title: %s\n", Said(package.Title()).c_str());
  std::printf("author: %s\n", Said(package.Author()).c_str());
  std::printf("language: %s\n", Said(package.Language()).c_str());
  std::printf("package: %s\n", Printable(package.PackagePath()).c_str());
  std::printf("manifest: %u\n", static_cast<unsigned>(package.ManifestItems()));
  PrintCover(package, entries);
  std::printf("nav: %s\n", package.Nav() != nullptr ? PathOf(entries, *package.Nav()).c_str() : "-");
  std::printf("ncx: %s\n", package.Ncx() != nullptr ? PathOf(entries, *package.Ncx()).c_str() : "-");
  std::printf("spine: %zu\n", package.Spine().size());
  for (std::size_t i = 0; i < documents.size(); ++i) {
    const bn::epub::SpineItem& item = package.Spine()[i];
    std::printf("%c %s %s\n", item.linear ? '+' : '-', bn::epub::MediaTypeName(item.type),
                item.present ? PathOf(entries, documents[i]).c_str() : "?");
  }
  if (package.UnknownSpineItems() != 0) {
    std::printf("unknown: %u\n", static_cast<unsigned>(package.UnknownSpineItems()));
  }
  if (package.CutShort()) {
    std::printf("cut short: the package file has an XML error after its spine\n");
  }
  std::printf("checksum: %08x\n", static_cast<unsigned>(*checksum));
  std::printf("memory: %zu\n", package.MemoryUsed());
  std::printf("cost: %s\n", book.cost.data());
  return 0;
}

// Keeps a line for each entry of a table of contents, to print once the
// tool knows that the table could be read, and computes the checksum of all
// the entries.
class EntryLines final : public bn::epub::TocHandler {
 public:
  bool OnEntry(const bn::epub::TocEntry& entry) noexcept override {
    (void)digest_.OnEntry(entry);
    lines_ += std::to_string(entry.depth) + "\t";
    lines_ += entry.document == bn::epub::Package::kNotInSpine ? "-" : std::to_string(entry.document);
    lines_ += "\t" + (entry.fragment.empty() ? std::string("-") : Printable(entry.fragment)) + "\t";
    lines_ += Printable(entry.label) + "\n";
    return true;
  }
  const std::string& Lines() const noexcept { return lines_; }
  std::uint32_t Checksum() const noexcept { return digest_.Checksum(); }

 private:
  std::string lines_;
  bn::epub::TocDigest digest_;
};

int Toc(const std::string& path, const PackageMemory& bytes, TocKind kind) {
  Book book(path, bytes);
  if (!book.Open(path)) {
    return 1;
  }
  bn::epub::TocReader toc;
  EntryLines lines;
  const TocStatus status = toc.Read(book.package, book.entries, book.reader, book.xml, lines, kind);
  if (status != TocStatus::kOk) {
    std::fprintf(stderr, "error: %s: %s\n", path.c_str(), bn::epub::TocStatusName(status));
    return 1;
  }
  std::array<char, 1024> cost{};
  bn::core::DefaultMetrics().FormatLine(cost);
  std::printf("toc: %s\n%s", bn::epub::TocKindName(toc.Kind()), lines.Lines().c_str());
  std::printf("entries: %u\n", static_cast<unsigned>(toc.Entries()));
  std::printf("checksum: %08x\n", static_cast<unsigned>(lines.Checksum()));
  if (toc.CutShort()) {
    std::printf("cut short: the file has an XML error after these entries\n");
  }
  std::printf("cost: %s\n", cost.data());
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  const std::string command = argc > 1 ? argv[1] : "";
  if (argc < 3 || (command != "info" && command != "names" && command != "toc") || (command == "names" && argc != 3)) {
    PrintUsage(argv[0]);
    return 2;
  }
  if (command == "names") {
    return Names(argv[2]);
  }
  const std::optional<bn::epub::MemoryBudget> budget = bn::tools::DeviceBudget();
  PackageMemory bytes{.own = budget.has_value() ? budget->packageBytes : kDefaultMemoryBytes,
                      .lent = bn::tools::DeviceLentPackageBytes()};
  TocKind kind = TocKind::kBest;
  for (int i = 3; i < argc; ++i) {
    const std::string option = argv[i];
    if (option == "--memory" && i + 1 < argc) {
      char* end = nullptr;
      const unsigned long long asked = std::strtoull(argv[++i], &end, 10);
      if (end == nullptr || *end != '\0' || asked > (1ULL << 30U)) {
        PrintUsage(argv[0]);
        return 2;
      }
      bytes = {.own = static_cast<std::size_t>(asked), .lent = 0};
    } else if (command == "toc" && kind == TocKind::kBest && (option == "--nav" || option == "--ncx")) {
      kind = option == "--nav" ? TocKind::kNav : TocKind::kNcx;
    } else {
      PrintUsage(argv[0]);
      return 2;
    }
  }
  return command == "info" ? Info(argv[2], bytes) : Toc(argv[2], bytes, kind);
}
