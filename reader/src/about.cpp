#include "reader/about.h"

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
#include "reader/version.h"
#include "ui/menu.h"

namespace bn::reader {

namespace {

// The rows above the credits, in order.
enum class OwnRow : std::uint8_t { kVersion, kCommit, kDevice, kSerialNumber, kFonts };
constexpr std::array kOwnRows = {OwnRow::kVersion, OwnRow::kCommit, OwnRow::kDevice, OwnRow::kSerialNumber,
                                 OwnRow::kFonts};

constexpr std::string_view kMit = "MIT License";
constexpr std::string_view kApache = "Apache License 2.0";

// The included projects come first: linked software, then data, then panel
// tables. The projects that we learned from follow, without a license. The menu
// truncates long lines, so each line has at most 38 characters, which fit on
// every device.
constexpr std::array kAcknowledgements = {
    Acknowledgement{.name = "ESP-IDF", .use = "System software", .license = kApache, .holder = "Espressif Systems"},
    Acknowledgement{
        .name = "FreeRTOS", .use = "Tasks", .license = kMit, .holder = "Amazon.com, Inc. or its affiliates"},
    Acknowledgement{.name = "FatFs", .use = "Memory card", .license = "FatFs License", .holder = "ChaN"},
    Acknowledgement{
        .name = "OpenBSD's SD card driver", .use = "Memory card", .license = "ISC License", .holder = "Uwe Stuehler"},
    Acknowledgement{.name = "TLSF", .use = "Memory", .license = "BSD 3-Clause License", .holder = "Matthew Conte"},
    Acknowledgement{.name = "Mbed TLS", .use = "Checksums", .license = kApache, .holder = "The Mbed TLS Contributors"},
    Acknowledgement{.name = "UBSan runtime",
                    .use = "Error checks",
                    .license = "BSD 2-Clause License",
                    .holder = "Linaro Limited, Jiří Zárevúcky"},
    Acknowledgement{.name = "RISC-V headers",
                    .use = "Processor",
                    .license = "BSD 3-Clause License",
                    .holder = "The University of California"},
    Acknowledgement{.name = "Xtensa support code",
                    .use = "Processor",
                    .license = kMit,
                    .holder = "Cadence Design Systems, Tensilica"},
    Acknowledgement{.name = "GCC's runtime libraries",
                    .use = "C++",
                    .license = "GPL 3.0 with an exception",
                    .holder = "Free Software Foundation"},
    Acknowledgement{.name = "picolibc",
                    .use = "C library",
                    .license = "BSD licenses",
                    .holder = "Keith Packard, Red Hat and others"},
    Acknowledgement{.name = "Expat", .use = "Reading XML", .license = kMit, .holder = "Expat maintainers and others"},
    Acknowledgement{.name = "TeX's hyphenation patterns",
                    .use = "English words",
                    .license = "Free with its notice",
                    .holder = "Gerard D.C. Kuiken, Donald E. Knuth"},
    Acknowledgement{.name = "Unicode", .use = "Characters", .license = "Unicode License v3", .holder = "Unicode, Inc."},
    Acknowledgement{.name = "OpenX4 E-Paper Community SDK",
                    .use = "X4 and X3",
                    .license = kMit,
                    .holder = "Open X4 E-Paper Contributors"},
    Acknowledgement{.name = "papyrix-reader", .use = "X3", .license = kMit, .holder = "Pavel Liashkov"},
    Acknowledgement{.name = "FreeInk", .use = "Several devices", .license = kMit, .holder = "FreeInk"},
    Acknowledgement{.name = "Metalio's firmware",
                    .use = "E-Ink 4 and 4 Plus",
                    .license = kMit,
                    .holder = "CloudZao, Shenzhen Xinzhi"},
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

// The row at `index`, or none if a credit is there.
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

// The sizes that the image has, such as "22 to 38 pixels".
std::string FontSizes(const draw::FontImage& fonts) {
  std::uint16_t least = fonts.FaceAt(0).Size();
  std::uint16_t most = least;
  for (std::size_t index = 1; index < fonts.Faces(); ++index) {
    const std::uint16_t size = fonts.FaceAt(index).Size();
    least = std::min(least, size);
    most = std::max(most, size);
  }
  std::array<char, 24> text{};
  if (most == least) {
    std::snprintf(text.data(), text.size(), "%u pixels", unsigned{least});
  } else {
    std::snprintf(text.data(), text.size(), "%u to %u pixels", unsigned{least}, unsigned{most});
  }
  return text.data();
}

// The image's layout checksum, which covers everything about the fonts that can
// move text on a page, but not the glyphs' pixels. Empty for an older image, which
// has none.
std::string FontsId(const draw::FontImage& fonts) {
  std::array<char, 12> text{};
  if (const std::optional<std::uint32_t> checksum = fonts.LayoutChecksum()) {
    std::snprintf(text.data(), text.size(), "ID %08" PRIX32, *checksum);
  }
  return text.data();
}

}  // namespace

std::span<const Acknowledgement> Acknowledgements() noexcept { return kAcknowledgements; }

std::size_t AboutCount(const AboutDevice& device) noexcept { return OwnRows(device) + kAcknowledgements.size(); }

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
        second = FontSizes(*device.fonts);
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
