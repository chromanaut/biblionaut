// bn-png: reads PNG pictures with the PNG reader that the firmware uses,
// and prints what it decoded: for one file, its header, or its rows as
// gray; for an EPUB, a line for each PNG in it.
//
// For a picture that it reads to the end, the tool prints one line:
//
//   STATUS CRC WIDTH HEIGHT KIND DEPTH ROWS ROOM PASSED BAD
//
// where STATUS is how the reading ended ("ok", or what went wrong, with a
// hyphen for a space: "bad-checksum"). CRC is the CRC-32, in hex, of the
// rows of gray that PngReader produced, one after another. WIDTH, HEIGHT,
// KIND and DEPTH are the header's fields ("-" for each if the header was
// not read). ROWS is how many rows PngReader produced. ROOM is how much
// memory the rows need (what a caller would have to provide PngReader).
// PASSED is how many chunks PngReader skipped, and BAD is how many of those
// had a wrong checksum. For an EPUB each line ends with the entry's name,
// and a last line states the totals.
//
// Given a new size, `read` also passes the rows through the scaler, as the
// firmware does to show a picture at the size that layout assigns it. CRC and
// ROWS then describe the new picture, and the line ends with
//
//   scaled NEWWIDTH NEWHEIGHT

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "core/byte_source.h"
#include "draw/png.h"
#include "support/picture_tool.h"

namespace {

using bn::draw::PngReader;
using bn::draw::PngStatus;
using bn::tools::PictureReport;

void SetStatus(PictureReport& report, PngStatus status) {
  report.ok = status == PngStatus::kOk;
  report.status = bn::tools::OneWord(bn::draw::PngStatusName(status));
}

// Reports how `reader` ended, and the header it read.
void Describe(PictureReport& report, const PngReader& reader) {
  SetStatus(report, reader.Status());
  report.headerKnown = reader.HeaderKnown();
  const bn::draw::PngHeader& header = reader.Header();
  report.width = header.width;
  report.height = header.height;
  report.fields = report.headerKnown
                      ? std::string(bn::draw::PngColourName(header.colour)) + " " + std::to_string(header.depth)
                      : "- -";
}

class PngFormat final : public bn::tools::PictureFormat {
 public:
  void PrintUsage(const char* program) const override {
    std::fprintf(stderr,
                 "usage: %s read FILE [--pieces BYTES] [--rows BYTES] [--width W] [--height H] [--out PICTURE]\n"
                 "       %s header FILE\n"
                 "       %s book FILE [--rows BYTES]\n"
                 "\n"
                 "Reads PNG pictures the way the firmware does.\n"
                 "\n"
                 "  read    reads the picture in FILE to its end, and prints a line:\n"
                 "              STATUS CRC WIDTH HEIGHT KIND DEPTH ROWS ROOM PASSED BAD\n"
                 "          the status that the reading ended with; the CRC-32 of the gray rows\n"
                 "          that the PNG reader produced, one after another; the header's fields;\n"
                 "          the number of rows it produced; the memory its rows need; the number\n"
                 "          of chunks it skipped; and how many of those had a wrong checksum\n"
                 "\n"
                 "  --pieces BYTES  pass the file to the PNG reader BYTES bytes at a time\n"
                 "                  (default: 4096, as the card's driver does)\n"
                 "  --rows BYTES    allocate BYTES bytes for the PNG reader's rows (default: as\n"
                 "                  many as the picture needs, if that is no more than 256 MB)\n"
                 "  --width W       scale the picture to W pixels wide, and\n"
                 "  --height H      H pixels high, with the firmware's scaler; given only one of\n"
                 "                  them, the tool keeps the picture's aspect ratio. The CRC, ROWS\n"
                 "                  and the PGM file then describe the scaled picture, and the\n"
                 "                  line ends with `scaled W H`\n"
                 "  --out PICTURE   write the rows to PICTURE as a PGM file, one byte per pixel\n"
                 "\n"
                 "  header  reads only the header of the picture in FILE, with no memory for\n"
                 "          rows, as a book's importer does, and prints a line:\n"
                 "              STATUS WIDTH HEIGHT KIND DEPTH INTERLACED BYTES\n"
                 "          where BYTES is the number of bytes that the PNG reader read from\n"
                 "          the file\n"
                 "\n"
                 "  book    reads every PNG in the EPUB (or ZIP) FILE, one entry at a time, as\n"
                 "          `read` does, and prints a line for each, followed by the entry's\n"
                 "          name; then it prints a line of totals\n"
                 "\n"
                 "Exits with 0 if the PNG reader read every picture to its end, 1 if it did not\n"
                 "or if a file cannot be read or written, and 2 if the command line is invalid.\n",
                 program, program, program);
  }

  const char* Name() const override { return "png"; }
  bool Has(std::string_view fileName) const override { return bn::tools::HasEnding(fileName, ".png"); }

  PictureReport Read(bn::tools::PictureSource& picture, const bn::tools::PictureOptions& options,
                     bn::tools::PictureRows& rows) override {
    PictureReport report;
    report.fields = "- -";
    report.counts = "0 0";
    bn::core::ByteSource* source = picture.Open();
    if (source == nullptr) {
      SetStatus(report, PngStatus::kSourceFailed);
      return report;
    }
    PngReader peek({}, {});
    peek.Read(*source, nullptr);
    Describe(report, peek);
    report.room = report.headerKnown ? PngReader::RowBytesFor(peek.Header()) : 0;
    report.scaled = bn::tools::NewSize(report, options.size);

    std::vector<std::uint8_t> window(PngReader::kWindowBytes);
    std::vector<std::uint8_t> rowMemory = bn::tools::RowMemory(options, report.room);
    PngReader reader(window, rowMemory);
    source = picture.Open();
    if (source == nullptr) {
      SetStatus(report, PngStatus::kSourceFailed);
      return report;
    }
    bn::tools::PictureOutput output(report.scaled, rows);
    if (!output.Begin(report.width, report.height)) {
      SetStatus(report, PngStatus::kNoRoom);
      return report;
    }
    reader.Begin(*source, output.Parts());
    report.rows = output.ReadToEnd(reader);
    Describe(report, reader);
    report.rowWidth = report.width;
    report.counts = std::to_string(reader.ChunksPassedOver()) + " " + std::to_string(reader.BadChecksumsPassedOver());
    return report;
  }

  PictureReport ReadHeader(bn::core::ByteSource& source) override {
    PictureReport report;
    PngReader reader({}, {});
    reader.Read(source, nullptr);
    Describe(report, reader);
    report.fields += !report.headerKnown ? " -" : reader.Header().interlaced ? " 1" : " 0";
    return report;
  }
};

}  // namespace

int main(int argc, char** argv) {
  PngFormat format;
  return bn::tools::RunPictureTool(argc, argv, format);
}
