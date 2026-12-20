// bn-jpeg: reads JPEG pictures with the JPEG reader that the firmware uses,
// and prints what it decoded: for one file, its header, or its rows as
// gray; for an EPUB, a line for each JPEG in it.
//
// For a picture that it reads to the end, the tool prints one line:
//
//   STATUS CRC WIDTH HEIGHT KIND REDUCTION ROWS ROOM PASSED SCANS JUNK
//
// where STATUS is how the reading ended ("ok", or what went wrong, with a
// hyphen for a space: "bad-data"). CRC is the CRC-32, in hex, of the rows
// of gray that JpegReader produced, one after another. WIDTH, HEIGHT and
// KIND are the header's fields ("-" for each if the header was not read;
// KIND with a hyphen for a space, "progressive-4:2:0"). REDUCTION is how
// many times smaller in each direction JpegReader read the picture (1, 2,
// 4 or 8). ROWS is how many rows JpegReader produced. ROOM is how much
// memory the rows need at that reduction (what a caller would have to
// provide JpegReader). PASSED is how many marker segments JpegReader
// skipped, SCANS how many scans it skipped, and JUNK how many bytes between
// segments were not a marker. For an EPUB each line ends with the entry's
// name, and a last line states the totals.
//
// The tool reads a progressive picture by every scan that holds Y, as the
// firmware does when it has the picture in a file of its own, unless the
// command says `--scans first`. The line for such a picture goes on with
//
//   scans DECODED LEFT-OUT
//
// which are how many scans JpegReader decoded in step, and how many scans
// that hold Y it left out for lack of room.
//
// Given a new size, `read` reads the picture at the reduction that the
// firmware would choose for that size, unless the command specifies one, and
// also passes the rows through the scaler. CRC and ROWS then describe the
// new picture, and the line ends with
//
//   scaled NEWWIDTH NEWHEIGHT

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/block_file.h"
#include "core/byte_source.h"
#include "core/byte_store.h"
#include "core/checksum.h"
#include "core/inflate.h"
#include "core/storage.h"
#include "core/text.h"
#include "draw/jpeg.h"
#include "draw/scale.h"
#include "epub/zip.h"
#include "support/one_file.h"

