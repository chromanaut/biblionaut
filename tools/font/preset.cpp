#include "font/preset.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <utility>

namespace bn::font_tool {

namespace {

// True for a path that is not relative to a folder: one that begins at a
// root, such as "/", or on Windows "C:\" and the like.
bool IsAbsolute(std::string_view path) { return std::filesystem::path(path).has_root_directory(); }

constexpr std::array<std::string_view, 5> kRoleNames = {"serif", "sans", "mono", "fallback", "ui"};
constexpr std::array<std::string_view, 4> kStyleNames = {"regular", "bold", "italic", "bold-italic"};

std::string_view Trimmed(std::string_view text) {
  const std::size_t first = text.find_first_not_of(" \t\r");
  if (first == std::string_view::npos) {
    return {};
  }
  const std::size_t last = text.find_last_not_of(" \t\r");
  return text.substr(first, last - first + 1);
}

// Returns the first word of `text`, and sets `text` to what follows the
// word and the spaces after it.
std::string_view FirstWord(std::string_view& text) {
  const std::size_t end = std::min(text.find_first_of(" \t"), text.size());
  const std::string_view word = text.substr(0, end);
  text = Trimmed(text.substr(end));
  return word;
}

bool ReadCodePoint(std::string_view text, std::uint32_t& value) {
  if (text.size() < 3 || (text[0] != 'U' && text[0] != 'u') || text[1] != '+') {
    return false;
  }
  const std::string_view digits = text.substr(2);
  const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), value, 16);
  return error == std::errc{} && end == digits.data() + digits.size() && value <= 0x10FFFF;
}

std::string At(std::size_t line, const std::string& what) { return "line " + std::to_string(line) + ": " + what; }

}  // namespace

bool ReadCodePoints(std::string_view text, CodePoints& codePoints) {
  const std::size_t dash = text.find('-');
  std::uint32_t first = 0;
  if (dash == std::string_view::npos) {
    if (!ReadCodePoint(text, first)) {
      return false;
    }
    codePoints = {first, first};
    return true;
  }
  std::uint32_t last = 0;
  if (!ReadCodePoint(text.substr(0, dash), first) || !ReadCodePoint(text.substr(dash + 1), last) || last < first) {
    return false;
  }
  codePoints = {first, last};
  return true;
}

std::string_view RoleName(draw::FaceRole role) { return kRoleNames.at(std::size_t{std::to_underlying(role)}); }
std::string_view StyleName(std::uint8_t style) { return kStyleNames.at(style); }

const std::vector<CodePoints>& DefaultCharacters() {
  static const std::vector<CodePoints> kDefault = {
      {0x0020, 0x007E},  // Basic Latin
      {0x00A0, 0x024F},  // Latin-1, Latin Extended-A and -B
      {0x0250, 0x02FF},  // IPA, spacing modifier letters
      {0x0300, 0x036F},  // Combining marks
      {0x0370, 0x03FF},  // Greek and Coptic
      {0x0400, 0x052F},  // Cyrillic and its supplement
      {0x1E00, 0x1EFF},  // Latin Extended Additional
      {0x1F00, 0x1FFF},  // Greek Extended
      {0x2000, 0x206F},  // General punctuation
      {0x20A0, 0x20CF},  // Currency
      {0x2100, 0x218F},  // Letterlike symbols, number forms
      {0x2190, 0x21FF},  // Arrows
      {0x2200, 0x22FF},  // Mathematical operators
      {0xFB00, 0xFB06},  // Latin ligatures
      {0xFFFD, 0xFFFD},  // The replacement character, drawn for a byte that is not UTF-8
  };
  return kDefault;
}

