#include "draw/picture_size.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/byte_source.h"
#include "core/picture_size.h"
#include "draw/jpeg.h"
#include "draw/png.h"
#include "jpeg_builder.h"
#include "png_builder.h"

namespace {

using bn::core::PictureKind;
using bn::draw::PictureSizes;
using Bytes = std::vector<std::uint8_t>;

// A source that returns at most `piece` bytes from each read, and counts the
// bytes it has returned.
class Counted final : public bn::core::ByteSource {
 public:
  Counted(std::span<const std::uint8_t> data, std::size_t piece) : data_(data), piece_(piece) {}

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

struct Sized {
  bool sized = false;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::size_t steps = 0;
  std::size_t given = 0;  // The bytes of the file that the source returned.
};

// Reads the size of `file` from a source that returns at most `piece` bytes
// from each read. Checks that every step stays within kMostBytesPerStep.
Sized SizeOf(const Bytes& file, PictureKind kind, std::size_t piece = 4096) {
  static PictureSizes sizes;
  Counted source(file, piece);
  sizes.Begin(source, kind);
  Sized result;
  for (bool more = true; more;) {
    const std::size_t before = source.given;
    more = sizes.Step();
    ++result.steps;
    EXPECT_LE(source.given - before, PictureSizes::kMostBytesPerStep) << "step " << result.steps;
    EXPECT_LT(result.steps, 100000U);
    if (result.steps >= 100000U) {
      break;
    }
  }
  EXPECT_FALSE(sizes.Step()) << "a step after it has finished";
  result.sized = sizes.Size(result.width, result.height);
  result.given = source.given;
  return result;
}

Bytes Text(std::string_view text) { return {text.begin(), text.end()}; }

Bytes Png(std::uint32_t width, std::uint32_t height) {
  bn::test::PngPicture picture;
  picture.width = width;
  picture.height = height;
  picture.rows.assign(picture.Stride() * height, 0);
  const std::vector<std::uint8_t> filters(height, 0);
  return bn::test::PngFor(picture, filters);
}

Bytes Jpeg(std::uint32_t width, std::uint32_t height, std::uint8_t frame = 0xC0, std::vector<Bytes> before = {}) {
  bn::test::JpegPicture picture;
  picture.width = width;
  picture.height = height;
  picture.Make();
  bn::test::JpegOptions options;
  options.frame = frame;
  options.before = std::move(before);
  return bn::test::JpegFile(picture, options);
}

Bytes Gif(std::string_view signature, std::uint16_t width, std::uint16_t height) {
  Bytes file(signature.begin(), signature.end());
  file.insert(file.end(),
              {static_cast<std::uint8_t>(width & 0xFFU), static_cast<std::uint8_t>(width >> 8U),
               static_cast<std::uint8_t>(height & 0xFFU), static_cast<std::uint8_t>(height >> 8U), 0x80, 0, 0});
  return file;
}

TEST(PictureSizes, ReadsAPngsSizeFromItsHeaderAndNothingMore) {
  const Bytes file = Png(37, 21);
  const Sized sized = SizeOf(file, PictureKind::kPng);
  ASSERT_TRUE(sized.sized);
  EXPECT_EQ(sized.width, 37U);
  EXPECT_EQ(sized.height, 21U);
  EXPECT_LT(sized.given, file.size()) << "it reads none of the picture's data";
  // One byte at a time.
  const Sized slow = SizeOf(file, PictureKind::kPng, 1);
  EXPECT_TRUE(slow.sized && slow.width == 37 && slow.height == 21);
}

TEST(PictureSizes, ReadsAJpegsSizeFromItsFrameHeaderSkippingTheSegmentsBeforeIt) {
  const Bytes file = Jpeg(130, 70);
  const Sized sized = SizeOf(file, PictureKind::kJpeg);
  ASSERT_TRUE(sized.sized);
  EXPECT_EQ(sized.width, 130U);
  EXPECT_EQ(sized.height, 70U);
  // A progressive picture, and one with long segments before its frame.
  const Sized progressive = SizeOf(Jpeg(9, 300, 0xC2), PictureKind::kJpeg);
  EXPECT_TRUE(progressive.sized && progressive.width == 9 && progressive.height == 300);
  const Bytes comment(20000, 'c');
  const Bytes segment = bn::test::JpegSegment(0xFE, comment);
  const Bytes later = Jpeg(16, 8, 0xC0, {segment, segment});
  const Sized past = SizeOf(later, PictureKind::kJpeg, 7);
  EXPECT_TRUE(past.sized && past.width == 16 && past.height == 8);
  EXPECT_GT(past.steps, std::size_t{40000} / PictureSizes::kMostBytesPerStep)
      << "it skips the segments a piece per step";
}

TEST(PictureSizes, ReadsAGifsLogicalScreenInEitherVersion) {
  const Sized old = SizeOf(Gif("GIF87a", 300, 2), PictureKind::kGif);
  EXPECT_TRUE(old.sized && old.width == 300 && old.height == 2);
  const Sized now = SizeOf(Gif("GIF89a", 65535, 513), PictureKind::kGif, 1);
  EXPECT_TRUE(now.sized && now.width == 65535 && now.height == 513);
  EXPECT_EQ(now.given, PictureSizes::kGifBytes);
  EXPECT_EQ(SizeOf(Gif("GIF89a", 4, 4), PictureKind::kGif, 7).given, PictureSizes::kGifBytes) << "in pieces";
  EXPECT_FALSE(SizeOf(Gif("GIF88a", 3, 3), PictureKind::kGif).sized) << "no such version";
  EXPECT_FALSE(SizeOf(Gif("GIF89a", 0, 3), PictureKind::kGif).sized) << "a width of zero";
  EXPECT_FALSE(SizeOf(Gif("GIF89a", 3, 0), PictureKind::kGif).sized) << "a height of zero";
  EXPECT_FALSE(SizeOf(Text("GIF89a\x03"), PictureKind::kGif).sized) << "a file that ends before its size";
}

TEST(PictureSizes, ReadsAnSvgsSizeAsTheDrawingViewerSizesOne) {
  const auto svg = [](std::string_view text) { return SizeOf(Text(text), PictureKind::kSvg, 5); };
  Sized sized =
      svg("<?xml version='1.0'?><svg xmlns='http://www.w3.org/2000/svg' width='600' height='800'><rect/></svg>");
  EXPECT_TRUE(sized.sized && sized.width == 600 && sized.height == 800);
  sized = svg("<svg viewBox='0 0 120 90'/>");
  EXPECT_TRUE(sized.sized && sized.width == 120 && sized.height == 90) << "the viewBox's size";
  sized = svg("<svg width='240' viewBox='0 0 120 90'/>");
  EXPECT_TRUE(sized.sized && sized.width == 240 && sized.height == 180) << "the height from the aspect ratio";
  sized = svg("<svg/>");
  EXPECT_TRUE(sized.sized && sized.width == 300 && sized.height == 150) << "a drawing that specifies no size";
  sized = svg("<svg width='100%' height='100%' viewBox='0 0 7 3'/>");
  EXPECT_TRUE(sized.sized && sized.width == 7 && sized.height == 3) << "a percentage counts as no size";
  sized = svg("<svg width='10.4' height='0.2'/>");
  EXPECT_TRUE(sized.sized && sized.width == 10 && sized.height == 1) << "rounded to the nearest, at least one";
  EXPECT_FALSE(svg("<svg width='0' height='5'/>").sized);
  EXPECT_FALSE(svg("<svg width='-3' height='5'/>").sized);
  EXPECT_FALSE(svg("<svg").sized) << "a file that ends in its first tag";
  EXPECT_FALSE(svg("<<<").sized) << "no XML";
  EXPECT_FALSE(svg("").sized);
  // `PictureSizes` does not read past the first tag, except to fill its buffer.
  const std::string longDrawing = "<svg width='5' height='6'>" + std::string(100000, ' ') + "</svg>";
  sized = SizeOf(Text(longDrawing), PictureKind::kSvg);
  EXPECT_TRUE(sized.sized && sized.width == 5 && sized.height == 6);
  EXPECT_LT(sized.given, 2 * PictureSizes::kSvgBytes);
  // `PictureSizes` also stops where the XML is not valid.
  const std::string wrong = "<svg width='5' height='6'<<" + std::string(100000, ' ');
  sized = SizeOf(Text(wrong), PictureKind::kSvg);
  EXPECT_FALSE(sized.sized);
  EXPECT_LT(sized.given, 2 * PictureSizes::kSvgBytes);
}

TEST(PictureSizes, HoldsNothingThatDrawsAnSvg) {
  // The importer needs this memory on devices without PSRAM. For an SVG, the
  // object must hold only a piece of the file, and the readers of its first
  // tag.
  constexpr std::size_t kDecoders = sizeof(bn::draw::PngReader) + sizeof(bn::draw::JpegReader);
  EXPECT_LE(sizeof(PictureSizes), kDecoders + PictureSizes::kSvgBytes + 512);
}

TEST(PictureSizes, ReadsTheSizeOfAJpegItWouldNotDraw) {
  // The JPEG reader accepts the headers of these two pictures, but cannot
  // decode 12-bit samples or arithmetic coding.
  bn::test::JpegPicture picture;
  picture.width = 20;
  picture.height = 10;
  picture.Make();
  bn::test::JpegOptions options;
  options.precision = 12;
  const Sized twelve = SizeOf(bn::test::JpegFile(picture, options), PictureKind::kJpeg);
  EXPECT_TRUE(twelve.sized && twelve.width == 20 && twelve.height == 10);
  options.precision = 8;
  options.frame = 0xC9;
  const Sized arithmetic = SizeOf(bn::test::JpegFile(picture, options), PictureKind::kJpeg);
  EXPECT_TRUE(arithmetic.sized && arithmetic.width == 20 && arithmetic.height == 10);
}

TEST(PictureSizes, ReturnsNoSizeForAFileThatIsNotOfItsKind) {
  const Bytes png = Png(4, 4);
  const Bytes jpeg = Jpeg(8, 8);
  EXPECT_FALSE(SizeOf(png, PictureKind::kJpeg).sized);
  EXPECT_FALSE(SizeOf(jpeg, PictureKind::kPng).sized);
  EXPECT_FALSE(SizeOf(png, PictureKind::kGif).sized);
  EXPECT_FALSE(SizeOf(png, PictureKind::kOther).sized) << "a kind it does not read";
  EXPECT_FALSE(SizeOf(Bytes(png.begin(), png.begin() + 20), PictureKind::kPng).sized) << "a header cut short";
  EXPECT_FALSE(SizeOf(Bytes(jpeg.begin(), jpeg.begin() + 30), PictureKind::kJpeg).sized) << "before the frame";
  EXPECT_FALSE(SizeOf({}, PictureKind::kPng).sized);
}

TEST(PictureSizes, ForgetsThePreviousPictureWhenItBeginsTheNext) {
  PictureSizes sizes;
  const Bytes png = Png(3, 5);
  bn::core::MemoryByteSource first(png);
  sizes.Begin(first, PictureKind::kPng);
  while (sizes.Step()) {
  }
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  ASSERT_TRUE(sizes.Size(width, height));
  const Bytes bad = Text("not a picture");
  bn::core::MemoryByteSource second(bad);
  sizes.Begin(second, PictureKind::kPng);
  EXPECT_FALSE(sizes.Size(width, height)) << "before it has finished";
  while (sizes.Step()) {
  }
  EXPECT_FALSE(sizes.Size(width, height));
  // After a valid picture, a kind that `PictureSizes` does not read also has no
  // size.
  bn::core::MemoryByteSource third(png);
  sizes.Begin(third, PictureKind::kPng);
  while (sizes.Step()) {
  }
  ASSERT_TRUE(sizes.Size(width, height));
  bn::core::MemoryByteSource fourth(png);
  sizes.Begin(fourth, PictureKind::kOther);
  EXPECT_FALSE(sizes.Step());
  EXPECT_FALSE(sizes.Size(width, height));
}

}  // namespace
