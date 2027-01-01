// bn-jpeg decodes a JPEG file, or every JPEG in an EPUB, with the firmware's
// JPEG reader, and prints what it decoded (docs/pictures.md, The tools).
//
// `read` and `book` print one line for each picture:
//
//   STATUS CRC WIDTH HEIGHT KIND REDUCTION ROWS ROOM PASSED SCANS JUNK
//
// STATUS       "ok", or the error, with hyphens for spaces: "bad-data".
// CRC          The CRC-32 of the output rows, in hex.
// WIDTH, HEIGHT, KIND
//              The header's fields, or "-" if JpegReader did not read the
//              header. KIND has a hyphen for a space: "progressive-4:2:0".
// REDUCTION    The reduction of the width and the height: 1, 2, 4, or 8.
// ROWS         The number of output rows.
// ROOM         The bytes of memory that the rows need at that reduction.
// PASSED       The number of segments that JpegReader skipped.
// SCANS        The number of scans that it skipped.
// JUNK         The number of bytes between segments that were not a marker.
//
// For an EPUB, each line ends with the entry's name, and the last line states
// the totals.
//
// Unless the command has `--scans first`, the tool decodes a progressive
// picture from every scan that holds Y. The line of such a picture continues
// with
//
//   scans DECODED LEFT-OUT
//
// DECODED is the number of scans that JpegReader decoded. LEFT-OUT is the
// number of scans with Y that it left out (JpegReader::ScansLeftOut()).
//
// With a new size, `read` also scales the rows. It decodes the picture at the
// reduction that the firmware would choose for that size if the rows fit in its
// memory, unless the command has `--reduce`. CRC and ROWS then describe the
// scaled picture, and the line ends with
//
//   scaled NEWWIDTH NEWHEIGHT

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/byte_source.h"
#include "core/byte_store.h"
#include "draw/jpeg.h"
#include "support/picture_tool.h"

