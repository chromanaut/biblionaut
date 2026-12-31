#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "core/byte_source.h"
#include "epub/book_path.h"
#include "epub/css.h"
#include "epub/zip.h"

namespace bn::font_tool {

struct FaceCandidate {
  std::uint32_t family = 0;
  bool bold = false;
  bool italic = false;
  std::array<char, epub::kMaxBookPath> path{};
  std::size_t length = 0;
};

std::span<const std::uint8_t> ReadFaceFile(core::BlockFile& book, epub::ZipArchive& zip, std::string_view name,
                                           std::span<std::uint8_t> window, std::span<std::uint8_t> file) noexcept;

struct FaceRequest {
  std::string_view family;
  bool bold = false;
  bool italic = false;
};

class FaceMatch final : public epub::CssHandler {
 public:
  FaceMatch(std::string_view sheet, FaceRequest request, std::span<char> output)
      : directory_(epub::BookDirectory(sheet)), request_(request), output_(output) {}
  FaceMatch(std::string_view sheet, std::span<FaceCandidate> choices)
      : directory_(epub::BookDirectory(sheet)), choices_(choices) {}
  std::size_t count = 0;
  std::string_view found;

  void OnRuleBegin() noexcept override {}
  void OnSelector(const epub::CssSelector&) noexcept override {}
  void OnDeclaration(const epub::CssDeclaration&) noexcept override {}
  void OnRuleEnd() noexcept override {}
  void OnImport(std::string_view) noexcept override {}
  void OnDropped(epub::CssDropped, std::string_view) noexcept override {}
  bool OnFontFaceBegin() noexcept override;
  void OnFontDescriptor(std::string_view name, std::string_view value) noexcept override;
  void OnFontFaceEnd() noexcept override;

 private:
  std::string_view directory_;
  FaceRequest request_{};
  std::span<FaceCandidate> choices_;
  std::uint32_t key_ = 0;
  std::span<char> output_;
  std::array<char, epub::kMaxBookPath> candidate_{};
  std::size_t length_ = 0;
  bool valid_ = false;
  bool family_ = false;
  bool bold_ = false;
  bool italic_ = false;
};
// Each step reads one directory record or one CSS parser chunk.
class FaceScan {
 public:
  bool Step(core::BlockFile& book, epub::ZipArchive& zip, epub::ZipEntryReader& source,
            std::span<FaceCandidate> candidates) noexcept;
  std::size_t Count() const noexcept { return count_; }

 private:
  std::array<char, epub::kMaxBookPath> name_{};
  epub::ZipArchive::Cursor cursor_{};
  std::size_t count_ = 0;
  std::uint32_t remaining_ = 512 * 1024;
  unsigned sheets_ = 0;
  unsigned records_ = 0;
  epub::CssReader parser_;
  std::optional<FaceMatch> match_;
};

// Find the last matching static @font-face in one stylesheet. Writes a
// ZIP member name relative to the book root. Never a storage path.
std::string_view EmbeddedPath(core::ByteSource& sheet, std::string_view sheetPath, FaceRequest request,
                              std::span<char> path) noexcept;

// Read one unencrypted embedded face, checking size and ZIP integrity.
// The inflater window can be reused for shaping after this returns.
std::span<const std::uint8_t> ReadEmbeddedFace(core::BlockFile& book, epub::ZipArchive& zip, std::string_view sheetPath,
                                               FaceRequest request, std::span<std::uint8_t> window,
                                               std::span<std::uint8_t> file) noexcept;

}  // namespace bn::font_tool
