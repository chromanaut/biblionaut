#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <utility>
#include <vector>

// Builds GIF files in memory for tests, with its own LZW encoder. It also
// computes, in the plainest way, the gray that each of a picture's pixels
// should have: one pixel of the screen at a time, from the image's indices and
// its color table. It shares nothing with GifReader except the rule in
// draw/gray.h, which it restates.

namespace bn::test {

using GifColour = std::array<std::uint8_t, 3>;

// One image of a GIF file: where it lies on the screen, its own color table if
// it has one, and its pixels' indices, row by row.
struct GifImage {
  std::uint16_t left = 0;
  std::uint16_t top = 0;
  std::uint16_t width = 1;
  std::uint16_t height = 1;
  std::vector<GifColour> table;  // Its own table: none, or 2, 4, ... 256 entries.
  bool interlaced = false;
  std::vector<std::uint8_t> indices;
};

// How the encoder writes an image's codes.
struct LzwOptions {
  unsigned minimumSize =
      0;  // The code size that the data begins with: 0 for the smallest that holds every index, and at least 2.
  bool clearFirst = true;      // A clear code before everything, as encoders write one.
  bool clearWhenFull = true;   // A clear code when the table is full; without one, codes continue with the full table.
  std::size_t clearAfter = 0;  // A clear code after this many codes since the last one, if not 0.
  bool endCode = true;         // The end code after the last pixel.
};

// The smallest code size that holds every index of `indices`, and at least 2.
inline unsigned LeastCodeSize(std::span<const std::uint8_t> indices) {
  unsigned size = 2;
  for (const std::uint8_t index : indices) {
    while ((1U << size) <= index) {
      ++size;
    }
  }
  return size;
}

// Writes codes a variable number of bits at a time, the lowest first.
class LzwBits {
 public:
  void Put(std::uint32_t code, unsigned size) {
    bits_ |= static_cast<std::uint64_t>(code) << count_;
    count_ += size;
    while (count_ >= 8) {
      bytes_.push_back(static_cast<std::uint8_t>(bits_ & 0xFFU));
      bits_ >>= 8U;
      count_ -= 8;
    }
  }
  std::vector<std::uint8_t> Done() {
    if (count_ > 0) {
      bytes_.push_back(static_cast<std::uint8_t>(bits_ & 0xFFU));
    }
    bits_ = 0;
    count_ = 0;
    return std::move(bytes_);
  }

 private:
  std::vector<std::uint8_t> bytes_;
  std::uint64_t bits_ = 0;
  unsigned count_ = 0;
};

// GIF's LZW: compresses `indices` with codes that begin at `minimumSize` plus
// one bit and grow to 12 bits. The table gains a string with each code that the
// encoder writes, and the code size grows once a string's code would not fit.
inline std::vector<std::uint8_t> LzwCodes(std::span<const std::uint8_t> indices, unsigned minimumSize,
                                          const LzwOptions& options) {
  const std::uint32_t clear = 1U << minimumSize;
  const std::uint32_t end = clear + 1;
  unsigned size = minimumSize + 1;
  std::uint32_t next = clear + 2;
  std::map<std::pair<std::uint32_t, std::uint8_t>, std::uint32_t> table;
  LzwBits bits;
  std::size_t sinceClear = 0;
  const auto clearTable = [&] {
    bits.Put(clear, size);
    table.clear();
    next = clear + 2;
    size = minimumSize + 1;
    sinceClear = 0;
  };
  if (options.clearFirst) {
    bits.Put(clear, size);
  }
  if (!indices.empty()) {
    std::uint32_t current = indices[0];
    for (std::size_t i = 1; i < indices.size(); ++i) {
      const std::uint8_t pixel = indices[i];
      const auto found = table.find({current, pixel});
      if (found != table.end()) {
        current = found->second;
        continue;
      }
      bits.Put(current, size);
      ++sinceClear;
      if (next < 4096) {
        table[{current, pixel}] = next;
        ++next;
        if (next > (1U << size) && size < 12) {
          ++size;
        }
      } else if (options.clearWhenFull) {
        clearTable();
      }
      if (options.clearAfter != 0 && sinceClear >= options.clearAfter) {
        clearTable();
      }
      current = pixel;
    }
    bits.Put(current, size);
  }
  if (options.endCode) {
    bits.Put(end, size);
  }
  return bits.Done();
}

// Data as GIF stores it: blocks of at most `most` bytes, each after its length,
// and an empty block after the last one.
inline std::vector<std::uint8_t> GifBlocks(std::span<const std::uint8_t> data, std::size_t most = 255,
                                           bool terminated = true) {
  std::vector<std::uint8_t> out;
  for (std::size_t at = 0; at < data.size(); at += most) {
    const std::size_t length = std::min(most, data.size() - at);
    out.push_back(static_cast<std::uint8_t>(length));
    out.insert(out.end(), data.begin() + static_cast<std::ptrdiff_t>(at),
               data.begin() + static_cast<std::ptrdiff_t>(at + length));
  }
  if (terminated) {
    out.push_back(0);
  }
  return out;
}

// The three bits that a descriptor stores for a table of `entries` entries,
// where the table has 2 << bits entries.
inline std::uint8_t TableBits(std::size_t entries) {
  std::uint8_t bits = 0;
  while ((std::size_t{2} << bits) < entries) {
    ++bits;
  }
  return bits;
}

// A GIF file, which a test builds one piece at a time.
class GifFile {
 public:
  // The signature, the screen's descriptor, and the global color table.
  GifFile& Screen(std::uint16_t width, std::uint16_t height, const std::vector<GifColour>& table = {},
                  bool version89 = true) {
    const char* signature = version89 ? "GIF89a" : "GIF87a";
    bytes_.insert(bytes_.end(), signature, signature + 6);
    Le16(width);
    Le16(height);
    const std::uint8_t packed = table.empty() ? 0 : static_cast<std::uint8_t>(0x80U | 0x70U | TableBits(table.size()));
    bytes_.push_back(packed);
    bytes_.push_back(0);  // The background's index.
    bytes_.push_back(0);  // The aspect ratio.
    Table(table);
    return *this;
  }