namespace {

using bn::draw::JpegReader;
using bn::draw::JpegReduction;
using bn::draw::JpegScans;
using bn::draw::JpegStatus;
using bn::tools::PictureReport;

void SetStatus(PictureReport& report, JpegStatus status) {
  report.ok = status == JpegStatus::kOk;
  report.status = bn::tools::OneWord(bn::draw::JpegStatusName(status));
}

// Copies the status and the header of `reader` into `report`, without the
// reduction.
void Describe(PictureReport& report, const JpegReader& reader) {
  SetStatus(report, reader.Status());
  report.headerKnown = reader.HeaderKnown();
  report.width = reader.Header().width;
  report.height = reader.Header().height;
  report.fields = report.headerKnown ? bn::tools::OneWord(bn::draw::JpegKindName(reader.Header())) : "-";
}

// Reads all of `source` into `whole`. Returns false if a read fails.
bool ReadWhole(bn::core::ByteSource& source, std::vector<std::uint8_t>& whole) {
  std::array<std::uint8_t, 4096> piece{};
  for (;;) {
    const std::ptrdiff_t read = source.Read(piece);
    if (read <= 0) {
      return read == 0;
    }
    whole.insert(whole.end(), piece.begin(), piece.begin() + read);
  }
}

class JpegFormat final : public bn::tools::PictureFormat {
 public:
  void PrintUsage(const char* program) const override {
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

  const char* Name() const override { return "jpeg"; }
  bool Has(std::string_view fileName) const override {
    return bn::tools::HasEnding(fileName, ".jpg") || bn::tools::HasEnding(fileName, ".jpeg");
  }

  bool TakeOption(std::string_view command, std::string_view option, const char* value) override {
    if (command == "header") {
      return false;
    }
    if (option == "--reduce") {
      return bn::tools::ParseNumber(value, reduce_) && (reduce_ == 1 || reduce_ == 2 || reduce_ == 4 || reduce_ == 8);
    }
    if (option == "--scans") {
      const std::string_view which = value;
      scans_ = which == "first" ? JpegScans::kFirst : JpegScans::kAll;
      return which == "first" || which == "all";
    }
    return option == "--scan-room" && bn::tools::ParseNumber(value, scanRoom_);
  }

  // Reads the header, and then opens the picture again to decode it. To decode
  // every scan of a progressive picture, it first copies the picture into
  // memory, where JpegReader can read it at any offset.
  PictureReport Read(bn::tools::PictureSource& picture, const bn::tools::PictureOptions& options,
                     bn::tools::PictureRows& rows) override {
    PictureReport report;
    report.fields = "- -";
    report.counts = "0 0 0";
    bn::core::ByteSource* source = picture.Open();
    if (source == nullptr) {
      SetStatus(report, JpegStatus::kSourceFailed);
      return report;
    }
    JpegReader peek({});
    peek.Read(*source, nullptr);
    Describe(report, peek);
    const bn::draw::JpegHeader header = peek.Header();
    report.scaled = bn::tools::NewSize(report, options.size);
    const bool everyScan = scans_ == JpegScans::kAll && report.headerKnown && header.progressive;
    if (everyScan) {
      report.counts += " scans 0 0";
    }
    const JpegScans scans = everyScan ? JpegScans::kAll : JpegScans::kFirst;
    JpegReduction reduction = static_cast<JpegReduction>(reduce_ == 0 ? 1 : reduce_);
    if (reduce_ == 0 && report.scaled.Asked()) {
      reduction = JpegReader::ReductionFor(header, report.scaled.width, report.scaled.height, scans);
    }
    const std::string reductionField =
        " " + std::to_string(std::to_underlying(JpegReader::ReductionTaken(header, reduction, scans)));
    report.fields += report.headerKnown ? reductionField : " -";
    report.room = report.headerKnown ? JpegReader::RowBytesFor(header, reduction, scans) : 0;

    std::vector<std::uint8_t> rowMemory = bn::tools::RowMemory(options, report.room);
    std::vector<std::uint8_t> scanMemory(everyScan ? scanRoom_ : 0);
    JpegReader reader(rowMemory, scanMemory);
    source = picture.Open();
    std::vector<std::uint8_t> whole;
    if (source == nullptr || (everyScan && !ReadWhole(*source, whole))) {
      SetStatus(report, JpegStatus::kSourceFailed);
      return report;
    }
    bn::core::MemoryByteStore store(whole);
    bn::tools::PictureOutput output(report.scaled, rows);
    if (!output.Begin(JpegReader::WidthAt(header, reduction, scans), JpegReader::HeightAt(header, reduction, scans))) {
      SetStatus(report, JpegStatus::kNoRoom);
      return report;
    }
    if (everyScan) {
      reader.Begin(store, output.Whole(), reduction, JpegScans::kAll);
    } else {
      reader.Begin(*source, output.Whole(), reduction);
    }
    report.rows = output.ReadToEnd(reader);
    Describe(report, reader);
    report.fields += report.headerKnown ? reductionField : " -";
    report.rowWidth = reader.Width();
    report.counts = std::to_string(reader.SegmentsPassedOver()) + " " + std::to_string(reader.ScansPassedOver()) + " " +
                    std::to_string(reader.JunkBytes());
    if (everyScan) {
      report.counts += " scans " + std::to_string(reader.ScansRecorded()) + " " + std::to_string(reader.ScansLeftOut());
    }
    return report;
  }

  PictureReport ReadHeader(bn::core::ByteSource& source) override {
    PictureReport report;
    JpegReader reader({});
    reader.Read(source, nullptr);
    Describe(report, reader);
    return report;
  }

 private:
  std::size_t reduce_ = 0;  // 0 lets Read() choose the reduction.
  JpegScans scans_ = JpegScans::kAll;
  // This is enough for kMostScans scans that each have their own Huffman
  // tables, and for the averages of the widest picture.
  std::size_t scanRoom_ = 1048576;
};

}  // namespace

int main(int argc, char** argv) {
  JpegFormat format;
  return bn::tools::RunPictureTool(argc, argv, format);
}
