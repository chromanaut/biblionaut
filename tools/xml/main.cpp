// bn-xml: reads XML with the same parser that the firmware uses, in the
// same bounded memory, and prints what it found: every event of one file,
// or a line for each XML file of an EPUB.
//
// It writes events one to a line, in a form designed for comparison with
// another parser's reading of the same document:
//
//   (name          an element begins
//   Aname value    one of its attributes, in the order they were written
//   )name          an element ends
//   -text          text, all that comes between two other events as one line
//   &name          a reference to an entity that was not expanded
//
// with a backslash, a line end, a tab and a carriage return in text and
// values written as \\, \n, \t and \r.

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/block_file.h"
#include "core/checksum.h"
#include "core/inflate.h"
#include "core/storage.h"
#include "epub/xml.h"
#include "epub/xml_digest.h"
#include "epub/zip.h"
#include "support/one_file.h"

namespace {

using bn::core::StorageStatus;
using bn::epub::XmlParser;
using bn::epub::XmlStatus;
using bn::epub::ZipStatus;

// Far more than a device would provide the parser, so that the memory a
// document uses is the memory it needs, not a limit it reached, and so that
// the parser shortens no token of a megabyte or less. --memory sets a
// smaller amount.
constexpr std::size_t kDefaultMemoryBytes = 8UL * 1024UL * 1024UL;

void PrintUsage(const char* program) {
  std::fprintf(stderr,
               "usage: %s events FILE [--memory BYTES] [--repair]\n"
               "       %s book FILE [--memory BYTES] [--repair]\n"
               "\n"
               "Reads XML the way the firmware does.\n"
               "\n"
               "  events  prints what the parser finds in the XML file FILE, one event per line:\n"
               "            (name   an element begins        )name   it ends\n"
               "            Aname value   an attribute       -text   text\n"
               "            &name   an entity that was not expanded\n"
               "  book    parses every XML file in the EPUB (or other ZIP file) FILE, that is,\n"
               "          every file whose name ends in .xhtml .html .htm .xml .opf or .ncx,\n"
               "          and prints a line for each: the parser's status, the checksum\n"
               "          (CRC-32) of its events as `events` would print them, the number of\n"
               "          events, the most memory the parser used, the line where the parser\n"
               "          stopped, and the file's name; and at the end the totals for all the\n"
               "          files, with the number and the checksum of all their events\n"
               "          concatenated, which is what the firmware's book check reports\n"
               "\n"
               "  --memory BYTES  the memory for the parser (default: %zu)\n"
               "  --repair        repairs the mistakes that books commonly make in XHTML, as\n"
               "                  the importer does for a chapter: in FILE, or with `book` in\n"
               "                  each file whose name ends in .xhtml .html or .htm, and\n"
               "                  reports how many it repaired\n"
               "\n"
               "Exits with 0 if every document was XML, 1 if not or if something could not be\n"
               "read.\n",
               program, program, kDefaultMemoryBytes);
}

// Receives the events and writes them out as lines, or only counts them
// and computes their checksum.
class EventWriter final : public bn::epub::XmlHandler {
 public:
  explicit EventWriter(bool print) : print_(print) {}

  void OnStartElement(std::string_view name, const bn::epub::XmlAttributes& attributes) noexcept override {
    FlushText();
    line_ = "(";
    line_ += name;
    Emit();
    for (std::size_t i = 0; i < attributes.Count(); ++i) {
      line_ = "A";
      line_ += attributes.Name(i);
      line_ += ' ';
      AppendEscaped(attributes.Value(i));
      Emit();
    }
  }
  void OnEndElement(std::string_view name) noexcept override {
    FlushText();
    line_ = ")";
    line_ += name;
    Emit();
  }
  void OnText(std::string_view text) noexcept override { text_ += text; }
  void OnEntity(std::string_view name) noexcept override {
    FlushText();
    line_ = "&";
    line_ += name;
    Emit();
  }

  // Call when the document ends: text may still be pending.
  void Finish() noexcept { FlushText(); }

  std::uint32_t Checksum() const noexcept { return checksum_; }
  std::uint32_t Events() const noexcept { return events_; }

 private:
  void FlushText() noexcept {
    if (text_.empty()) {
      return;
    }
    line_ = "-";
    AppendEscaped(text_);
    text_.clear();
    Emit();
  }
  void AppendEscaped(std::string_view raw) {
    for (const char ch : raw) {
      switch (ch) {
        case '\\':
          line_ += "\\\\";
          break;
        case '\n':
          line_ += "\\n";
          break;
        case '\t':
          line_ += "\\t";
          break;
        case '\r':
          line_ += "\\r";
          break;
        default:
          line_ += ch;
      }
    }
  }
  void Emit() noexcept {
    line_ += '\n';
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): characters as the bytes they are.
    checksum_ = bn::core::Crc32({reinterpret_cast<const std::uint8_t*>(line_.data()), line_.size()}, checksum_);
    ++events_;
    if (print_) {
      std::fwrite(line_.data(), 1, line_.size(), stdout);
    }
  }