const std::vector<CodePoints>& DefaultOutlines() {
  // The capitals: each run goes from its first code point to its last, and
  // includes every one or every other one, since parts of the alphabets
  // alternate capitals and lowercase letters.
  struct Run {
    std::uint32_t first;
    std::uint32_t last;
    std::uint32_t step;
  };
  static const std::vector<Run> kCapitals = {
      {0x0041, 0x005A, 1}, {0x00C0, 0x00D6, 1}, {0x00D8, 0x00DE, 1}, {0x0100, 0x0136, 2}, {0x0139, 0x0147, 2},
      {0x014A, 0x0178, 2}, {0x0179, 0x017D, 2}, {0x0181, 0x0182, 1}, {0x0184, 0x0186, 2}, {0x0187, 0x0189, 2},
      {0x018A, 0x018B, 1}, {0x018E, 0x0191, 1}, {0x0193, 0x0194, 1}, {0x0196, 0x0198, 1}, {0x019C, 0x019D, 1},
      {0x019F, 0x01A0, 1}, {0x01A2, 0x01A6, 2}, {0x01A7, 0x01A9, 2}, {0x01AC, 0x01AE, 2}, {0x01AF, 0x01B1, 2},
      {0x01B2, 0x01B3, 1}, {0x01B5, 0x01B7, 2}, {0x01B8, 0x01B8, 1}, {0x01BC, 0x01BC, 1}, {0x01C4, 0x01C5, 1},
      {0x01C7, 0x01C8, 1}, {0x01CA, 0x01CB, 1}, {0x01CD, 0x01DB, 2}, {0x01DE, 0x01EE, 2}, {0x01F1, 0x01F2, 1},
      {0x01F4, 0x01F6, 2}, {0x01F7, 0x01F8, 1}, {0x01FA, 0x0232, 2}, {0x023A, 0x023B, 1}, {0x023D, 0x023E, 1},
      {0x0241, 0x0243, 2}, {0x0244, 0x0246, 1}, {0x0248, 0x024E, 2}, {0x0370, 0x0372, 2}, {0x0376, 0x0376, 1},
      {0x037F, 0x037F, 1}, {0x0386, 0x0388, 2}, {0x0389, 0x038A, 1}, {0x038C, 0x038E, 2}, {0x038F, 0x0391, 2},
      {0x0392, 0x03A1, 1}, {0x03A3, 0x03AB, 1}, {0x03CF, 0x03CF, 1}, {0x03D2, 0x03D4, 1}, {0x03D8, 0x03EE, 2},
      {0x03F4, 0x03F4, 1}, {0x03F7, 0x03F9, 2}, {0x03FA, 0x03FA, 1}, {0x03FD, 0x042F, 1}, {0x0460, 0x0480, 2},
      {0x048A, 0x04C0, 2}, {0x04C1, 0x04CD, 2}, {0x04D0, 0x052E, 2},
  };
  static const std::vector<CodePoints> kOutlines = [] {
    std::vector<CodePoints> all = {{0x0022, 0x0022}, {0x0027, 0x0027}, {0x0030, 0x0039}, {0x00A1, 0x00A1},
                                   {0x00AB, 0x00AB}, {0x00BB, 0x00BB}, {0x00BF, 0x00BF}, {0x2018, 0x201A},
                                   {0x201C, 0x201E}, {0x2039, 0x203A}};
    for (const Run& run : kCapitals) {
      if (run.step == 1) {
        all.emplace_back(run.first, run.last);
      } else {
        for (std::uint32_t codePoint = run.first; codePoint <= run.last; codePoint += run.step) {
          all.emplace_back(codePoint, codePoint);
        }
      }
    }
    return all;
  }();
  return kOutlines;
}

