#include "characters.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/block_file.h"
#include "core/storage.h"
#include "draw/font.h"
#include "epub/bundle.h"
#include "epub/character_set.h"
#include "epub/segment.h"
#include "layout/font_coverage.h"
#include "support/one_file.h"

namespace bn::tools {

namespace {

std::string CodePoint(std::uint32_t character) {
  std::array<char, 16> text{};
  std::snprintf(text.data(), text.size(), "U+%04X", static_cast<unsigned>(character));
  return text.data();
}

// Calls `each` with every character of the set, in order.
template <typename Each>
void ForEach(const epub::CharacterSet& set, Each each) {
  for (std::size_t row = 0; row < set.Rows(); ++row) {
    const std::span<const std::uint8_t, epub::kCharacterRowBits> bits = set.RowBits(row);
    for (std::uint32_t i = 0; i < 256; ++i) {
      if (((std::uint32_t{bits[i / 8]} >> (i % 8)) & 1U) != 0) {
        each((set.RowNumber(row) << 8U) + i);
      }
    }
  }
}

}  // namespace

std::string CharacterRuns(const epub::CharacterSet& set) {
  std::string runs;
  bool open = false;
  std::uint32_t first = 0;
  std::uint32_t last = 0;
  const auto close = [&] {
    if (open) {
      runs += (runs.empty() ? "" : " ") + CodePoint(first) + (first == last ? "" : "-" + CodePoint(last));
    }
  };
  ForEach(set, [&](std::uint32_t character) {
    if (open && character == last + 1) {
      last = character;
      return;
    }
    close();
    open = true;
    first = character;
    last = character;
  });
  close();
  return runs;
}

std::string CharactersCounted(const epub::CharacterSet& set) {
  return std::to_string(set.Count()) + " in " + std::to_string(set.Rows()) + (set.Rows() == 1 ? " row" : " rows") +
         (set.Whole() ? "" : ", and more with no room");
}

bool AddBookCharacters(epub::Bundle& bundle, core::BlockFile& file, epub::CharacterSet& set, std::size_t& chapters,
                       std::size_t& notKept, std::string& error) {
  alignas(4) static std::array<std::uint8_t, epub::kBundlePageBytes> page{};
  epub::SegmentReader reader(page);
  for (std::size_t i = 0; i < bundle.Book().documents; ++i) {
    epub::BundleChapter chapter;
    if (bundle.ReadChapter(i, chapter) != epub::BundleStatus::kOk) {
      error = "cannot read a chapter's record";
      return false;
    }
    if (chapter.state != epub::ChapterState::kWhole && chapter.state != epub::ChapterState::kCutShort) {
      continue;
    }
    epub::SegmentStatus status = reader.Open(file, chapter);
    if (status == epub::SegmentStatus::kOk) {
      status = reader.ReadCharacters(set);
    }
    if (status != epub::SegmentStatus::kOk) {
      error = "chapter " + std::to_string(i) + "'s characters: " + epub::SegmentStatusName(status);
      return false;
    }
    if (!reader.CharactersKept()) {
      ++notKept;
    }
    ++chapters;
  }
  return true;
}

bool OpenFonts(const std::string& path, std::vector<std::uint8_t>& bytes, draw::FontImage& fonts, std::string& error) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    error = "cannot read " + path;
    return false;
  }
  bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  if (const draw::FontStatus status = fonts.Open(bytes); status != draw::FontStatus::kOk) {
    error = path + ": " + draw::FontStatusName(status);
    return false;
  }
  return true;
}

layout::CharactersFound CharactersBeside(epub::CharacterSet& set, draw::FontImage* fonts) {
  layout::CharactersFound found{.count = set.Count(),
                                .rows = set.Rows(),
                                .whole = set.Whole(),
                                .fonts = false,
                                .counted = 0,
                                .lacking = 0,
                                .facesUnread = false};
  if (fonts != nullptr) {
    layout::FontCoverage coverage;
    coverage.Begin(set, *fonts);
    while (coverage.Step()) {
    }
    found.fonts = true;
    found.counted = coverage.Counted();
    found.lacking = coverage.Lacking();
    found.facesUnread = coverage.FacesUnread();
  }
  return found;
}

