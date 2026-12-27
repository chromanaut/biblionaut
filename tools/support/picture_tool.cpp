#include "support/picture_tool.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/block_file.h"
#include "core/byte_source.h"
#include "core/checksum.h"
#include "core/inflate.h"
#include "core/storage.h"
#include "core/text.h"
#include "draw/row_sink.h"
#include "draw/scale.h"
#include "epub/zip.h"
#include "support/one_file.h"

namespace bn::tools {

namespace {

using core::StorageStatus;
using draw::Scaler;
using draw::ScaleStatus;
using epub::ZipStatus;

// The most memory for rows that a tool provides.
constexpr std::uint64_t kMostRoom = 268435456;
// How much a tool passes to a reader at a time unless told otherwise, as the
// card's driver does.
constexpr std::size_t kPieceBytes = 4096;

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

// A picture in a file on the computer, opened to be read as files on the card
// are. Returns at most `piece` bytes per call, and counts the bytes it has
// returned since it was opened.
class FilePicture final : public PictureSource, public core::ByteSource {
 public:
  FilePicture(const std::string& path, std::size_t piece)
      : storage_(path), file_(buffer_), piece_(std::max<std::size_t>(piece, 1)) {}

  core::ByteSource* Open() noexcept override {
    file_.Close();
    taken_ = 0;
    // OneFile opens the same file whatever path it is given.
    if (storage_.Start() != StorageStatus::kOk ||
        file_.Open(storage_, "/picture", core::OpenMode::kRead) != StorageStatus::kOk) {
      return nullptr;
    }
    return this;
  }

  [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override {
    const std::ptrdiff_t read = file_.Read(dst.first(std::min(dst.size(), piece_)));
    if (read > 0) {
      taken_ += static_cast<std::size_t>(read);
    }
    return read;
  }

  std::size_t Taken() const noexcept { return taken_; }

 private:
  OneFile storage_;
  std::array<std::uint8_t, 4096> buffer_{};
  core::BlockFile file_;
  std::size_t piece_;
  std::size_t taken_ = 0;
};

// A picture in an entry of a ZIP file.
class EntryPicture final : public PictureSource {
 public:
  // `readable` is whether the ZIP directory describes an entry that can be read.
  EntryPicture(epub::ZipEntryReader& reader, core::BlockFile& file, const epub::ZipEntry& entry, bool readable)
      : reader_(reader), file_(file), entry_(entry), opened_(readable) {}

  core::ByteSource* Open() noexcept override {
    opened_ = opened_ && reader_.Open(file_, entry_) == ZipStatus::kOk;
    return opened_ ? &reader_ : nullptr;
  }

  // Whether the entry could be opened, and read as far as the picture's
  // reader went.
  bool Readable() const noexcept { return opened_ && reader_.Status() == ZipStatus::kOk; }