namespace {

// Adds the settings in one preset's text to `preset`. Returns false, and
// sets the preset's error, at the first line that is wrong.
bool AddPreset(Preset& preset, std::string_view text, std::string_view folder) {
  std::array<std::optional<std::uint8_t>, kRoleNames.size()> active{};
  std::size_t lineNumber = 0;
  while (!text.empty()) {
    ++lineNumber;
    const std::size_t end = std::min(text.find('\n'), text.size());
    std::string_view line = text.substr(0, end);
    text = text.substr(std::min(end + 1, text.size()));
    line = Trimmed(line.substr(0, std::min(line.find('#'), line.size())));
    if (line.empty()) {
      continue;
    }
    const std::string_view word = FirstWord(line);
    if (word == "family") {
      const auto role = FirstWord(line);
      if ((role != "serif" && role != "sans") || !draw::ValidFamilyName(line)) {
        preset.error = At(lineNumber, "family needs serif or sans and a UTF-8 name of 1 to 46 bytes");
        return false;
      }
      const auto kind = role == "serif" ? draw::FaceRole::kSerif : draw::FaceRole::kSans;
      if (preset.families.size() >= draw::kMostFontFamilies) {
        preset.error = At(lineNumber, "too many named families");
        return false;
      }
      std::uint8_t number = 0;
      for (const auto& family : preset.families) {
        if (family.name == line) {
          preset.error = At(lineNumber, "duplicate family name " + std::string(line));
          return false;
        }
        if (family.id.kind == kind) {
          ++number;
        }
      }
      if (number == 0 &&
          std::ranges::any_of(preset.faces, [kind](const FaceFile& file) { return file.role == kind; })) {
        preset.error = At(lineNumber, "name every family of the same role");
        return false;
      }
      active[std::to_underlying(kind)] = number;
      preset.families.push_back({{kind, number}, std::string(line)});
      continue;
    }
    if (word == "runtime-reading") {
      if (!line.empty()) {
        preset.error = At(lineNumber, "runtime-reading is a line by itself, with nothing after it");
        return false;
      }
      preset.runtimeReading = true;
      continue;
    }
    if (word == "sizes" || word == "ui-sizes") {
      auto& sizes = word == "sizes" ? preset.sizes : preset.uiSizes;
      if (line.empty()) {
        preset.error = At(lineNumber, "no sizes are given");
        return false;
      }
      while (!line.empty()) {
        const std::string_view number = FirstWord(line);
        unsigned size = 0;
        const auto [at, error] = std::from_chars(number.data(), number.data() + number.size(), size);
        if (error != std::errc{} || at != number.data() + number.size() || size < kSmallestSize ||
            size > kLargestSize) {
          preset.error = At(lineNumber, "a size is a number of pixels from " + std::to_string(kSmallestSize) + " to " +
                                            std::to_string(kLargestSize) + ", not '" + std::string(number) + "'");
          return false;
        }
        sizes.push_back(static_cast<std::uint16_t>(size));
      }
      continue;
    }
    if (word == "characters") {
      while (!line.empty()) {
        const std::string_view range = FirstWord(line);
        CodePoints codePoints;
        if (range == "default") {
          preset.characters.insert(preset.characters.end(), DefaultCharacters().begin(), DefaultCharacters().end());
        } else if (ReadCodePoints(range, codePoints)) {
          preset.characters.push_back(codePoints);
        } else {
          preset.error = At(
              lineNumber, "characters are written default, U+0041 or U+0041-U+005A, not '" + std::string(range) + "'");
          return false;
        }
      }
      continue;
    }
    if (word == "outlines") {
      while (!line.empty()) {
        const std::string_view range = FirstWord(line);
        CodePoints codePoints;
        if (range == "capitals") {
          preset.outlines.insert(preset.outlines.end(), DefaultOutlines().begin(), DefaultOutlines().end());
        } else if (ReadCodePoints(range, codePoints)) {
          preset.outlines.push_back(codePoints);
        } else {
          preset.error = At(lineNumber,
                            "outlines are written capitals, U+0041 or U+0041-U+005A, not '" + std::string(range) + "'");
          return false;
        }
      }
      continue;
    }
    if (word == "small-capitals") {
      if (!line.empty()) {
        preset.error = At(lineNumber, "small-capitals is a line by itself, with nothing after it");
        return false;
      }
      preset.smallCapitals = true;
      continue;
    }
    if (word == "oldstyle-figures") {
      if (!line.empty()) {
        preset.error = At(lineNumber, "oldstyle-figures is a line by itself, with nothing after it");
        return false;
      }
      preset.oldstyleFigures = true;
      continue;
    }
    const auto role = std::ranges::find(kRoleNames, word);
    if (role == kRoleNames.end()) {
      preset.error = At(lineNumber,
                        "a line begins with sizes, ui-sizes, runtime-reading, characters, family, outlines, "
                        "small-capitals, oldstyle-figures, or a "
                        "role (serif, sans, mono, fallback, ui), not '" +
                            std::string(word) + "'");
      return false;
    }
    const std::string_view styleWord = FirstWord(line);
    const auto style = std::ranges::find(kStyleNames, styleWord);
    if (style == kStyleNames.end()) {
      preset.error =
          At(lineNumber, "a style is regular, italic, bold or bold-italic, not '" + std::string(styleWord) + "'");
      return false;
    }
    if (line.empty()) {
      preset.error = At(lineNumber, "no font file is named");
      return false;
    }
    FaceFile face{
        .role = static_cast<draw::FaceRole>(role - kRoleNames.begin()),
        .style = static_cast<std::uint8_t>(style - kStyleNames.begin()),
        .path = IsAbsolute(line) || folder.empty() ? std::string(line) : std::string(folder) + "/" + std::string(line),
        .line = lineNumber};
    const auto family = active[std::to_underlying(face.role)];
    if (!family &&
        std::ranges::any_of(preset.families, [&](const NamedFamily& named) { return named.id.kind == face.role; })) {
      preset.error = At(lineNumber, "name every family of the same role");
      return false;
    }
    face.family = family.value_or(0);
    // The fallback may be named more than once for a style: each file after
    // the first supplies the glyphs that those before it lack.
    for (const FaceFile& named : preset.faces) {
      if (named.role == face.role && named.family == face.family && named.style == face.style &&
          face.role != draw::FaceRole::kFallback) {
        preset.error = At(lineNumber, std::string(RoleName(face.role)) + " " + std::string(StyleName(face.style)) +
                                          " was named already, on line " + std::to_string(named.line));
        return false;
      }
    }
    preset.faces.push_back(std::move(face));
  }
  return true;
}

// The checks that apply to a preset once all of it has been read.
void FinishPreset(Preset& preset) {
  if (preset.sizes.empty()) {
    preset.error = "no sizes are given";
    return;
  }
  if (preset.faces.empty()) {
    preset.error = "no faces are named";
    return;
  }
  for (const auto& named : preset.families) {
    if (std::ranges::none_of(preset.faces, [&](const FaceFile& file) {
          return file.role == named.id.kind && file.family == named.id.number && file.style == 0;
        })) {
      preset.error = named.name + " needs a regular face";
      return;
    }
  }
  const auto isUi = [](const FaceFile& file) { return file.role == draw::FaceRole::kUi; };
  if (!preset.uiSizes.empty() || std::ranges::any_of(preset.faces, isUi)) {
    if (std::ranges::none_of(preset.faces, [&](const FaceFile& file) { return isUi(file) && file.style == 0; })) {
      preset.error = "the interface needs a regular face";
      return;
    }
  }
  for (auto* sizes : {&preset.sizes, &preset.uiSizes}) {
    std::ranges::sort(*sizes);
    sizes->erase(std::ranges::unique(*sizes).begin(), sizes->end());
  }
  preset.ok = true;
}

}  // namespace