int Characters(std::span<char* const> arguments) {
  std::vector<std::string> bundles;
  std::string fontsPath;
  for (std::size_t i = 0; i < arguments.size(); ++i) {
    if (std::string_view(arguments[i]) == "--fonts" && i + 1 < arguments.size()) {
      fontsPath = arguments[++i];
    } else {
      bundles.emplace_back(arguments[i]);
    }
  }
  if (bundles.empty()) {
    std::fprintf(stderr, "error: no bundle\n");
    return 2;
  }
  alignas(4) static std::array<std::uint8_t, epub::kCharacterSetBytes> memory{};
  epub::CharacterSet set(memory);
  std::size_t chapters = 0;
  for (const std::string& path : bundles) {
    OneFile storage(path);
    alignas(4) static std::array<std::uint8_t, 4096> buffer{};
    alignas(4) static std::array<std::uint8_t, epub::kBundlePageBytes> page{};
    core::BlockFile file(buffer);
    if (storage.Start() != core::StorageStatus::kOk ||
        file.Open(storage, "/bundle", core::OpenMode::kRead) != core::StorageStatus::kOk) {
      std::fprintf(stderr, "error: cannot read %s\n", path.c_str());
      return 1;
    }
    epub::Bundle bundle(page);
    std::string error;
    if (const epub::BundleStatus status = bundle.Open(file); status != epub::BundleStatus::kOk) {
      std::fprintf(stderr, "error: %s: %s\n", path.c_str(), epub::BundleStatusName(status));
      return 1;
    }
    std::size_t notKept = 0;
    if (!AddBookCharacters(bundle, file, set, chapters, notKept, error)) {
      std::fprintf(stderr, "error: %s: %s\n", path.c_str(), error.c_str());
      return 1;
    }
    if (notKept > 0) {
      std::fprintf(stderr, "error: %s: the characters of %zu of its chapters were not kept\n", path.c_str(), notKept);
      return 1;
    }
  }

  // The characters that a preset must provide: those of the books'
  // characters that a page draws, and those that the firmware draws itself.
  alignas(4) static std::array<std::uint8_t, epub::kCharacterSetBytes> drawnMemory{};
  epub::CharacterSet drawn(drawnMemory);
  ForEach(set, [&drawn](std::uint32_t character) {
    if (layout::FontCoverage::Counts(character)) {
      drawn.Add(character);
    }
  });
  for (const layout::CharacterRun& run : layout::kReaderCharacters) {
    for (std::uint32_t character = run.first; character <= run.last; ++character) {
      drawn.Add(character);
    }
  }

  std::printf("# %zu %s, %zu %s: characters %s.\n", bundles.size(), bundles.size() == 1 ? "bundle" : "bundles",
              chapters, chapters == 1 ? "chapter" : "chapters", CharactersCounted(set).c_str());
  if (!fontsPath.empty()) {
    std::vector<std::uint8_t> bytes;
    draw::FontImage fonts;
    std::string error;
    if (!OpenFonts(fontsPath, bytes, fonts, error)) {
      std::fprintf(stderr, "error: %s\n", error.c_str());
      return 1;
    }
    const layout::CharactersFound found = CharactersBeside(set, &fonts);
    std::printf("# %lu drawn, %lu of them in no face of %s%s%s%s\n", static_cast<unsigned long>(found.counted),
                static_cast<unsigned long>(found.lacking), fontsPath.c_str(),
                found.facesUnread ? ", whose faces were not all read" : "", found.lacking == 0 ? "" : ": ",
                found.lacking == 0 ? "" : CharacterRuns(set).c_str());
  }
  if (!drawn.Whole()) {
    std::fprintf(stderr, "error: the characters need more than %zu rows\n", epub::kCharacterSetRows);
    return 1;
  }
  std::printf("characters %s\n", CharacterRuns(drawn).c_str());
  return 0;
}

}  // namespace bn::tools
