#include "settings/about.h"

#include <algorithm>
#include <array>
#include <cinttypes>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "draw/font.h"
#include "layout/reading_choices.h"
#include "settings/license_texts.h"
#include "settings/version.h"
#include "ui/menu.h"

namespace bn::reader {

namespace {

// The rows above the credits, in order.
enum class OwnRow : std::uint8_t { kVersion, kCommit, kDevice, kSerialNumber, kFonts };
constexpr std::array kOwnRows = {OwnRow::kVersion, OwnRow::kCommit, OwnRow::kDevice, OwnRow::kSerialNumber,
                                 OwnRow::kFonts};

constexpr std::string_view kMit = "MIT License";
constexpr std::string_view kApache = "Apache License 2.0";

// picolibc's own list of terms, file by file, would fill hundreds of pages. Its
// page shows only the terms of picolibc and newlib, which apply to most of the
// files.
constexpr std::string_view kPicolibcRest =
    "picolibc has files by many other authors, most of them under terms like these. The notices that come with a "
    "firmware, in biblionaut-notices.txt, list the terms of every file.";

// The included projects come first: linked software, then data, then panel
// tables. The projects from which Biblionaut uses only a method or a value
// follow, without a license. The menu truncates long lines, so each line has at
// most 38 characters, which fit on every device.
constexpr std::array kAcknowledgements = {
    Acknowledgement{.name = "ESP-IDF",
                    .use = "System software",
                    .license = kApache,
                    .holder = "Espressif Systems",
                    .texts = "apache-2.0"},
    Acknowledgement{.name = "FreeRTOS",
                    .use = "Tasks",
                    .license = kMit,
                    .holder = "Amazon.com, Inc. or its affiliates",
                    .texts = "freertos"},
    Acknowledgement{
        .name = "FatFs", .use = "Memory card", .license = "FatFs License", .holder = "ChaN", .texts = "fatfs"},
    Acknowledgement{.name = "OpenBSD's SD card driver",
                    .use = "Memory card",
                    .license = "ISC License",
                    .holder = "Uwe Stuehler",
                    .texts = "openbsd-sdmmc"},
    Acknowledgement{
        .name = "TLSF", .use = "Memory", .license = "BSD 3-Clause License", .holder = "Matthew Conte", .texts = "tlsf"},
    Acknowledgement{.name = "FreeType",
                    .use = "Drawing book text",
                    .license = "FreeType License",
                    .holder = "The FreeType Project",
                    .texts = "freetype"},
    Acknowledgement{.name = "HarfBuzz",
                    .use = "Text shaping",
                    .license = "Old MIT License",
                    .holder = "The HarfBuzz contributors",
                    .texts = "harfbuzz"},
    Acknowledgement{.name = "SheenBidi",
                    .use = "Bidirectional text",
                    .license = kApache,
                    .holder = "Muhammad Tayyab Akram",
                    .texts = "sheenbidi"},
    Acknowledgement{.name = "Mbed TLS",
                    .use = "Checksums",
                    .license = kApache,
                    .holder = "The Mbed TLS Contributors",
                    .texts = "apache-2.0"},
    Acknowledgement{.name = "UBSan runtime",
                    .use = "Error checks",
                    .license = "BSD 2-Clause License",
                    .holder = "Linaro Limited, Jiří Zárevúcky",
                    .texts = "ubsan"},
    Acknowledgement{.name = "RISC-V headers",
                    .use = "Processor",
                    .license = "BSD 3-Clause License",
                    .holder = "The University of California",
                    .texts = "riscv-csr riscv-encoding"},
    Acknowledgement{.name = "Xtensa support code",
                    .use = "Processor",
                    .license = kMit,
                    .holder = "Cadence Design Systems, Tensilica",
                    .texts = "xtensa-context xtensa-core-isa"},
    Acknowledgement{.name = "GCC's runtime libraries",
                    .use = "C++",
                    .license = "GPL 3.0 with an exception",
                    .holder = "Free Software Foundation",
                    .texts = "gcc-runtime-exception libstdcxx"},
    Acknowledgement{.name = "picolibc",
                    .use = "C library",
                    .license = "BSD licenses",
                    .holder = "Keith Packard, Red Hat and others",
                    .texts = "picolibc",
                    .after = kPicolibcRest},
    Acknowledgement{.name = "Expat",
                    .use = "Reading XML",
                    .license = kMit,
                    .holder = "Expat maintainers and others",
                    .texts = "expat"},
    Acknowledgement{.name = "TeX's hyphenation patterns",
                    .use = "English words",
                    .license = "Free with its notice",
                    .holder = "Gerard D.C. Kuiken, Donald E. Knuth",
                    .texts = "hyph-en-us"},
    Acknowledgement{.name = "Unicode",
                    .use = "Characters",
                    .license = "Unicode License v3",
                    .holder = "Unicode, Inc.",
                    .texts = "unicode"},
    Acknowledgement{.name = "OpenX4 E-Paper Community SDK",
                    .use = "X4 and X3",
                    .license = kMit,
                    .holder = "Open X4 E-Paper Contributors",
                    .texts = "openx4-sdk"},
    Acknowledgement{
        .name = "papyrix-reader", .use = "X3", .license = kMit, .holder = "Pavel Liashkov", .texts = "papyrix-reader"},
    Acknowledgement{
        .name = "FreeInk", .use = "Several devices", .license = kMit, .holder = "FreeInk", .texts = "freeink"},
    Acknowledgement{.name = "Metalio's firmware",
                    .use = "E-Ink 4 and 4 Plus",
                    .license = kMit,
                    .holder = "CloudZao, Shenzhen Xinzhi",
                    .texts = "metalio4plus metalio4"},
    Acknowledgement{.name = "CrossPoint",
                    .use = "X3 detection and X4 power",
                    .license = {},
                    .holder = "Dave Allie, CrossPoint Reader"},
    Acknowledgement{.name = "epdiy", .use = "Driving the T5's panel", .license = {}, .holder = "The authors of epdiy"},
    Acknowledgement{
        .name = "M5GFX", .use = "Driving the T5's and PaperS3's panels", .license = {}, .holder = "M5Stack"},
    Acknowledgement{.name = "M5Unified", .use = "Switching the PaperS3 off", .license = {}, .holder = "M5Stack"},
    Acknowledgement{
        .name = "T5S3-Reader", .use = "Driving the T5's panel", .license = {}, .holder = "ShallowGreen123 and others"},
    Acknowledgement{.name = "Adobe Glyph List", .use = "Small capitals in fonts", .license = {}, .holder = "Adobe"},
    Acknowledgement{
        .name = "Blink", .use = "Superscript and subscript positions", .license = {}, .holder = "The Chromium Authors"},
    Acknowledgement{.name = "stb_image", .use = "Reading PNG pictures", .license = {}, .holder = "Sean Barrett"},
};

constexpr bool Included(const Acknowledgement& work) noexcept { return !work.license.empty(); }
static_assert(std::ranges::is_partitioned(kAcknowledgements, Included), "the included projects come first");
constexpr auto kIncluded = static_cast<std::size_t>(std::ranges::count_if(kAcknowledgements, Included));

bool Has(const AboutDevice& device, OwnRow row) noexcept {
  switch (row) {
    case OwnRow::kVersion:
    case OwnRow::kCommit:
      return true;
    case OwnRow::kDevice:
      return !device.name.empty();
    case OwnRow::kSerialNumber:
      return !device.serialNumber.empty();
    case OwnRow::kFonts:
      return device.fonts != nullptr && device.fonts->Faces() > 0;
  }
  return false;
}

std::size_t OwnRows(const AboutDevice& device) noexcept {
  return static_cast<std::size_t>(std::ranges::count_if(kOwnRows, [&device](OwnRow row) { return Has(device, row); }));
}

// Returns the row at `index`, or none if that row is a credit.
std::optional<OwnRow> OwnRowAt(const AboutDevice& device, std::size_t index) noexcept {
  for (const OwnRow row : kOwnRows) {
    if (!Has(device, row)) {
      continue;
    }
    if (index == 0) {
      return row;
    }
    --index;
  }
  return std::nullopt;
}

// Uses the sizes in the fonts image only if `range` is not valid, because the
// image can have sizes that only the interface uses.
std::string FontSizes(const draw::FontImage& fonts, layout::BodyRange range) {
  if (!range.Valid()) {
    range = {fonts.FaceAt(0).Size(), fonts.FaceAt(0).Size()};
    for (std::size_t index = 1; index < fonts.Faces(); ++index) {
      const std::uint16_t size = fonts.FaceAt(index).Size();
      range.first = std::min(range.first, size);
      range.last = std::max(range.last, size);
    }
  }
  std::array<char, 24> text{};
  if (range.last == range.first) {
    std::snprintf(text.data(), text.size(), "%u pixels", unsigned{range.first});
  } else {
    std::snprintf(text.data(), text.size(), "%u to %u pixels", unsigned{range.first}, unsigned{range.last});
  }
  return text.data();
}

// Returns the image's layout checksum, which covers everything in the fonts
// that affects the layout of a page, but not the pixels of the glyphs. Returns
// nothing for an older image, which has no checksum.
std::string FontsId(const draw::FontImage& fonts) {
  std::array<char, 12> text{};
  if (const std::optional<std::uint32_t> checksum = fonts.LayoutChecksum()) {
    std::snprintf(text.data(), text.size(), "ID %08" PRIX32, *checksum);
  }
  return text.data();
}

}  // namespace

std::span<const Acknowledgement> Acknowledgements() noexcept { return kAcknowledgements; }

AboutLicense::AboutLicense(const Acknowledgement& work) noexcept : title_(work.name), after_(work.after) {
  std::string_view names = work.texts;
  while (!names.empty() && count_ < kMostTexts) {
    const std::size_t space = std::min(names.find(' '), names.size());
    texts_[count_++] = LicenseText::Named(names.substr(0, space));
    names.remove_prefix(std::min(space + 1, names.size()));
  }
}

std::size_t AboutLicense::Paragraphs() const noexcept {
  // Counts an empty paragraph between two parts.
  std::size_t paragraphs = 0;
  for (std::size_t text = 0; text < count_; ++text) {
    paragraphs += texts_[text].Paragraphs() + (text > 0 ? 1 : 0);
  }
  return paragraphs + (after_.empty() ? 0 : 2);
}

std::string_view AboutLicense::ParagraphAt(std::size_t index) const noexcept {
  for (std::size_t text = 0; text < count_; ++text) {
    if (text > 0) {
      if (index == 0) {
        return {};
      }
      --index;
    }
    if (index < texts_[text].Paragraphs()) {
      return texts_[text].ParagraphAt(index);
    }
    index -= texts_[text].Paragraphs();
  }
  return index == 1 ? after_ : std::string_view{};
}

std::size_t AboutCount(const AboutDevice& device) noexcept { return OwnRows(device) + kAcknowledgements.size(); }

std::optional<std::size_t> AboutLicenseAt(const AboutDevice& device, std::size_t index) noexcept {
  const std::size_t credits = OwnRows(device);
  if (index < credits || index - credits >= kAcknowledgements.size() ||
      kAcknowledgements[index - credits].texts.empty()) {
    return std::nullopt;
  }
  return index - credits;
}

ui::MenuItem AboutItemAt(const AboutDevice& device, std::size_t index) noexcept {
  const std::optional<OwnRow> own = OwnRowAt(device, index);
  const std::size_t credits = OwnRows(device);
  return {.kind = ui::MenuItem::Kind::kText,
          .second = true,
          .third = !own || (*own == OwnRow::kFonts && device.fonts->LayoutChecksum().has_value()),
          .heading = index == credits || index == credits + kIncluded};
}

ui::MenuText AboutTextAt(const AboutDevice& device, std::size_t index) {
  if (index >= AboutCount(device)) {
    return {};
  }
  std::string_view label;
  std::string second;
  std::string third;
  if (const std::optional<OwnRow> own = OwnRowAt(device, index)) {
    switch (*own) {
      case OwnRow::kVersion:
        label = "Version";
        second = Release();
        break;
      case OwnRow::kCommit:
        label = "Commit";
        second = Commit();
        break;
      case OwnRow::kDevice:
        label = "Device";
        second = device.name;
        break;
      case OwnRow::kSerialNumber:
        label = "Serial number";
        second = device.serialNumber;
        break;
      case OwnRow::kFonts:
        label = "Fonts";
        second = FontSizes(*device.fonts, device.bodySizes);
        third = FontsId(*device.fonts);
        break;
    }
  } else {
    const Acknowledgement& work = kAcknowledgements[index - OwnRows(device)];
    label = work.name;
    second = work.use;
    if (Included(work)) {
      second.append(". ").append(work.license);
    }
    third = work.holder;
  }
  return {.label = std::string(label), .second = std::move(second), .third = std::move(third), .labelBold = true};
}

ui::MenuHeading AboutHeadingAt(const AboutDevice& device, std::size_t index) {
  const std::size_t credits = OwnRows(device);
  if (index == credits) {
    return {.text = "Included in Biblionaut"};
  }
  if (index == credits + kIncluded) {
    return {.text = "With thanks to"};
  }
  return {};
}

}  // namespace bn::reader
