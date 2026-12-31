#include "font/embedded_face.h"

#include <algorithm>
#include <array>

#include "core/text.h"
#include "epub/book_path.h"
#include "epub/css.h"

namespace bn::font_tool {
namespace {
using core::SameButForCase;
using core::TrimAsciiSpace;

// Accept a single local URL. Do not silently drop constraints we cannot
// evaluate (unicode-range, variable weight, or an alternate source list).
std::string_view Source(std::string_view value) {
  if (!SameButForCase(core::First(value, 4), "url(")) {
    return {};
  }
  const auto close = value.find(')');
  if (close == std::string_view::npos) {
    return {};
  }
  const auto tail = TrimAsciiSpace(core::After(value, close + 1));
  if (!tail.empty() && !SameButForCase(tail, "format('truetype')") && !SameButForCase(tail, "format(\"truetype\")") &&
      !SameButForCase(tail, "format('opentype')") && !SameButForCase(tail, "format(\"opentype\")")) {
    return {};
  }
  auto url = TrimAsciiSpace(core::After(core::First(value, close), 4));
  if (url.size() >= 2 && (url.front() == '"' || url.front() == '\'') && url.back() == url.front()) {
    url.remove_prefix(1);
    url.remove_suffix(1);
  }
  if (url.starts_with("//") || url.find_first_of(":?#\\\"'") != std::string_view::npos) {
    return {};
  }
  return url;
}

}  // namespace

bool FaceMatch::OnFontFaceBegin() noexcept {
  key_ = 0;
  valid_ = true;
  family_ = bold_ = italic_ = false;
  length_ = 0;
  return true;
}

void FaceMatch::OnFontDescriptor(std::string_view name, std::string_view value) noexcept {
  if (SameButForCase(name, "font-family")) {
    std::array<char, epub::CssReader::kMaxDeclaration> family{};
    key_ = epub::CssFamilyKey(value);
    const auto actual = epub::CssNextFamily(value, family);
    family_ = !actual.empty() && value.empty() && (!choices_.empty() || SameButForCase(actual, request_.family));
  } else if (SameButForCase(name, "font-weight")) {
    bold_ = SameButForCase(value, "bold") || value == "700";
    valid_ &= bold_ || SameButForCase(value, "normal") || value == "400";
  } else if (SameButForCase(name, "font-style")) {
    italic_ = SameButForCase(value, "italic");
    valid_ &= italic_ || SameButForCase(value, "normal");
  } else if (SameButForCase(name, "src")) {
    length_ = epub::ResolveBookPath(directory_, Source(value), candidate_);
  } else if (!SameButForCase(name, "font-display")) {
    valid_ = false;
  }
}

void FaceMatch::OnFontFaceEnd() noexcept {
  if (valid_ && family_ && length_ != 0 && key_ != 0 && count < choices_.size()) {
    auto& choice = choices_[count++];
    choice.family = key_;
    choice.bold = bold_;
    choice.italic = italic_;
    choice.length = length_;
    std::copy_n(candidate_.begin(), length_, choice.path.begin());
    return;
  }
  if (valid_ && family_ && length_ != 0 && bold_ == request_.bold && italic_ == request_.italic) {
    found = {};
    if (length_ <= output_.size()) {
      std::copy_n(candidate_.begin(), length_, output_.begin());
      found = {output_.data(), length_};
    }
  }
}

std::string_view EmbeddedPath(core::ByteSource& sheet, std::string_view sheetPath, FaceRequest request,
                              std::span<char> path) noexcept {
  FaceMatch match(sheetPath, request, path);
  epub::CssReader reader;
  return reader.Read(sheet, match) == epub::CssStatus::kOk ? match.found : std::string_view{};
}

std::span<const std::uint8_t> ReadEmbeddedFace(core::BlockFile& book, epub::ZipArchive& zip, std::string_view sheetPath,
                                               FaceRequest request, std::span<std::uint8_t> window,
                                               std::span<std::uint8_t> file) noexcept {
  const auto css = zip.Find(sheetPath);
  epub::ZipEntryReader reader(window);
  if (!css || css->size > 512 * 1024 || reader.Open(book, *css) != epub::ZipStatus::kOk) {
    return {};
  }
  std::array<char, epub::kMaxBookPath> path{};
  const auto name = EmbeddedPath(reader, sheetPath, request, path);
  if (!reader.Finished() || name.empty()) {
    return {};
  }
  return ReadFaceFile(book, zip, name, window, file);
}

bool FaceScan::Step(core::BlockFile& book, epub::ZipArchive& zip, epub::ZipEntryReader& source,
                    std::span<FaceCandidate> candidates) noexcept {
  if (match_) {
    if (parser_.Step()) {
      return true;
    }
    if (parser_.Status() == epub::CssStatus::kOk && source.Finished()) {
      count_ += match_->count;
    }
    match_.reset();
    return true;
  }
  if (records_ >= 2048 || sheets_ >= 32 || count_ == candidates.size()) {
    return false;
  }
  ++records_;
  epub::ZipEntry entry;
  const auto status = zip.Next(cursor_, entry, name_);
  if (status != epub::ZipStatus::kOk) {
    return status == epub::ZipStatus::kUnsupported;
  }
  if (entry.nameLength > name_.size() || entry.nameLength < 4 || entry.size > remaining_) {
    return true;
  }
  const std::string_view path(name_.data(), entry.nameLength);
  if (SameButForCase(core::After(path, path.size() - 4), ".css")) {
    ++sheets_;
    remaining_ -= entry.size;
    if (source.Open(book, entry) == epub::ZipStatus::kOk) {
      match_.emplace(path, candidates.subspan(count_));
      parser_.Begin(source, *match_);
    }
  }
  return true;
}

std::span<const std::uint8_t> ReadFaceFile(core::BlockFile& book, epub::ZipArchive& zip, std::string_view name,
                                           std::span<std::uint8_t> window, std::span<std::uint8_t> file) noexcept {
  epub::ZipEntryReader reader(window);
  const auto font = zip.Find(name);
  if (!font || font->size < 12 || font->size > file.size() || font->size > 16 * 1024 * 1024 ||
      reader.Open(book, *font) != epub::ZipStatus::kOk) {
    return {};
  }
  const auto bytes = file.first(font->size);
  auto remaining = bytes;
  while (!remaining.empty()) {
    const auto n = reader.Read(remaining);
    if (n <= 0) {
      return {};
    }
    remaining = remaining.subspan(static_cast<std::size_t>(n));
  }
  return reader.Finished() ? bytes : std::span<const std::uint8_t>{};
}
}  // namespace bn::font_tool