namespace {

using bn::core::StorageStatus;
using bn::draw::JpegReader;
using bn::draw::JpegReduction;
using bn::draw::JpegScans;
using bn::draw::JpegStatus;
using bn::draw::Scaler;
using bn::draw::ScaleStatus;
using bn::epub::ZipStatus;

// The most memory for rows that this tool provides JpegReader: the tool
// reports a picture that needs more as having no room.
constexpr std::uint64_t kMostRoom = 268435456;

void PrintUsage(const char* program) {
  std::fprintf(stderr,
               "usage: %s read FILE [--pieces BYTES] [--rows BYTES] [--reduce N] [--width W] [--height H]\n"
               "                    [--scans first|all] [--scan-room BYTES] [--out PICTURE]\n"
               "       %s header FILE\n"
               "       %s book FILE [--rows BYTES] [--reduce N] [--scans first|all] [--scan-room BYTES]\n"
               "\n"
               "Reads JPEG pictures the way the firmware does.\n"
               "\n"
               "  read    reads the picture in FILE to its end, and prints a line:\n"
               "              STATUS CRC WIDTH HEIGHT KIND REDUCTION ROWS ROOM PASSED SCANS JUNK\n"
               "          the status that the reading ended with; the CRC-32 of the gray rows\n"
               "          that the JPEG reader produced, one after another; the header's fields;\n"
               "          the reduction it decoded at; the number of rows it produced; the\n"
               "          memory its rows need; the number of marker segments and of scans it\n"
               "          skipped; and how many bytes between segments were not a marker\n"
               "\n"
               "  --pieces BYTES  pass the file to the JPEG reader BYTES bytes at a time\n"
               "                  (default: 4096, as the card's driver does)\n"
               "  --rows BYTES    allocate BYTES bytes for the JPEG reader's rows (default: as\n"
               "                  many as the picture needs, if that is no more than 256 MB)\n"
               "  --reduce N      decode the picture N times smaller in each direction: 1, 2,\n"
               "                  4 or 8 (default: 1, or, with --width or --height, the\n"
               "                  reduction that the firmware would choose for the new size;\n"
               "                  the JPEG reader always decodes a progressive picture at 8\n"
               "                  when it reads only the picture's first scan)\n"
               "  --scans WHICH   read a progressive picture by every scan that holds Y (all,\n"
               "                  the default), or by its first scan alone (first). By every\n"
               "                  scan, the tool reads the whole file into memory first, the\n"
               "                  line ends with `scans DECODED LEFT-OUT`, and --pieces does not\n"
               "                  apply\n"
               "  --scan-room BYTES  allocate BYTES bytes for what the JPEG reader records of\n"
               "                  a progressive picture's scans (default: enough for 16 scans)\n"
               "  --width W       scale the picture to W pixels wide, and\n"
               "  --height H      H pixels high, with the firmware's scaler; given only one of\n"
               "                  them, the tool keeps the picture's aspect ratio. The CRC, ROWS\n"
               "                  and the PGM file then describe the scaled picture, and the\n"
               "                  line ends with `scaled W H`\n"
               "  --out PICTURE   write the rows to PICTURE as a PGM file, one byte per pixel\n"
               "\n"
               "  header  reads only the header of the picture in FILE, with no memory for\n"
               "          rows, as a book's importer does, and prints a line:\n"
               "              STATUS WIDTH HEIGHT KIND BYTES\n"
               "          where BYTES is the number of bytes that the JPEG reader read from\n"
               "          the file\n"
               "\n"
               "  book    reads every JPEG in the EPUB (or ZIP) FILE, one entry at a time, as\n"
               "          `read` does (at full size, or N times smaller with --reduce), and\n"
               "          prints a line for each, followed by the entry's name; then it prints\n"
               "          a line of totals\n"
               "\n"
               "Exits with 0 if the JPEG reader read every picture to its end, 1 if it did not\n"
               "or if a file cannot be read or written, and 2 if the command line is invalid.\n",
               program, program, program);
}

// A name as one word.
std::string Word(std::string_view name) {
  std::string word(name);
  std::replace(word.begin(), word.end(), ' ', '-');
  return word;
}

std::string Escaped(std::string_view raw) {
  std::string out;
  for (const char ch : raw) {
    if (ch == '\n') {
      out += "\\n";
    } else if (ch == '\t') {
      out += "\\t";
    } else if (ch == '\r') {
      out += "\\r";
    } else if (ch == '\\') {
      out += "\\\\";
    } else {
      out += ch;
    }
  }
  return out;
}

// Returns at most `piece` bytes per call, and counts the bytes it has
// returned.
class Pieces final : public bn::core::ByteSource {
 public:
  Pieces(bn::core::ByteSource& source, std::size_t piece) : source_(source), piece_(std::max<std::size_t>(piece, 1)) {}

  [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override {
    const std::ptrdiff_t read = source_.Read(dst.first(std::min(dst.size(), piece_)));
    if (read > 0) {
      taken_ += static_cast<std::size_t>(read);
    }
    return read;
  }

  std::size_t Taken() const { return taken_; }

 private:
  bn::core::ByteSource& source_;
  std::size_t piece_;
  std::size_t taken_ = 0;
};

// Keeps the rows, and their checksum.
class Rows final : public bn::draw::RowSink {
 public:
  explicit Rows(bool keep) : keep_(keep) {}

  void Row(std::uint32_t /*y*/, std::span<const std::uint8_t> gray) noexcept override {
    crc_ = bn::core::Crc32(gray, crc_);
    if (keep_) {
      pixels_.insert(pixels_.end(), gray.begin(), gray.end());
    }
  }

  std::uint32_t Crc() const { return crc_; }
  const std::vector<std::uint8_t>& Pixels() const { return pixels_; }

 private:
  bool keep_;
  std::uint32_t crc_ = 0;
  std::vector<std::uint8_t> pixels_;
};

// A requested size; 0 for a side that was not requested.
struct Size {
  std::uint32_t width = 0;
  std::uint32_t height = 0;