  bool print_;
  std::string line_;
  std::string text_;
  std::uint32_t checksum_ = 0;
  std::uint32_t events_ = 0;
};

// Passes every event to two digests: one for the current document, and one
// for all the documents of a book.
struct Both final : public bn::epub::XmlHandler {
  void OnStartElement(std::string_view name, const bn::epub::XmlAttributes& attributes) noexcept override {
    one.OnStartElement(name, attributes);
    all.OnStartElement(name, attributes);
  }
  void OnEndElement(std::string_view name) noexcept override {
    one.OnEndElement(name);
    all.OnEndElement(name);
  }
  void OnText(std::string_view text) noexcept override {
    one.OnText(text);
    all.OnText(text);
  }
  void OnEntity(std::string_view name) noexcept override {
    one.OnEntity(name);
    all.OnEntity(name);
  }
  bn::epub::XmlEventDigest one;
  bn::epub::XmlEventDigest all;
};

// A whole file on the computer, as a source of bytes.
class FileSource final : public bn::core::ByteSource {
 public:
  explicit FileSource(std::FILE* file) : file_(file) {}
  [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override {
    const std::size_t read = std::fread(dst.data(), 1, dst.size(), file_);
    return read == 0 && std::ferror(file_) != 0 ? kError : static_cast<std::ptrdiff_t>(read);
  }

 private:
  std::FILE* file_;
};

// Reports on stderr that the parser shortened tokens of the document it has
// just parsed, if it did.
void ReportShortened(const XmlParser& parser, const std::string& name) {
  if (parser.TokensShortened() > 0) {
    std::fprintf(stderr, "note: %s: %u tokens shortened to the %zu bytes that the parser's memory has room for\n",
                 name.c_str(), static_cast<unsigned>(parser.TokensShortened()), parser.MostTokenBytes());
  }
}

// Reads a whole document, repaired as `repairs` says.
XmlStatus Parse(XmlParser& parser, bn::core::ByteSource& source, bn::epub::XmlHandler& handler,
                bn::epub::XmlRepairs repairs) {
  if (const XmlStatus begun = parser.Begin(source, handler, XmlParser::kAllTags, repairs); begun != XmlStatus::kOk) {
    return begun;
  }
  while (parser.Step()) {
  }
  return parser.Status();
}

// Reports on stderr how many mistakes the parser repaired in the document it
// has just parsed, if any.
void ReportRepaired(const XmlParser& parser, const std::string& name) {
  if (parser.Repairs() > 0) {
    std::fprintf(stderr, "note: %s: %u mistakes repaired\n", name.c_str(), static_cast<unsigned>(parser.Repairs()));
  }
}

int Events(const std::string& path, std::size_t memoryBytes, bn::epub::XmlRepairs repairs) {
  std::FILE* file = std::fopen(path.c_str(), "rb");
  if (file == nullptr) {
    std::fprintf(stderr, "error: cannot read %s\n", path.c_str());
    return 1;
  }
  std::vector<std::uint8_t> memory(memoryBytes);
  XmlParser parser(memory);
  EventWriter writer(true);
  FileSource source(file);
  const XmlStatus status = Parse(parser, source, writer, repairs);
  writer.Finish();
  std::fclose(file);
  std::fflush(stdout);
  if (status != XmlStatus::kOk) {
    std::fprintf(stderr, "error: %s: %s at line %u, byte %u (expat's error %d)\n", path.c_str(),
                 bn::epub::XmlStatusName(status), static_cast<unsigned>(parser.Line()),
                 static_cast<unsigned>(parser.ByteOffset()), parser.ErrorCode());
    return 1;
  }
  std::fprintf(stderr, "%u events, checksum %08x, %zu bytes of memory used\n", static_cast<unsigned>(writer.Events()),
               static_cast<unsigned>(writer.Checksum()), parser.Memory().HighWaterSinceReset());
  ReportShortened(parser, path);
  ReportRepaired(parser, path);
  return 0;
}

// A name as the tool prints it: the tool writes as its number every byte
// that could confuse a program that reads the output line by line.
std::string Printable(std::string_view name) {
  std::string out;
  for (const char ch : name) {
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

int Book(const std::string& path, std::size_t memoryBytes, bool repair) {
  bn::tools::OneFile storage(path);
  std::array<std::uint8_t, 4096> directoryBuffer{};
  std::array<std::uint8_t, 4096> entryBuffer{};
  bn::core::BlockFile directory{directoryBuffer};
  bn::core::BlockFile entries{entryBuffer};
  bn::epub::ZipArchive archive;
  if (storage.Start() != StorageStatus::kOk ||
      directory.Open(storage, "/zip", bn::core::OpenMode::kRead) != StorageStatus::kOk ||
      entries.Open(storage, "/zip", bn::core::OpenMode::kRead) != StorageStatus::kOk) {
    std::fprintf(stderr, "error: cannot read %s\n", path.c_str());
    return 1;
  }
  if (const ZipStatus status = archive.Open(directory); status != ZipStatus::kOk) {
    std::fprintf(stderr, "error: %s: %s\n", path.c_str(), bn::epub::ZipStatusName(status));
    return 1;
  }
  std::vector<std::uint8_t> window(bn::core::Inflater::kWindowBytes);
  bn::epub::ZipEntryReader reader{window};
  std::vector<std::uint8_t> memory(memoryBytes);
  XmlParser parser(memory);
  std::vector<char> name(65536);

  const auto start = std::chrono::steady_clock::now();
  bn::epub::ZipArchive::Cursor cursor;
  std::uint32_t documents = 0;
  std::uint32_t failed = 0;
  std::uint64_t bytes = 0;
  std::size_t mostMemory = 0;
  // The events of every document, one after another.
  Both both;
  for (;;) {
    bn::epub::ZipEntry entry;
    const ZipStatus next = archive.Next(cursor, entry, name);
    if (next == ZipStatus::kEnd) {
      break;
    }
    if (next != ZipStatus::kOk && next != ZipStatus::kUnsupported) {
      std::fprintf(stderr, "error: %s: cannot read the ZIP directory: %s\n", path.c_str(),
                   bn::epub::ZipStatusName(next));
      return 1;
    }
    const std::string_view entryName(name.data(), entry.nameLength);
    if (!bn::epub::HasXmlFileEnding(entryName)) {
      continue;
    }
    ++documents;
    if (next != ZipStatus::kOk || reader.Open(entries, entry) != ZipStatus::kOk) {
      std::printf("unreadable -------- %8u %8u %6u %s\n", 0U, 0U, 0U, Printable(entryName).c_str());
      ++failed;
      continue;
    }
    both.one.Reset();
    const bool page = entryName.ends_with(".xhtml") || entryName.ends_with(".html") || entryName.ends_with(".htm");
    const XmlStatus status =
        Parse(parser, reader, both, repair && page ? bn::epub::XmlRepairs::kHtml : bn::epub::XmlRepairs::kNone);
    both.one.EndDocument();
    both.all.EndDocument();
    const bn::epub::XmlEventDigest& writer = both.one;
    // A document that the parser accepted may still have failed to read
    // correctly from the ZIP file.
    const bool readWell = status != XmlStatus::kOk || reader.Status() == ZipStatus::kOk;
    bytes += entry.size;
    // Each document starts with all of the parser's memory free again.
    const std::size_t used = parser.Memory().HighWaterSinceReset();
    mostMemory = std::max(mostMemory, used);
    std::string how = bn::epub::XmlStatusName(status);
    if (!readWell) {
      how = "unreadable";
    }
    for (char& ch : how) {
      ch = ch == ' ' ? '-' : ch;
    }
    std::printf("%s %08x %8u %8zu %6u %s\n", how.c_str(), static_cast<unsigned>(writer.Checksum()),
                static_cast<unsigned>(writer.Events()), used, static_cast<unsigned>(parser.Line()),
                Printable(entryName).c_str());
    ReportShortened(parser, Printable(entryName));
    ReportRepaired(parser, Printable(entryName));
    if (status != XmlStatus::kOk || !readWell) {
      ++failed;
    }
  }
  const double milliseconds =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  std::printf(
      "%u documents, %u failed; %u events, checksum of all %08x; %llu bytes of XML in %.1f ms; "
      "most memory used by one: %zu\n",
      static_cast<unsigned>(documents), static_cast<unsigned>(failed), static_cast<unsigned>(both.all.Events()),
      static_cast<unsigned>(both.all.Checksum()), static_cast<unsigned long long>(bytes), milliseconds, mostMemory);
  return failed == 0 ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
  const std::string command = argc > 1 ? argv[1] : "";
  std::size_t memoryBytes = kDefaultMemoryBytes;
  bool repair = false;
  if (argc < 3) {
    PrintUsage(argc > 0 ? argv[0] : "bn-xml");
    return 2;
  }
  for (int at = 3; at < argc; ++at) {
    if (std::strcmp(argv[at], "--repair") == 0) {
      repair = true;
      continue;
    }
    if (std::strcmp(argv[at], "--memory") == 0 && at + 1 < argc) {
      char* end = nullptr;
      const unsigned long long asked = std::strtoull(argv[at + 1], &end, 10);
      if (end == nullptr || *end != '\0' || asked == 0 || asked > (1ULL << 30U)) {
        PrintUsage(argv[0]);
        return 2;
      }
      memoryBytes = static_cast<std::size_t>(asked);
      ++at;
      continue;
    }
    PrintUsage(argv[0]);
    return 2;
  }
  if (command == "events") {
    return Events(argv[2], memoryBytes, repair ? bn::epub::XmlRepairs::kHtml : bn::epub::XmlRepairs::kNone);
  }
  if (command == "book") {
    return Book(argv[2], memoryBytes, repair);
  }
  PrintUsage(argv[0]);
  return 2;
}
