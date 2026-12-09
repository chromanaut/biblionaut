// The fuzz target for reading a picture's size (draw/picture_size.h).
//
// The input:
//
//   byte 0   bits 0 to 2: the kind of picture the target reads the file as
//              (core's PictureKind, 0 to 4; 5 to 7 are none of them)
//            bits 3 to 5: how many bytes the source returns in each call:
//              1, 2, 3, 7, 64, 511, 512 or 4096
//   the rest the picture's file, or bytes that look like one
//
// The target reads the file's size twice, in pieces of the size that byte
// 0 chooses and in pieces of 4 KB, and compares it with what draw's own
// readers report for the whole file. What must hold, whatever the bytes
// are:
//
//   - no step reads more from its source than MostBytesPerStep(), and the
//     reading ends, in no more than a few steps for each byte of the file;
//   - no part of the picture read before remains: before each reading, the
//     target reads a picture of a known size with the same PictureSizes;
//   - once the reading is over, a step does nothing, and the size stays
//     unchanged;
//   - a size is at least one pixel each way;
//   - the size is the same whatever pieces the file arrives in;
//   - for a PNG or a JPEG, it is the size in the header that the PNG or
//     JPEG reader reads when that reader, stopping at the header, knows the
//     header, and none otherwise; for a GIF, the two numbers after the
//     signature when the signature is GIF's and neither is zero; for an
//     SVG, the drawing's size that the renderer reports from the whole
//     file, rounded; and for any other kind, none.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/byte_source.h"
#include "core/picture_size.h"
#include "draw/fixed.h"
#include "draw/jpeg.h"
#include "draw/picture_size.h"
#include "draw/png.h"
#include "draw/svg_render.h"
#include "fuzz_support.h"

namespace {

using bn::core::PictureKind;
using bn::draw::PictureSizes;

constexpr std::array<std::size_t, 8> kPieces = {1, 2, 3, 7, 64, 511, 512, 4096};

// A source that returns at most `piece` bytes in each call, and counts the
// bytes it returns.
class Pieces final : public bn::core::ByteSource {
 public:
  Pieces(std::span<const std::uint8_t> data, std::size_t piece) : data_(data), piece_(piece) {}

