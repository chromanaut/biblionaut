#pragma once

#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include <array>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/block_file.h"
#include "core/endian.h"

namespace bn::fonts {

// Reads Chinese, Japanese, and Korean glyphs from the optional file kPath on
// the card, which tools/font/cjk.py makes (docs/fonts.md, Chinese, Japanese,
// and Korean text).
//
// The file begins with "CJK1" and a 32-bit offset for the start of each block
// of kBlock code points below kLimit, and for the end of the last. A block is a
// TrueType file of at most 1 MiB with the glyphs of those code points, or is
// empty. FreeType reads a block from the card through a stream, so only its
// tables and the outlines that it draws are in memory. Use this class only on
// the font worker.
class CjkFace {
 public:
  static constexpr std::string_view kPath = "/fonts/cjk.bin";
  static constexpr std::uint32_t kLimit = 0x40000;
  static constexpr std::uint32_t kBlock = 512;
  static constexpr std::uint32_t kHeader = 4 + 4 * (kLimit / kBlock + 1);

  // Returns whether the card has the file and its offsets are valid. Layout
  // gives these characters fixed widths only if this returns true. This reads
  // every offset, so call it once for each book.
  static bool Available(core::Storage& card) noexcept {
    std::array<std::uint8_t, 512> buffer{};
    core::BlockFile file(buffer);
    std::array<std::uint8_t, 4> word{};
    if (file.Open(card, kPath, core::OpenMode::kRead) != core::StorageStatus::kOk || file.Size() <= kHeader ||
        !file.ReadExactly(word) || core::LoadLe32(word, 0) != 0x314b4a43U) {
      return false;
    }
    auto previous = kHeader;
    for (unsigned i = 0; i <= kLimit / kBlock; ++i) {
      if (!file.ReadExactly(word)) {
        return false;
      }
      const auto offset = core::LoadLe32(word, 0);
      if ((i == 0 && offset != kHeader) || offset < previous) {
        return false;
      }
      previous = offset;
    }
    return previous == file.Size();
  }

  explicit CjkFace(std::span<std::uint8_t> buffer) : file_(buffer) {}
  ~CjkFace() = default;
  CjkFace(const CjkFace&) = delete;
  CjkFace& operator=(const CjkFace&) = delete;

  // Opens the block of `code` in `face` at `pixels`, unless it is already open,
  // and closes the previous block. The caller must close the last block before
  // it destroys this object. Returns false if the file has no block for `code`.
  // Do not use `face` after a failure, except to close it.
  bool Select(core::Storage& card, FT_Library library, std::uint32_t code, unsigned pixels, FT_Face& face) {
    if (code >= kLimit) {
      return false;
    }
    const auto block = code / kBlock;
    if (face && block == current_) {
      return true;
    }
    if (face) {
      FT_Done_Face(face);
      face = nullptr;
    }
    if (!file_.IsOpen()) {
      std::array<std::uint8_t, 4> magic{};
      if (file_.Open(card, kPath, core::OpenMode::kRead) != core::StorageStatus::kOk || !file_.ReadExactly(magic) ||
          core::LoadLe32(magic, 0) != 0x314b4a43U) {
        return false;
      }
    }
    std::array<std::uint8_t, 8> pair{};
    if (!file_.ReadAt(4 + block * 4, pair)) {
      return false;
    }
    start_ = core::LoadLe32(pair, 0);
    const auto end = core::LoadLe32(pair, 4);
    if (start_ < kHeader || start_ >= end || end > file_.Size() || end - start_ > 1024U * 1024U) {
      return false;
    }
    stream_ = {};
    stream_.size = end - start_;
    stream_.descriptor.pointer = this;
    stream_.read = Read;
    FT_Open_Args args{};
    args.flags = FT_OPEN_STREAM;
    args.stream = &stream_;
    if (FT_Open_Face(library, &args, 0, &face) != 0) {
      face = nullptr;
      return false;
    }
    current_ = block;
    return FT_Set_Pixel_Sizes(face, 0, pixels) == 0;
  }

 private:
  static unsigned long Read(FT_Stream stream, unsigned long offset, unsigned char* buffer, unsigned long count) {
    if (offset > stream->size || count > stream->size - offset) {
      return count == 0 ? 1UL : 0UL;
    }
    if (count == 0) {
      return 0;
    }
    auto& self = *static_cast<CjkFace*>(stream->descriptor.pointer);
    return self.file_.ReadAt(self.start_ + static_cast<std::uint32_t>(offset), {buffer, count}) ? count : 0;
  }
  core::BlockFile file_;
  FT_StreamRec stream_{};
  std::uint32_t start_ = 0;
  std::uint32_t current_ = kLimit;
};
}  // namespace bn::fonts
