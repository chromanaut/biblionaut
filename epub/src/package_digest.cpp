#include "epub/package_digest.h"

#include <cstdint>
#include <expected>
#include <string_view>

#include "core/checksum.h"
#include "core/number_text.h"
#include "core/text.h"

namespace bn::epub {

namespace {

// Checksums the lines as they are written, after those whose checksum is
// `checksum`, and keeps none of them.
class Lines {
 public:
  explicit Lines(std::uint32_t checksum) noexcept : checksum_(checksum) {}

  Lines& Text(std::string_view text) noexcept {
    checksum_ = core::Crc32(core::BytesOf(text), checksum_);
    return *this;
  }
  Lines& Number(std::uint32_t value) noexcept { return Text(core::DecimalText(value).View()); }
  Lines& Hex8(std::uint32_t value) noexcept { return Text(core::HexText<8>(value).View()); }
  // The text that the book gave for one of its names, or "-".
  Lines& Said(std::string_view text) noexcept { return Text(text.empty() ? std::string_view("-") : text); }
  Lines& Entry(const ZipEntry& entry) noexcept {
    return Number(entry.headerOffset).Text(" ").Number(entry.size).Text(" ").Hex8(entry.crc32);
  }
  // An entry that may not be there, written as `none` if it is not.
  Lines& EntryOr(const ZipEntry* entry, std::string_view none) noexcept {
    return entry != nullptr ? Entry(*entry) : Text(none);
  }

  std::uint32_t Checksum() const noexcept { return checksum_; }

 private:
  std::uint32_t checksum_;
};

}  // namespace

void PackageDigest::Begin(const Package& package) noexcept {
  Lines lines(0);
  lines.Text("title: ").Said(package.Title()).Text("\n");
  lines.Text("author: ").Said(package.Author()).Text("\n");
  lines.Text("language: ").Said(package.Language()).Text("\n");
  lines.Text("package: ").Text(package.PackagePath()).Text("\n");
  lines.Text("manifest: ").Number(package.ManifestItems()).Text("\n");
  lines.Text("cover: ");
  if (package.Cover() != nullptr) {
    lines.Text(MediaTypeName(package.CoverType())).Text(" ").Entry(*package.Cover());
  } else {
    lines.Text("-");
  }
  lines.Text("\nnav: ").EntryOr(package.Nav(), "-");
  lines.Text("\nncx: ").EntryOr(package.Ncx(), "-");
  lines.Text("\nspine: ").Number(static_cast<std::uint32_t>(package.Spine().size())).Text("\n");
  checksum_ = lines.Checksum();
}

void PackageDigest::Add(const SpineItem& document, const ZipEntry& entry) noexcept {
  Lines lines(checksum_);
  lines.Text(document.linear ? "+ " : "- ")
      .Text(MediaTypeName(document.type))
      .Text(" ")
      .EntryOr(document.present ? &entry : nullptr, "?")
      .Text("\n");
  checksum_ = lines.Checksum();
}

std::uint32_t PackageDigest::Finish(const Package& package) noexcept {
  Lines lines(checksum_);
  lines.Text("unknown: ").Number(package.UnknownSpineItems()).Text("\n");
  lines.Text("cut short: ").Text(package.CutShort() ? "1" : "0").Text("\n");
  checksum_ = lines.Checksum();
  return checksum_;
}

std::expected<std::uint32_t, ZipStatus> PackageChecksum(const Package& package, ZipArchive& archive) noexcept {
  PackageDigest digest;
  digest.Begin(package);
  for (const SpineItem& document : package.Spine()) {
    ZipEntry entry;
    if (document.present) {
      const std::expected<ZipEntry, ZipStatus> read = archive.ReadEntry(document.record);
      if (!read) {
        return std::unexpected(read.error());
      }
      entry = *read;
    }
    digest.Add(document, entry);
  }
  return digest.Finish(package);
}

}  // namespace bn::epub