  bool Asked() const { return width > 0 || height > 0; }
};

struct Result {
  JpegStatus status = JpegStatus::kOk;
  // The size the picture was scaled to, if it was.
  Size scaled;
  bool headerKnown = false;
  bn::draw::JpegHeader header;
  JpegReduction reduction = JpegReduction::kNone;
  std::uint32_t width = 0;  // As read, at the reduction.
  std::uint32_t crc = 0;
  std::uint32_t rows = 0;
  std::uint64_t room = 0;
  std::uint32_t passed = 0;
  std::uint32_t scans = 0;
  std::uint32_t junk = 0;
  // A progressive picture read by every scan: the scans decoded and left out.
  bool everyScan = false;
  std::uint32_t scansDecoded = 0;
  std::uint32_t scansLeftOut = 0;
};

std::string Line(const Result& result) {
  std::array<char, 200> text{};
  if (!result.headerKnown) {
    std::snprintf(text.data(), text.size(), "%s %08x - - - - 0 0 %u %u %u",
                  Word(bn::draw::JpegStatusName(result.status)).c_str(), static_cast<unsigned>(result.crc),
                  static_cast<unsigned>(result.passed), static_cast<unsigned>(result.scans),
                  static_cast<unsigned>(result.junk));
  } else {
    std::snprintf(text.data(), text.size(), "%s %08x %u %u %s %u %u %llu %u %u %u",
                  Word(bn::draw::JpegStatusName(result.status)).c_str(), static_cast<unsigned>(result.crc),
                  static_cast<unsigned>(result.header.width), static_cast<unsigned>(result.header.height),
                  Word(bn::draw::JpegKindName(result.header)).c_str(), unsigned{std::to_underlying(result.reduction)},
                  static_cast<unsigned>(result.rows), static_cast<unsigned long long>(result.room),
                  static_cast<unsigned>(result.passed), static_cast<unsigned>(result.scans),
                  static_cast<unsigned>(result.junk));
  }
  std::string line = text.data();
  if (result.everyScan) {
    line += " scans " + std::to_string(result.scansDecoded) + " " + std::to_string(result.scansLeftOut);
  }
  if (result.scaled.Asked()) {
    line += " scaled " + std::to_string(result.scaled.width) + " " + std::to_string(result.scaled.height);
  }
  return line;
}

// The size to scale a picture to: the requested size, where a side that
// was not requested keeps the picture's shape, rounded to the nearest pixel
// and at least one pixel.
Size NewSize(const bn::draw::JpegHeader& header, Size asked) {
  Size size = asked;
  if (size.width == 0) {
    size.width = static_cast<std::uint32_t>(std::max<std::uint64_t>(
        1, ((std::uint64_t{asked.height} * header.width * 2) + header.height) / (std::uint64_t{header.height} * 2)));
  } else if (size.height == 0) {
    size.height = static_cast<std::uint32_t>(std::max<std::uint64_t>(
        1, ((std::uint64_t{asked.width} * header.height * 2) + header.width) / (std::uint64_t{header.width} * 2)));
  }
  return size;
}

// How a command reads its pictures.
struct How {
  std::size_t pieces = 4096;
  std::size_t rowLimit = 0;
  unsigned reduce = 0;  // 0 lets ReadPicture() choose the reduction.
  JpegScans scans = JpegScans::kAll;
  // Enough for kMostScans scans, each with four tables of its own, and for
  // the averages of the widest picture.
  std::size_t scanRoom = 1048576;
};

// Reads the picture that `open` returns a source for, twice: once for its
// header, to learn what its rows need, and once to its end. It calls `open`
// once for each reading. To read a progressive picture by every scan, the
// second reading copies the whole picture into memory first, as the firmware
// copies it into a file.
template <typename Open>
Result ReadPicture(Open open, const How& how, Size asked, Rows& rows) {
  const std::size_t rowLimit = how.rowLimit;
  const unsigned reduce = how.reduce;
  Result result;
  {
    JpegReader peek({});
    bn::core::ByteSource* source = open();
    if (source == nullptr) {
      result.status = JpegStatus::kSourceFailed;
      return result;
    }
    peek.Read(*source, nullptr);
    result.headerKnown = peek.HeaderKnown();
    result.header = peek.Header();
  }
  if (asked.Asked() && result.headerKnown && result.header.width > 0 && result.header.height > 0) {
    result.scaled = NewSize(result.header, asked);
  }
  result.everyScan = how.scans == JpegScans::kAll && result.headerKnown && result.header.progressive;
  const JpegScans scans = result.everyScan ? JpegScans::kAll : JpegScans::kFirst;
  JpegReduction reduction = static_cast<JpegReduction>(reduce == 0 ? 1 : reduce);
  if (reduce == 0 && result.scaled.Asked()) {
    reduction = JpegReader::ReductionFor(result.header, result.scaled.width, result.scaled.height, scans);
  }
  result.reduction = JpegReader::ReductionTaken(result.header, reduction, scans);
  result.room = result.headerKnown ? JpegReader::RowBytesFor(result.header, reduction, scans) : 0;
  // As much as the picture needs, or the amount given; none if that is more
  // than kMostRoom, and JpegReader then reports that it has no room.
  const std::uint64_t wanted = rowLimit > 0 ? rowLimit : result.room;
  std::vector<std::uint8_t> rowMemory(wanted <= kMostRoom ? static_cast<std::size_t>(wanted) : 0);
  std::vector<std::uint8_t> scanMemory(result.everyScan ? how.scanRoom : 0);
  JpegReader reader(rowMemory, scanMemory);
  bn::core::ByteSource* source = open();
  if (source == nullptr) {
    result.status = JpegStatus::kSourceFailed;
    return result;
  }
  Pieces piecewise(*source, how.pieces);
  std::vector<std::uint8_t> whole;
  if (result.everyScan) {
    std::array<std::uint8_t, 4096> piece{};
    for (;;) {
      const std::ptrdiff_t read = source->Read(piece);
      if (read < 0) {
        result.status = JpegStatus::kSourceFailed;
        return result;
      }
      if (read == 0) {
        break;
      }
      whole.insert(whole.end(), piece.begin(), piece.begin() + read);
    }
  }
  bn::core::MemoryByteStore store(whole);
  // To scale the picture, JpegReader's rows pass through the scaler on
  // their way to `rows`.
  const std::uint32_t scaledWidth = std::min(result.scaled.width, Scaler::kMaxSide);
  std::vector<std::uint32_t> sums(Scaler::SumsFor(scaledWidth));
  std::vector<std::uint8_t> scaledRow(scaledWidth);
  Scaler scaler(sums, scaledRow);
  bn::draw::RowSink* sink = &rows;
  if (result.scaled.Asked()) {
    const ScaleStatus begun = scaler.Begin(JpegReader::WidthAt(result.header, reduction, scans),
                                           JpegReader::HeightAt(result.header, reduction, scans), result.scaled.width,
                                           result.scaled.height, rows);
    if (begun != ScaleStatus::kOk) {
      std::fprintf(stderr, "error: cannot scale to %ux%u: %s\n", static_cast<unsigned>(result.scaled.width),
                   static_cast<unsigned>(result.scaled.height), bn::draw::ScaleStatusName(begun));
      result.status = JpegStatus::kNoRoom;
      return result;
    }
    sink = &scaler;
  }
  if (result.everyScan) {
    reader.Begin(store, sink, reduction, JpegScans::kAll);
  } else {
    reader.Begin(piecewise, sink, reduction);
  }
  // After each step of JpegReader, the last one included, the loop takes
  // from the scaler the new rows that the step made ready.
  bool more = true;
  while (more) {
    more = reader.Step();
    while (scaler.Step()) {
    }
  }
  result.status = reader.Status();
  result.headerKnown = reader.HeaderKnown();
  result.header = reader.Header();
  result.width = reader.Width();
  result.crc = rows.Crc();
  result.rows = result.scaled.Asked() ? scaler.RowsGiven() : reader.RowsGiven();
  result.passed = reader.SegmentsPassedOver();
  result.scans = reader.ScansPassedOver();
  result.junk = reader.JunkBytes();
  result.scansDecoded = reader.ScansRecorded();
  result.scansLeftOut = reader.ScansLeftOut();
  return result;
}

bool WritePgm(const std::string& path, std::size_t width, std::size_t height, const std::vector<std::uint8_t>& pixels) {
  std::FILE* out = std::fopen(path.c_str(), "wb");
  if (out == nullptr) {
    return false;
  }
  std::fprintf(out, "P5\n%zu %zu\n255\n", width, height);
  // With no rows there is nothing to write, and no memory to point at.
  const bool written = pixels.empty() || std::fwrite(pixels.data(), 1, pixels.size(), out) == pixels.size();
  return std::fclose(out) == 0 && written;
}

// A file on the computer, opened to be read as files on the card are.
class FileOnDisk {
 public:
  explicit FileOnDisk(const std::string& path) : storage_(path), file_(buffer_) {}