  // A Graphic Control Extension that states whether `index` stands for "none".
  GifFile& Control(bool transparent, std::uint8_t index) {
    const std::vector<std::uint8_t> block = {static_cast<std::uint8_t>(transparent ? 1 : 0), 0, 0, index};
    return Extension(0xF9, {block});
  }

  // An extension with the given label and blocks.
  GifFile& Extension(std::uint8_t label, const std::vector<std::vector<std::uint8_t>>& blocks) {
    bytes_.push_back(0x21);
    bytes_.push_back(label);
    for (const std::vector<std::uint8_t>& block : blocks) {
      bytes_.push_back(static_cast<std::uint8_t>(block.size()));
      bytes_.insert(bytes_.end(), block.begin(), block.end());
    }
    bytes_.push_back(0);
    return *this;
  }

  // An image's descriptor, its table and its code size.
  GifFile& ImageStart(const GifImage& image, unsigned minimumSize) {
    bytes_.push_back(0x2C);
    Le16(image.left);
    Le16(image.top);
    Le16(image.width);
    Le16(image.height);
    std::uint8_t packed = image.interlaced ? 0x40 : 0;
    if (!image.table.empty()) {
      packed = static_cast<std::uint8_t>(packed | 0x80U | TableBits(image.table.size()));
    }
    bytes_.push_back(packed);
    Table(image.table);
    bytes_.push_back(static_cast<std::uint8_t>(minimumSize));
    return *this;
  }

  // An image, with its data in blocks of at most `blockBytes` bytes.
  GifFile& Image(const GifImage& image, std::size_t blockBytes = 255, const LzwOptions& options = {}) {
    const unsigned size = options.minimumSize != 0 ? options.minimumSize : LeastCodeSize(image.indices);
    ImageStart(image, size);
    return Raw(GifBlocks(LzwCodes(image.indices, size, options), blockBytes));
  }

  GifFile& Raw(const std::vector<std::uint8_t>& bytes) {
    bytes_.insert(bytes_.end(), bytes.begin(), bytes.end());
    return *this;
  }

  GifFile& End() {
    bytes_.push_back(0x3B);
    return *this;
  }

  const std::vector<std::uint8_t>& Bytes() const { return bytes_; }

 private:
  void Le16(std::uint16_t value) {
    bytes_.push_back(static_cast<std::uint8_t>(value & 0xFFU));
    bytes_.push_back(static_cast<std::uint8_t>(value >> 8U));
  }
  // A table's colors, padded with black to the power of two that its bits
  // state.
  void Table(const std::vector<GifColour>& table) {
    if (table.empty()) {
      return;
    }
    const std::size_t entries = std::size_t{2} << TableBits(table.size());
    for (std::size_t entry = 0; entry < entries; ++entry) {
      const GifColour colour = entry < table.size() ? table[entry] : GifColour{};
      bytes_.insert(bytes_.end(), colour.begin(), colour.end());
    }
  }

  std::vector<std::uint8_t> bytes_;
};

inline std::uint8_t PlainGifGray(const GifColour& colour) {
  return static_cast<std::uint8_t>((77U * colour[0] + 150U * colour[1] + 29U * colour[2] + 128U) / 256U);
}

// The rows that a screen `width` by `height` should show with `image` on it.
// They are white outside the image. Inside it, each pixel has the gray of its
// index in `table` (the image's own table, or the global one), padded with
// black to the power of two that the file specifies for it. An index past that
// is black, and the index that stands for "none", if there is one, is white.
inline std::vector<std::uint8_t> PlainGifRows(std::uint32_t width, std::uint32_t height, const GifImage& image,
                                              const std::vector<GifColour>& table, bool transparent = false,
                                              std::uint8_t none = 0) {
  std::vector<std::uint8_t> rows(std::size_t{width} * height, 255);
  for (std::uint32_t y = 0; y < image.height; ++y) {
    for (std::uint32_t x = 0; x < image.width; ++x) {
      const std::uint32_t screenX = image.left + x;
      const std::uint32_t screenY = image.top + y;
      if (screenX >= width || screenY >= height) {
        continue;
      }
      const std::uint8_t index = image.indices[(std::size_t{y} * image.width) + x];
      std::uint8_t gray = index < table.size() ? PlainGifGray(table[index]) : 0;
      if (transparent && index == none) {
        gray = 255;
      }
      rows[(std::size_t{screenY} * width) + screenX] = gray;
    }
  }
  return rows;
}

}  // namespace bn::test