Preset ReadPreset(std::string_view text, std::string_view folder) {
  Preset preset;
  if (AddPreset(preset, text, folder)) {
    FinishPreset(preset);
  }
  return preset;
}

Preset ReadPresets(std::span<const PresetText> presets) {
  Preset preset;
  for (const PresetText& one : presets) {
    if (!AddPreset(preset, one.text, one.folder)) {
      preset.error.insert(0, one.name + ": ");
      return preset;
    }
  }
  FinishPreset(preset);
  return preset;
}

bool ReplaceReadingFamilies(Preset& preset, std::string_view text, std::string_view folder) {
  preset.ok = false;
  Preset reading;
  if (!AddPreset(reading, text, folder)) {
    preset.error = reading.error;
    return false;
  }
  if (reading.families.empty() || !reading.sizes.empty() || !reading.uiSizes.empty() || !reading.characters.empty() ||
      !reading.outlines.empty() || reading.runtimeReading || reading.smallCapitals || reading.oldstyleFigures ||
      std::ranges::any_of(reading.faces, [](const FaceFile& file) {
        return file.role != draw::FaceRole::kSerif && file.role != draw::FaceRole::kSans;
      })) {
    preset.error = "a reading preset takes only named serif and sans families and their styles";
    return false;
  }
  for (const auto& family : reading.families) {
    if (family.id.number != 0) {
      preset.error = "only one family per reading role fits in the partition";
      return false;
    }
    for (auto& named : preset.families) {
      if (named.id == family.id) {
        named.name = family.name;
      }
    }
    for (auto& file : preset.faces) {
      if (file.role != family.id.kind) {
        continue;
      }
      const auto found = std::ranges::find_if(reading.faces, [&](const FaceFile& replacement) {
        return replacement.role == file.role && replacement.style == file.style;
      });
      if (found == reading.faces.end()) {
        preset.error = family.name + " needs a " + std::string(StyleName(file.style)) + " face";
        return false;
      }
      file.path = found->path;
    }
  }
  if (reading.faces.size() != 4 * reading.families.size() || preset.families.size() != 2 ||
      preset.families[0].name == preset.families[1].name) {
    preset.error = "name each reading family once, with a different name for serif and sans";
    return false;
  }
  preset.ok = true;
  return true;
}

}  // namespace bn::font_tool
