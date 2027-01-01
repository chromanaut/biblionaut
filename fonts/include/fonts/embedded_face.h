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

namespace bn::fonts {

// Finds the fonts that a book's style sheets name in @font-face rules
// (docs/fonts.md, Embedded fonts in the book viewer).

// A font that a rule names: its family as epub::CssFamilyKey(), its style, and
// its file's name in the ZIP.
struct FaceCandidate {
  std::uint32_t family = 0;
  bool bold = false;
  bool italic = false;
  std::array<char, epub::kMaxBookPath> path{};
  std::size_t length = 0;
};

// Reads the font `name` from the book into `file`, and returns its bytes.
// Returns an empty span if it is missing, damaged, encrypted, or too large.
// `window` is the inflater's window (core/inflate.h).
std::span<const std::uint8_t> ReadFaceFile(core::BlockFile& book, epub::ZipArchive& zip, std::string_view name,
                                           std::span<std::uint8_t> window, std::span<std::uint8_t> file) noexcept;

// The font that EmbeddedPath() looks for.
struct FaceRequest {
  std::string_view family;
  bool bold = false;
  bool italic = false;
};

// Receives the @font-face rules of one style sheet. It either finds the last
// font that matches a request (`found`), or lists every font (`count`). It
// ignores a rule with a descriptor that the book viewer does not support, and a
// rule whose `src` is not one file in the book.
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
// Lists the fonts that all of a book's style sheets name.
class FaceScan {
 public:
  // Reads one record of the ZIP directory or one chunk of a style sheet, and
  // returns true while work remains. Pass the same arguments each time. The
  // scan stops when `candidates` is full, or at its limit for records or for
  // style sheets. It skips a style sheet that exceeds what is left of the limit
  // for their total size.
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

// Finds the last font in a style sheet that matches `request`. Writes its name
// in the ZIP into `path`, and returns the name, or an empty name if no font
// matches. The host tool and the shaping check use this function and the next
// one.
std::string_view EmbeddedPath(core::ByteSource& sheet, std::string_view sheetPath, FaceRequest request,
                              std::span<char> path) noexcept;

// Finds a font as EmbeddedPath() does, and reads it as ReadFaceFile() does.
std::span<const std::uint8_t> ReadEmbeddedFace(core::BlockFile& book, epub::ZipArchive& zip, std::string_view sheetPath,
                                               FaceRequest request, std::span<std::uint8_t> window,
                                               std::span<std::uint8_t> file) noexcept;

}  // namespace bn::fonts
