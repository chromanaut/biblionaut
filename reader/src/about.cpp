#include "reader/about.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "reader/version.h"
#include "ui/menu.h"

namespace bn::reader {

namespace {

// The rows above the credits.
enum BuildRow : std::uint8_t { kVersionRow, kCommitRow, kBuildRows };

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

// The first row under each heading.
constexpr std::size_t kFirstIncluded = kBuildRows;
constexpr std::size_t kFirstLearnedFrom =
    kFirstIncluded + static_cast<std::size_t>(std::ranges::count_if(kAcknowledgements, Included));

}  // namespace

std::span<const Acknowledgement> Acknowledgements() noexcept { return kAcknowledgements; }

std::size_t AboutCount() noexcept { return std::size_t{kBuildRows} + kAcknowledgements.size(); }

ui::MenuItem AboutItemAt(std::size_t index) noexcept {
  return {.kind = ui::MenuItem::Kind::kText,
          .second = true,
          .third = index >= kBuildRows,
          .heading = index == kFirstIncluded || index == kFirstLearnedFrom};
}

ui::MenuText AboutTextAt(std::size_t index) {
  switch (index) {
    case kVersionRow:
      return {.label = "Version", .second = Release(), .labelBold = true};
    case kCommitRow:
      return {.label = "Commit", .second = Commit(), .labelBold = true};
    default:
      break;
  }
  if (index >= AboutCount()) {
    return {};
  }
  const Acknowledgement& work = kAcknowledgements[index - kBuildRows];
  std::string second(work.use);
  if (Included(work)) {
    second.append(". ").append(work.license);
  }
  return {.label = std::string(work.name),
          .second = std::move(second),
          .third = std::string(work.holder),
          .labelBold = true};
}

ui::MenuHeading AboutHeadingAt(std::size_t index) {
  switch (index) {
    case kFirstIncluded:
      return {.text = "Included in Biblionaut"};
    case kFirstLearnedFrom:
      return {.text = "Learned from"};
    default:
      return {};
  }
}

}  // namespace bn::reader