 private:
  epub::ZipEntryReader& reader_;
  core::BlockFile& file_;
  const epub::ZipEntry& entry_;
  bool opened_;
};

// The line that a tool prints for a picture that it read, without its end.
std::string Line(const PictureReport& report, std::uint32_t crc) {
  std::array<char, 9> hex{};
  std::snprintf(hex.data(), hex.size(), "%08x", static_cast<unsigned>(crc));
  std::string line = report.status + " " + hex.data();
  if (report.headerKnown) {
    line += " " + std::to_string(report.width) + " " + std::to_string(report.height) + " " + report.fields + " " +
            std::to_string(report.rows) + " " + std::to_string(report.room);
  } else {
    line += " - - " + report.fields + " 0 0";
  }
  line += " " + report.counts;
  if (report.scaled.Asked()) {
    line += " scaled " + std::to_string(report.scaled.width) + " " + std::to_string(report.scaled.height);
  }
  return line;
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

int Read(PictureFormat& format, const std::string& path, std::size_t pieces, const PictureOptions& options,
         const std::string& out) {
  FilePicture file(path, pieces);
  if (file.Open() == nullptr) {
    std::fprintf(stderr, "error: cannot read %s\n", path.c_str());
    return 1;
  }
  PictureRows rows(!out.empty());
  const PictureReport report = format.Read(file, options, rows);
  std::printf("%s\n", Line(report, rows.Crc()).c_str());
  const std::uint32_t width = report.scaled.Asked() ? report.scaled.width : report.rowWidth;
  if (!out.empty() && !WritePgm(out, report.headerKnown ? width : 0, report.rows, rows.Pixels())) {
    std::fprintf(stderr, "error: cannot write %s\n", out.c_str());
    return 1;
  }
  return report.ok ? 0 : 1;
}

int Header(PictureFormat& format, const std::string& path) {
  FilePicture file(path, kPieceBytes);
  core::ByteSource* source = file.Open();
  if (source == nullptr) {
    std::fprintf(stderr, "error: cannot read %s\n", path.c_str());
    return 1;
  }
  const PictureReport report = format.ReadHeader(*source);
  const std::string size =
      report.headerKnown ? std::to_string(report.width) + " " + std::to_string(report.height) : "- -";
  std::printf("%s %s %s %zu\n", report.status.c_str(), size.c_str(), report.fields.c_str(), file.Taken());
  return report.ok ? 0 : 1;
}

int Book(PictureFormat& format, const std::string& path, const PictureOptions& options) {
  OneFile storage(path);
  std::array<std::uint8_t, 4096> directoryBuffer{};
  std::array<std::uint8_t, 4096> entryBuffer{};
  core::BlockFile directory{directoryBuffer};
  core::BlockFile entries{entryBuffer};
  epub::ZipArchive archive;
  if (storage.Start() != StorageStatus::kOk ||
      directory.Open(storage, "/zip", core::OpenMode::kRead) != StorageStatus::kOk ||
      entries.Open(storage, "/zip", core::OpenMode::kRead) != StorageStatus::kOk) {
    std::fprintf(stderr, "error: cannot read %s\n", path.c_str());
    return 1;
  }
  if (const ZipStatus status = archive.Open(directory); status != ZipStatus::kOk) {
    std::fprintf(stderr, "error: %s: %s\n", path.c_str(), epub::ZipStatusName(status));
    return 1;
  }
  std::vector<std::uint8_t> zipWindow(core::Inflater::kWindowBytes);
  epub::ZipEntryReader entryReader{zipWindow};
  std::vector<char> name(65536);
  epub::ZipArchive::Cursor cursor;
  std::uint32_t files = 0;
  std::uint32_t failed = 0;
  std::uint64_t bytes = 0;
  std::uint64_t pixels = 0;
  std::uint64_t mostRoom = 0;
  for (;;) {
    epub::ZipEntry entry;
    const ZipStatus next = archive.Next(cursor, entry, name);
    if (next == ZipStatus::kEnd) {
      break;
    }
    if (next != ZipStatus::kOk && next != ZipStatus::kUnsupported) {
      std::fprintf(stderr, "error: %s: cannot read the ZIP directory: %s\n", path.c_str(), epub::ZipStatusName(next));
      return 1;
    }
    const std::string_view entryName(name.data(), std::min<std::size_t>(entry.nameLength, name.size()));
    if (!format.Has(entryName)) {
      continue;
    }
    ++files;
    EntryPicture picture(entryReader, entries, entry, next == ZipStatus::kOk);
    PictureRows rows(false);
    const PictureReport report = format.Read(picture, options, rows);
    // If a picture stopped where its entry could not be read further, the
    // fault is the ZIP file's, and the tool reports the entry as unreadable.
    const bool readable = picture.Readable();
    if (!report.ok || !readable) {
      ++failed;
    }
    bytes += entry.size;
    if (report.headerKnown) {
      pixels += std::uint64_t{report.width} * report.height;
      mostRoom = std::max(mostRoom, report.room);
    }
    std::printf("%s %s\n", (readable ? Line(report, rows.Crc()) : std::string("unreadable")).c_str(),
                Escaped(entryName).c_str());
  }
  const char* const kind = format.Name();
  std::printf("%s_files=%u %s_failed=%u %s_bytes=%llu %s_pixels=%llu %s_most_room=%llu\n", kind,
              static_cast<unsigned>(files), kind, static_cast<unsigned>(failed), kind,
              static_cast<unsigned long long>(bytes), kind, static_cast<unsigned long long>(pixels), kind,
              static_cast<unsigned long long>(mostRoom));
  return failed == 0 ? 0 : 1;
}

// Reads the length of a side to scale a picture to.
bool ParseSide(const char* text, std::uint32_t& side) noexcept {
  std::size_t value = 0;
  if (!ParseNumber(text, value) || value == 0 || value > UINT32_MAX) {
    return false;
  }
  side = static_cast<std::uint32_t>(value);
  return true;
}

}  // namespace

void PictureRows::RowPiece(std::uint32_t /*y*/, std::uint32_t /*x*/, std::span<const std::uint8_t> gray) noexcept {
  crc_ = core::Crc32(gray, crc_);
  if (keep_) {
    pixels_.insert(pixels_.end(), gray.begin(), gray.end());
  }
}

PictureOutput::PictureOutput(PictureSize size, PictureRows& rows)
    : size_(size),
      rows_(rows),
      sums_(Scaler::SumsFor(std::min(size.width, Scaler::kMaxSide))),
      row_(std::min(size.width, Scaler::kMaxSide)),
      scaler_(sums_, row_) {}

bool PictureOutput::Begin(std::uint32_t width, std::uint32_t height) {
  if (!size_.Asked()) {
    return true;
  }
  const ScaleStatus begun = scaler_.Begin(width, height, size_.width, size_.height, rows_);
  if (begun != ScaleStatus::kOk) {
    std::fprintf(stderr, "error: cannot scale to %ux%u: %s\n", static_cast<unsigned>(size_.width),
                 static_cast<unsigned>(size_.height), draw::ScaleStatusName(begun));
    return false;
  }
  return true;
}

draw::RowSink* PictureOutput::Whole() noexcept {
  if (size_.Asked()) {
    return &scaler_;
  }
  return &rows_;
}

draw::RowPieceSink* PictureOutput::Parts() noexcept {
  if (size_.Asked()) {
    return &scaler_;
  }
  return &rows_;
}

int RunPictureTool(int argc, char** argv, PictureFormat& format) {
  const std::string_view command = argc > 1 ? argv[1] : "";
  if (argc < 3) {
    format.PrintUsage(argv[0]);
    return 2;
  }
  const std::string path = argv[2];
  std::size_t pieces = kPieceBytes;
  PictureOptions options;
  std::string out;
  // Each option is followed by its value.
  for (int i = 3; i < argc; i += 2) {
    const std::string_view option = argv[i];
    const char* value = i + 1 < argc ? argv[i + 1] : nullptr;
    bool understood = false;
    if (value == nullptr) {
      understood = false;
    } else if (option == "--pieces" && command == "read") {
      understood = ParseNumber(value, pieces);
    } else if (option == "--rows" && command != "header") {
      understood = ParseNumber(value, options.rowBytes);
    } else if (option == "--width" && command == "read") {
      understood = ParseSide(value, options.size.width);
    } else if (option == "--height" && command == "read") {
      understood = ParseSide(value, options.size.height);
    } else if (option == "--out" && command == "read") {
      out = value;
      understood = true;
    } else {
      understood = format.TakeOption(command, option, value);
    }
    if (!understood) {
      format.PrintUsage(argv[0]);
      return 2;
    }
  }
  if (command == "read") {
    return Read(format, path, pieces, options, out);
  }
  if (command == "header") {
    return Header(format, path);
  }
  if (command == "book") {
    return Book(format, path, options);
  }
  format.PrintUsage(argv[0]);
  return 2;
}

std::string OneWord(std::string_view name) {
  std::string word(name);
  std::replace(word.begin(), word.end(), ' ', '-');
  return word;
}

bool HasEnding(std::string_view name, std::string_view ending) noexcept {
  return name.size() > ending.size() && core::EndsWithButForCase(name, ending);
}

bool ParseNumber(const char* text, std::size_t& value) noexcept {
  char* end = nullptr;
  const unsigned long long parsed = std::strtoull(text, &end, 10);
  if (end == text || *end != '\0') {
    return false;
  }
  value = static_cast<std::size_t>(parsed);
  return true;
}

PictureSize NewSize(const PictureReport& report, PictureSize asked) noexcept {
  const std::uint64_t width = report.width;
  const std::uint64_t height = report.height;
  if (!asked.Asked() || !report.headerKnown || width == 0 || height == 0) {
    return {};
  }
  PictureSize size = asked;
  if (size.width == 0) {
    size.width = static_cast<std::uint32_t>(
        std::max<std::uint64_t>(1, ((std::uint64_t{asked.height} * width * 2) + height) / (height * 2)));
  } else if (size.height == 0) {
    size.height = static_cast<std::uint32_t>(
        std::max<std::uint64_t>(1, ((std::uint64_t{asked.width} * height * 2) + width) / (width * 2)));
  }
  return size;
}

std::vector<std::uint8_t> RowMemory(const PictureOptions& options, std::uint64_t room) {
  const std::uint64_t wanted = options.rowBytes > 0 ? options.rowBytes : room;
  return std::vector<std::uint8_t>(wanted <= kMostRoom ? static_cast<std::size_t>(wanted) : 0);
}

}  // namespace bn::tools
