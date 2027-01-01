// bn-gif: reads GIF pictures with the firmware's GIF reader, and prints what
// the reader decoded. PrintUsage() describes the commands and the lines that
// they print. docs/pictures.md has examples.
//
// The line for a picture is:
//
//   STATUS CRC WIDTH HEIGHT VERSION COLORS ROWS ROOM PASSED
//
// STATUS is one word, with hyphens for spaces ("bad-data"). The fields of the
// header are "-" if the reader did not accept the header. If `read` scales the
// picture, CRC and ROWS describe the scaled picture, and the line ends with
// "scaled WIDTH HEIGHT".

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "core/byte_source.h"
#include "draw/gif.h"
#include "support/picture_tool.h"

namespace {

using bn::draw::GifReader;
using bn::draw::GifStatus;
using bn::tools::PictureReport;

void SetStatus(PictureReport& report, GifStatus status) {
  report.ok = status == GifStatus::kOk;
  report.status = bn::tools::OneWord(bn::draw::GifStatusName(status));
}

// Copies the status and the header of `reader` into `report`.
void Describe(PictureReport& report, const GifReader& reader) {
  SetStatus(report, reader.Status());
  report.headerKnown = reader.HeaderKnown();
  const bn::draw::GifHeader& header = reader.Header();
  report.width = header.width;
  report.height = header.height;
  report.fields =
      report.headerKnown ? std::string(header.version89 ? "89a " : "87a ") + std::to_string(header.colours) : "- -";
}

class GifFormat final : public bn::tools::PictureFormat {
 public:
  void PrintUsage(const char* program) const override {
    std::fprintf(stderr,
                 "usage: %s read FILE [--pieces BYTES] [--rows BYTES] [--width W] [--height H] [--out PICTURE]\n"
                 "       %s header FILE\n"
                 "       %s book FILE [--rows BYTES]\n"
                 "\n"
                 "Reads GIF pictures the way the firmware does.\n"
                 "\n"
                 "  read    reads the picture in FILE to its end, and prints a line:\n"
                 "              STATUS CRC WIDTH HEIGHT VERSION COLORS ROWS ROOM PASSED\n"
                 "          the status that the reading ended with; the CRC-32 of the gray rows\n"
                 "          that the GIF reader produced, one after another; the header's fields\n"
                 "          (the logical screen's size, 87a or 89a, and the number of entries in\n"
                 "          the global color table); the number of rows it produced; the memory\n"
                 "          its rows need; and the number of extensions before the image that it\n"
                 "          skipped\n"
                 "\n"
                 "  --pieces BYTES  pass the file to the GIF reader BYTES bytes at a time\n"
                 "                  (default: 4096, as the card's driver does)\n"
                 "  --rows BYTES    allocate BYTES bytes for the GIF reader's rows (default: as\n"
                 "                  many as the picture needs)\n"
                 "  --width W       scale the picture to W pixels wide, and\n"
                 "  --height H      H pixels high, with the firmware's scaler; given only one of\n"
                 "                  them, the tool keeps the picture's aspect ratio. The CRC, ROWS\n"
                 "                  and the PGM file then describe the scaled picture, and the\n"
                 "                  line ends with `scaled W H`\n"
                 "  --out PICTURE   write the rows to PICTURE as a PGM file, one byte per pixel\n"
                 "\n"
                 "  header  reads only the header of the picture in FILE, with no memory for\n"
                 "          rows, as a book's importer does, and prints a line:\n"
                 "              STATUS WIDTH HEIGHT VERSION COLORS BYTES\n"
                 "          where BYTES is the number of bytes that the GIF reader read from\n"
                 "          the file\n"
                 "\n"
                 "  book    reads every GIF in the EPUB (or ZIP) FILE, one entry at a time, as\n"
                 "          `read` does, and prints a line for each, followed by the entry's\n"
                 "          name; then it prints a line of totals\n"
                 "\n"
                 "Exits with 0 if the GIF reader read every picture to its end, 1 if it did not\n"
                 "or if a file cannot be read or written, and 2 if the command line is invalid.\n",
                 program, program, program);
  }

  const char* Name() const override { return "gif"; }
  bool Has(std::string_view fileName) const override { return bn::tools::HasEnding(fileName, ".gif"); }

  PictureReport Read(bn::tools::PictureSource& picture, const bn::tools::PictureOptions& options,
                     bn::tools::PictureRows& rows) override {
    PictureReport report;
    report.fields = "- -";
    report.counts = "0";
    bn::core::ByteSource* source = picture.Open();
    if (source == nullptr) {
      SetStatus(report, GifStatus::kSourceFailed);
      return report;
    }
    GifReader peek({}, {});
    peek.Read(*source, nullptr);
    Describe(report, peek);
    report.room = report.headerKnown ? GifReader::RowBytesFor(peek.Header()) : 0;
    report.scaled = bn::tools::NewSize(report, options.size);

    std::vector<std::uint8_t> tables(GifReader::kTableBytes);
    std::vector<std::uint8_t> rowMemory = bn::tools::RowMemory(options, report.room);
    GifReader reader(tables, rowMemory);
    source = picture.Open();
    if (source == nullptr) {
      SetStatus(report, GifStatus::kSourceFailed);
      return report;
    }
    bn::tools::PictureOutput output(report.scaled, rows);
    if (!output.Begin(report.width, report.height)) {
      SetStatus(report, GifStatus::kNoRoom);
      return report;
    }
    reader.Begin(*source, output.Whole());
    report.rows = output.ReadToEnd(reader);
    Describe(report, reader);
    report.rowWidth = report.width;
    report.counts = std::to_string(reader.ExtensionsPassedOver());
    return report;
  }

  PictureReport ReadHeader(bn::core::ByteSource& source) override {
    PictureReport report;
    GifReader reader({}, {});
    reader.Read(source, nullptr);
    Describe(report, reader);
    return report;
  }
};

}  // namespace

int main(int argc, char** argv) {
  GifFormat format;
  return bn::tools::RunPictureTool(argc, argv, format);
}
