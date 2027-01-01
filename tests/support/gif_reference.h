#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "draw/gif.h"

// Decodes GIF files in a second, simpler way. The decoder reads the whole file
// at once, examines its blocks one after another, decodes its codes with a
// table that keeps each code's whole string, and builds the screen a row at a
// time. It follows the rules in docs/pictures.md (GIF), and shares none of
// GifReader's code. tests/e2e/reference/gif.py does the same decoding in
// Python.

namespace bn::test {

struct GifReference {
  draw::GifStatus status = draw::GifStatus::kOk;
  bool headerKnown = false;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::vector<std::uint8_t> gray;  // The rows it produced, one after another.
  std::uint32_t rows = 0;
  std::uint32_t passed = 0;
  // Whether it read the first image's descriptor, and the number of the image's
  // pixels in the rows that are on the screen.
  bool imageKnown = false;
  std::uint64_t imagePixels = 0;
  // Whether it stopped because the rows exceeded what the caller requested. The
  // rows that it has are correct, but the rest of the file could still end the
  // decoding in any status.
  bool leftOff = false;
};

// Returns what GifReader should produce from `file`, given `room` bytes for
// rows and whole tables. Computes no more than `mostBytes` bytes of rows, and
// decodes few more pixels of the image than that.
inline GifReference ReadGifPlainly(std::span<const std::uint8_t> file, std::uint64_t room,
                                   std::size_t mostBytes = 67108864) {
  using draw::GifStatus;
  GifReference out;
  std::size_t pos = 0;
  // Takes the next `count` bytes of the file, all of them or none.
  const auto take = [&](std::size_t count, std::span<const std::uint8_t>& bytes) {
    if (file.size() - pos < count) {
      return false;
    }
    bytes = file.subspan(pos, count);
    pos += count;
    return true;
  };
  const auto ended = [&](GifStatus status) {
    out.status = status;
    out.rows = static_cast<std::uint32_t>(out.width == 0 ? 0 : out.gray.size() / out.width);
    return out;
  };
  std::span<const std::uint8_t> bytes;
  if (!take(6, bytes)) {
    return ended(GifStatus::kTruncated);
  }
  const std::array<std::uint8_t, 6> gif87 = {'G', 'I', 'F', '8', '7', 'a'};
  const std::array<std::uint8_t, 6> gif89 = {'G', 'I', 'F', '8', '9', 'a'};
  if (!std::equal(bytes.begin(), bytes.end(), gif87.begin()) &&
      !std::equal(bytes.begin(), bytes.end(), gif89.begin())) {
    return ended(GifStatus::kNotGif);
  }
  if (!take(7, bytes)) {
    return ended(GifStatus::kTruncated);
  }
  const std::uint32_t width = bytes[0] | (std::uint32_t{bytes[1]} << 8U);
  const std::uint32_t height = bytes[2] | (std::uint32_t{bytes[3]} << 8U);
  const bool hasGlobal = (bytes[4] & 0x80U) != 0;
  const std::size_t globalEntries = std::size_t{2} << (bytes[4] & 7U);
  if (width == 0 || height == 0) {
    return ended(GifStatus::kBadHeader);
  }
  out.headerKnown = true;
  out.width = width;
  out.height = height;
  if (room < width) {
    return ended(GifStatus::kNoRoom);
  }
  // A color table's grays, black past its end.
  std::array<std::uint8_t, 256> grays{};
  const auto readTable = [&](std::size_t entries) {
    std::span<const std::uint8_t> colours;
    if (!take(entries * 3, colours)) {
      return false;
    }
    grays.fill(0);
    for (std::size_t entry = 0; entry < entries; ++entry) {
      grays[entry] = static_cast<std::uint8_t>(
          (77U * colours[entry * 3] + 150U * colours[(entry * 3) + 1] + 29U * colours[(entry * 3) + 2] + 128U) / 256U);
    }
    return true;
  };
  if (hasGlobal && !readTable(globalEntries)) {
    return ended(GifStatus::kTruncated);
  }
  bool transparent = false;
  std::uint8_t none = 0;
  std::uint32_t left = 0;
  std::uint32_t top = 0;
  std::uint32_t imageWidth = 0;
  std::uint32_t imageHeight = 0;
  for (;;) {
    if (!take(1, bytes)) {
      return ended(GifStatus::kTruncated);
    }
    const std::uint8_t kind = bytes[0];
    if (kind == 0x21) {
      if (!take(1, bytes)) {
        return ended(GifStatus::kTruncated);
      }
      const std::uint8_t label = bytes[0];
      if (label == 0x01) {
        transparent = false;
      }
      bool first = true;
      bool taken = false;
      for (;;) {
        if (!take(1, bytes)) {
          return ended(GifStatus::kTruncated);
        }
        const std::size_t length = bytes[0];
        if (length == 0) {
          break;
        }
        if (!take(length, bytes)) {
          return ended(GifStatus::kTruncated);
        }
        if (label == 0xF9 && first && length == 4) {
          transparent = (bytes[0] & 1U) != 0;
          none = bytes[3];
          taken = true;
        }
        first = false;
      }
      out.passed += taken ? 0 : 1;
      continue;
    }
    if (kind == 0x2C) {
      if (!take(9, bytes)) {
        return ended(GifStatus::kTruncated);
      }
      left = bytes[0] | (std::uint32_t{bytes[1]} << 8U);
      top = bytes[2] | (std::uint32_t{bytes[3]} << 8U);
      imageWidth = bytes[4] | (std::uint32_t{bytes[5]} << 8U);
      imageHeight = bytes[6] | (std::uint32_t{bytes[7]} << 8U);
      out.imageKnown = true;
      for (std::uint32_t y = 0; y < imageHeight; ++y) {
        if (top + y < height) {
          out.imagePixels += imageWidth;
        }
      }
      const std::uint8_t packed = bytes[8];
      if ((packed & 0x40U) != 0) {
        return ended(GifStatus::kInterlaced);
      }
      if ((packed & 0x80U) != 0 && !readTable(std::size_t{2} << (packed & 7U))) {
        return ended(GifStatus::kTruncated);
      }
      break;
    }
    return ended(kind == 0x3B ? GifStatus::kNoImage : GifStatus::kBadBlock);
  }
  if (!take(1, bytes)) {
    return ended(GifStatus::kTruncated);
  }
  const unsigned minimumSize = bytes[0];
  if (minimumSize < 2 || minimumSize > 8) {
    return ended(GifStatus::kBadData);
  }
  if (transparent) {
    grays[none] = 255;
  }
  // The screen, one row at a time: give() adds a row once it is complete.
  std::vector<std::uint8_t> row(width, 255);
  const auto give = [&]() {
    if (out.gray.size() >= mostBytes) {
      out.leftOff = true;
      return false;
    }
    out.gray.insert(out.gray.end(), row.begin(), row.end());
    std::ranges::fill(row, std::uint8_t{255});
    return out.gray.size() / width < height;
  };
  const auto finished = [&]() {
    out.rows = static_cast<std::uint32_t>(out.gray.size() / width);
    return out;
  };
  for (std::uint32_t y = 0; y < top; ++y) {
    if (!give()) {
      return finished();
    }
  }
  if (imageWidth != 0 && imageHeight != 0) {
    // The data's bytes, read a block at a time as they are needed.
    std::vector<std::uint8_t> data;
    std::size_t bit = 0;
    bool more = true;  // Whether the data may have another block.
    const auto code = [&](unsigned size, std::uint32_t& value) {
      while (data.size() * 8 < bit + size) {
        std::span<const std::uint8_t> length;
        std::span<const std::uint8_t> block;
        if (!more || !take(1, length) || length[0] == 0 || !take(length[0], block)) {
          more = false;
          return false;
        }
        data.insert(data.end(), block.begin(), block.end());
      }
      value = 0;
      for (unsigned i = 0; i < size; ++i) {
        value |= ((static_cast<std::uint32_t>(data[(bit + i) / 8]) >> ((bit + i) % 8)) & 1U) << i;
      }
      bit += size;
      return true;
    };
    const std::uint32_t clear = 1U << minimumSize;
    std::vector<std::vector<std::uint8_t>> table;
    const auto reset = [&]() {
      table.assign(clear + 2, {});
      for (std::uint32_t i = 0; i < clear; ++i) {
        table[i] = {static_cast<std::uint8_t>(i)};
      }
    };
    reset();
    unsigned size = minimumSize + 1;
    bool havePrevious = false;
    std::vector<std::uint8_t> previous;
    std::uint64_t pixel = 0;
    const std::uint64_t pixels = std::uint64_t{imageWidth} * imageHeight;
    while (pixel < pixels) {
      std::uint32_t value = 0;
      if (!code(size, value)) {
        return ended(GifStatus::kTruncated);
      }
      if (value == clear) {
        reset();
        size = minimumSize + 1;
        havePrevious = false;
        continue;
      }
      if (value == clear + 1) {
        return ended(GifStatus::kTruncated);
      }
      std::vector<std::uint8_t> string;
      if (!havePrevious) {
        if (value > clear) {
          return ended(GifStatus::kBadData);
        }
        string = table[value];
      } else if (value < table.size()) {
        string = table[value];
        if (table.size() < 4096) {
          std::vector<std::uint8_t> added = previous;
          added.push_back(string[0]);
          table.push_back(added);
        }
      } else if (value == table.size() && table.size() < 4096) {
        string = previous;
        string.push_back(previous[0]);
        table.push_back(string);
      } else {
        return ended(GifStatus::kBadData);
      }
      if (table.size() == (std::size_t{1} << size) && size < 12) {
        ++size;
      }
      havePrevious = true;
      previous = string;
      // Strings may represent far more pixels than a row holds.
      if (pixel > mostBytes) {
        out.leftOff = true;
        return finished();
      }
      for (const std::uint8_t index : string) {
        const auto x = static_cast<std::uint32_t>(pixel % imageWidth);
        if (left + x < width) {
          row[left + x] = grays[index];
        }
        ++pixel;
        if (x + 1 == imageWidth && !give()) {
          return finished();
        }
        if (pixel == pixels) {
          break;
        }
      }
    }
  }
  while (give()) {
  }
  return finished();
}

}  // namespace bn::test