  bn::core::ByteSource* Open() {
    file_.Close();
    if (!started_) {
      started_ = storage_.Start() == StorageStatus::kOk;
    }
    if (!started_ || file_.Open(storage_, "/jpeg", bn::core::OpenMode::kRead) != StorageStatus::kOk) {
      return nullptr;
    }
    return &file_;
  }

 private:
  bn::tools::OneFile storage_;
  std::array<std::uint8_t, 4096> buffer_{};
  bn::core::BlockFile file_;
  bool started_ = false;
};

int Read(const std::string& path, const How& how, Size asked, const std::string& out) {
  FileOnDisk file(path);
  if (file.Open() == nullptr) {
    std::fprintf(stderr, "error: cannot read %s\n", path.c_str());
    return 1;
  }
  Rows rows(!out.empty());
  const Result result = ReadPicture([&] { return file.Open(); }, how, asked, rows);
  std::printf("%s\n", Line(result).c_str());
  const std::uint32_t width = result.scaled.Asked() ? result.scaled.width : result.width;
  if (!out.empty() && !WritePgm(out, result.headerKnown ? width : 0, result.rows, rows.Pixels())) {
    std::fprintf(stderr, "error: cannot write %s\n", out.c_str());
    return 1;
  }
  return result.status == JpegStatus::kOk ? 0 : 1;
}

int Header(const std::string& path) {
  FileOnDisk file(path);
  bn::core::ByteSource* source = file.Open();
  if (source == nullptr) {
    std::fprintf(stderr, "error: cannot read %s\n", path.c_str());
    return 1;
  }
  Pieces counted(*source, 4096);
  JpegReader reader({});
  const JpegStatus status = reader.Read(counted, nullptr);
  if (reader.HeaderKnown()) {
    const bn::draw::JpegHeader& header = reader.Header();
    std::printf("%s %u %u %s %zu\n", Word(bn::draw::JpegStatusName(status)).c_str(),
                static_cast<unsigned>(header.width), static_cast<unsigned>(header.height),
                Word(bn::draw::JpegKindName(header)).c_str(), counted.Taken());
  } else {
    std::printf("%s - - - %zu\n", Word(bn::draw::JpegStatusName(status)).c_str(), counted.Taken());
  }
  return status == JpegStatus::kOk ? 0 : 1;
}

bool HasEnding(std::string_view name, std::string_view ending) {
  return name.size() > ending.size() && bn::core::EndsWithButForCase(name, ending);
}

bool HasJpegEnding(std::string_view name) { return HasEnding(name, ".jpg") || HasEnding(name, ".jpeg"); }

int Book(const std::string& path, const How& how) {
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
  std::vector<std::uint8_t> zipWindow(bn::core::Inflater::kWindowBytes);
  bn::epub::ZipEntryReader entryReader{zipWindow};
  std::vector<char> name(65536);
  bn::epub::ZipArchive::Cursor cursor;
  std::uint32_t files = 0;
  std::uint32_t failed = 0;
  std::uint64_t bytes = 0;
  std::uint64_t pixels = 0;
  std::uint64_t mostRoom = 0;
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
    const std::string_view entryName(name.data(), std::min<std::size_t>(entry.nameLength, name.size()));
    if (!HasJpegEnding(entryName)) {
      continue;
    }
    ++files;
    bool opened = next == ZipStatus::kOk;
    Rows rows(false);
    const Result result = ReadPicture(
        [&]() -> bn::core::ByteSource* {
          opened = opened && entryReader.Open(entries, entry) == ZipStatus::kOk;
          return opened ? &entryReader : nullptr;
        },
        how, Size{}, rows);
    // If a picture stopped where its entry could not be read further, the
    // fault is the ZIP file's, and the tool reports the entry as unreadable.
    const bool entryFailed = !opened || entryReader.Status() != ZipStatus::kOk;
    if (result.status != JpegStatus::kOk || entryFailed) {
      ++failed;
    }
    bytes += entry.size;
    if (result.headerKnown) {
      pixels += std::uint64_t{result.header.width} * result.header.height;
      mostRoom = std::max(mostRoom, result.room);
    }
    std::printf("%s %s\n", (entryFailed ? std::string("unreadable") : Line(result)).c_str(),
                Escaped(entryName).c_str());
  }
  std::printf("jpeg_files=%u jpeg_failed=%u jpeg_bytes=%llu jpeg_pixels=%llu jpeg_most_room=%llu\n",
              static_cast<unsigned>(files), static_cast<unsigned>(failed), static_cast<unsigned long long>(bytes),
              static_cast<unsigned long long>(pixels), static_cast<unsigned long long>(mostRoom));
  return failed == 0 ? 0 : 1;
}

bool Number(const char* text, std::size_t& value) {
  char* end = nullptr;
  const unsigned long long parsed = std::strtoull(text, &end, 10);
  if (end == text || *end != '\0') {
    return false;
  }
  value = static_cast<std::size_t>(parsed);
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  const std::string command = argc > 1 ? argv[1] : "";
  if (argc < 3) {
    PrintUsage(argv[0]);
    return 2;
  }
  const std::string path = argv[2];
  std::size_t pieces = 4096;
  std::size_t rowLimit = 0;
  std::size_t reduce = 0;
  std::size_t width = 0;
  std::size_t height = 0;
  std::size_t scanRoom = How{}.scanRoom;
  JpegScans scans = JpegScans::kAll;
  std::string out;
  // Each option is followed by its value.
  for (int i = 3; i < argc; i += 2) {
    const std::string_view option = argv[i];
    const char* value = i + 1 < argc ? argv[i + 1] : nullptr;
    bool understood = false;
    if (value == nullptr) {
      understood = false;
    } else if (option == "--pieces" && command == "read") {
      understood = Number(value, pieces);
    } else if (option == "--rows" && command != "header") {
      understood = Number(value, rowLimit);
    } else if (option == "--reduce" && command != "header") {
      understood = Number(value, reduce) && (reduce == 1 || reduce == 2 || reduce == 4 || reduce == 8);
    } else if (option == "--scans" && command != "header") {
      const std::string_view which = value;
      scans = which == "first" ? JpegScans::kFirst : JpegScans::kAll;
      understood = which == "first" || which == "all";
    } else if (option == "--scan-room" && command != "header") {
      understood = Number(value, scanRoom);
    } else if (option == "--width" && command == "read") {
      understood = Number(value, width) && width > 0 && width <= UINT32_MAX;
    } else if (option == "--height" && command == "read") {
      understood = Number(value, height) && height > 0 && height <= UINT32_MAX;
    } else if (option == "--out" && command == "read") {
      out = value;
      understood = true;
    }
    if (!understood) {
      PrintUsage(argv[0]);
      return 2;
    }
  }
  if (command == "read") {
    return Read(path,
                How{.pieces = pieces,
                    .rowLimit = rowLimit,
                    .reduce = static_cast<unsigned>(reduce),
                    .scans = scans,
                    .scanRoom = scanRoom},
                Size{static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)}, out);
  }
  if (command == "header") {
    return Header(path);
  }
  if (command == "book") {
    // A book's pictures are read at full size unless the command says otherwise.
    return Book(path, How{.pieces = 4096,
                          .rowLimit = rowLimit,
                          .reduce = reduce == 0 ? 1U : static_cast<unsigned>(reduce),
                          .scans = scans,
                          .scanRoom = scanRoom});
  }
  PrintUsage(argv[0]);
  return 2;
}