  [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override {
    const std::size_t count = std::min({dst.size(), piece_, data_.size() - at_});
    std::copy_n(data_.begin() + static_cast<std::ptrdiff_t>(at_), count, dst.begin());
    at_ += count;
    given += count;
    return static_cast<std::ptrdiff_t>(count);
  }

  std::size_t given = 0;

 private:
  std::span<const std::uint8_t> data_;
  std::size_t piece_;
  std::size_t at_ = 0;
};

struct Said {
  bool sized = false;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  bool operator==(const Said&) const = default;
};

Said Read(PictureSizes& sizes, std::span<const std::uint8_t> file, PictureKind kind, std::size_t piece) {
  Pieces source(file, piece);
  sizes.Begin(source, kind);
  const std::size_t most = 8 + (4 * file.size());
  std::size_t steps = 0;
  for (bool more = true; more;) {
    const std::size_t before = source.given;
    more = sizes.Step();
    BN_FUZZ_CHECK(source.given - before <= sizes.MostBytesPerStep(), "a step took more than it may");
    BN_FUZZ_CHECK(++steps <= most, "the reading did not end");
  }
  Said said;
  said.sized = sizes.Size(said.width, said.height);
  const std::size_t given = source.given;
  BN_FUZZ_CHECK(!sizes.Step() && source.given == given, "a step once it was over did something");
  Said again;
  again.sized = sizes.Size(again.width, again.height);
  BN_FUZZ_CHECK(again == said, "the size changed once it was over");
  BN_FUZZ_CHECK(!said.sized || (said.width >= 1 && said.height >= 1), "a size of nothing");
  return said;
}

// The size that draw's own readers report for the whole file.
Said Expected(std::span<const std::uint8_t> file, PictureKind kind) {
  Said said;
  switch (kind) {
    case PictureKind::kPng: {
      bn::draw::PngReader reader({}, {});
      bn::core::MemoryByteSource source(file);
      static_cast<void>(reader.Read(source, nullptr));
      if (reader.HeaderKnown() && reader.Header().width != 0 && reader.Header().height != 0) {
        said = {true, reader.Header().width, reader.Header().height};
      }
      break;
    }
    case PictureKind::kJpeg: {
      bn::draw::JpegReader reader({});
      bn::core::MemoryByteSource source(file);
      static_cast<void>(reader.Read(source, nullptr));
      if (reader.HeaderKnown() && reader.Header().width != 0 && reader.Header().height != 0) {
        said = {true, reader.Header().width, reader.Header().height};
      }
      break;
    }
    case PictureKind::kGif: {
      constexpr std::string_view kOld = "GIF87a";
      constexpr std::string_view kNew = "GIF89a";
      if (file.size() >= 10 &&
          (std::equal(kOld.begin(), kOld.end(), file.begin()) || std::equal(kNew.begin(), kNew.end(), file.begin()))) {
        const std::uint32_t width = file[6] | (std::uint32_t{file[7]} << 8U);
        const std::uint32_t height = file[8] | (std::uint32_t{file[9]} << 8U);
        if (width != 0 && height != 0) {
          said = {true, width, height};
        }
      }
      break;
    }
    case PictureKind::kSvg: {
      static bn::draw::SvgRenderer renderer;
      renderer.Begin(nullptr, 0, 0);
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the file's bytes, as text.
      std::string_view text(reinterpret_cast<const char*>(file.data()), file.size());
      while (!text.empty() && !renderer.Size().known && renderer.Status() == bn::draw::SvgStatus::kOk) {
        text.remove_prefix(renderer.Step(text));
      }
      if (renderer.Size().known) {
        bn::draw::Fixed width = 0;
        bn::draw::Fixed height = 0;
        renderer.Size().Natural(width, height);
        const auto pixels = [](bn::draw::Fixed side) -> std::uint32_t {
          return side <= 0 ? 0
                           : std::max<std::uint32_t>(1, (static_cast<std::uint32_t>(side) + (bn::draw::kFixedOne / 2)) /
                                                            bn::draw::kFixedOne);
        };
        if (pixels(width) != 0 && pixels(height) != 0) {
          said = {true, pixels(width), pixels(height)};
        }
      }
      break;
    }
    case PictureKind::kOther:
      break;
  }
  return said;
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 1) {
    return 0;
  }
  const std::uint8_t choices = data[0];
  const auto kindNumber = static_cast<std::uint8_t>(choices & 7U);
  const PictureKind kind = kindNumber <= 4 ? static_cast<PictureKind>(kindNumber) : PictureKind::kOther;
  const std::size_t piece = kPieces[(std::uint32_t{choices} >> 3U) & 7U];
  const std::span<const std::uint8_t> file(data + 1, size - 1);

  static PictureSizes sizes;
  // A GIF of 7 by 9, which the target reads first each time, so that the
  // size reported for the file cannot be one left over from the GIF.
  constexpr std::array<std::uint8_t, 10> kBefore = {'G', 'I', 'F', '8', '9', 'a', 7, 0, 9, 0};
  const Said before = Read(sizes, kBefore, PictureKind::kGif, 4096);
  BN_FUZZ_CHECK(before == (Said{true, 7, 9}), "the picture read first is not the size it is");
  const Said cut = Read(sizes, file, kind, piece);
  static_cast<void>(Read(sizes, kBefore, PictureKind::kGif, 4096));
  const Said whole = Read(sizes, file, kind, 4096);
  BN_FUZZ_CHECK(cut == whole, "a size that goes with the pieces the file came in");
  BN_FUZZ_CHECK(whole == Expected(file, kind), "a size that is not what the readers of draw say");
  return 0;
}
