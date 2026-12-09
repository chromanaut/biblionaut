#include "draw/gif.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "draw/gray.h"

namespace bn::draw {

namespace {

constexpr std::array<std::uint8_t, 6> kSignature87 = {'G', 'I', 'F', '8', '7', 'a'};
constexpr std::array<std::uint8_t, 6> kSignature89 = {'G', 'I', 'F', '8', '9', 'a'};
constexpr std::uint8_t kExtensionStart = 0x21;
constexpr std::uint8_t kImageStart = 0x2C;
constexpr std::uint8_t kTrailer = 0x3B;
constexpr std::uint8_t kControlLabel = 0xF9;
constexpr std::uint8_t kPlainTextLabel = 0x01;
// The length of a Graphic Control Extension's block: its flags for the
// image, how long to show the image, and the transparent color.
constexpr std::size_t kControlBytes = 4;
constexpr std::uint8_t kWhite = 255;

// The offset of each table in the memory supplied by the caller. The first
// table holds the code that each string begins with, two bytes per code. The
// second holds the pixel that each string ends with. The stack receives a
// string's pixels, last pixel first.
constexpr std::size_t kPrefixesAt = 0;
constexpr std::size_t kSuffixesAt = 8192;
constexpr std::size_t kStackAt = 12288;
constexpr std::size_t kStackBytes = 4096;

constexpr std::uint32_t LoadLe16(std::span<const std::uint8_t, 2> in) noexcept {
  return static_cast<std::uint32_t>(in[0]) | (static_cast<std::uint32_t>(in[1]) << 8U);
}

// The number of entries in a color table, from the three bits that a
// descriptor holds.
constexpr std::uint16_t TableEntries(std::uint8_t packed) noexcept {
  return static_cast<std::uint16_t>(2U << (packed & 7U));
}

}  // namespace

const char* GifStatusName(GifStatus status) noexcept {
  switch (status) {
    case GifStatus::kOk:
      return "ok";
    case GifStatus::kNotGif:
      return "not gif";
    case GifStatus::kBadHeader:
      return "bad header";
    case GifStatus::kBadBlock:
      return "bad block";
    case GifStatus::kNoImage:
      return "no image";
    case GifStatus::kBadData:
      return "bad data";
    case GifStatus::kTruncated:
      return "truncated";
    case GifStatus::kInterlaced:
      return "interlaced";
    case GifStatus::kNoRoom:
      return "no room";
    case GifStatus::kSourceFailed:
      return "source failed";
  }
  return "unknown";
}

GifReader::GifReader(std::span<std::uint8_t> tables, std::span<std::uint8_t> rows) noexcept
    : tables_(tables), rowMemory_(rows) {}

void GifReader::Begin(core::ByteSource& source, RowSink* sink) noexcept {
  source_ = &source;
  sink_ = sink;
  status_ = GifStatus::kOk;
  stage_ = Stage::kScreen;
  header_ = GifHeader{};
  headerKnown_ = false;
  gray_.fill(0);
  transparent_ = false;
  transparentIndex_ = 0;
  localColours_ = 0;
  control_ = false;
  firstBlock_ = false;
  taken_ = false;
  passedOver_ = 0;
  imageKnown_ = false;
  left_ = 0;
  top_ = 0;
  width_ = 0;
  height_ = 0;
  x_ = 0;
  y_ = 0;
  blockLength_ = 0;
  blockAt_ = 0;
  bits_ = 0;
  bitCount_ = 0;
  minimumSize_ = 0;
  codeSize_ = 0;
  clear_ = 0;
  next_ = 0;
  previous_ = kMostCodes;
  previousFirst_ = 0;
  stacked_ = 0;
  row_ = {};
  rowsGiven_ = 0;
}

bool GifReader::Step() noexcept {
  switch (stage_) {
    case Stage::kScreen:
      return ReadScreen();
    case Stage::kGlobalTable:
      return ReadTable(true);
    case Stage::kBlock:
      return StartBlock();
    case Stage::kExtension:
      return ReadExtension();
    case Stage::kLocalTable:
      return ReadTable(false);
    case Stage::kCodeSize:
      return ReadCodeSize();
    case Stage::kAbove:
      if (rowsGiven_ < top_) {
        return GiveRow();
      }
      stage_ = width_ == 0 || height_ == 0 ? Stage::kBelow : Stage::kImage;
      return true;
    case Stage::kImage:
      return ReadImage();
    case Stage::kBelow:
      return GiveRow();
    case Stage::kDone:
      return false;
  }
  return false;
}

GifStatus GifReader::Read(core::ByteSource& source, RowSink* sink) noexcept {
  Begin(source, sink);
  while (Step()) {
  }
  return status_;
}

bool GifReader::Fill(std::span<std::uint8_t> dst) noexcept {
  std::size_t got = 0;
  while (got < dst.size()) {
    const std::ptrdiff_t read = source_->Read(dst.subspan(got));
    if (read < 0 || static_cast<std::size_t>(read) > dst.size() - got) {
      return Fail(GifStatus::kSourceFailed);
    }
    if (read == 0) {
      return Fail(GifStatus::kTruncated);
    }
    got += static_cast<std::size_t>(read);
  }
  return true;
}

bool GifReader::ReadScreen() noexcept {
  std::array<std::uint8_t, kScreenBytes> bytes{};
  const std::span<std::uint8_t> signature = std::span(bytes).first(kSignature87.size());
  if (!Fill(signature)) {
    return false;
  }
  const bool is87 = std::equal(signature.begin(), signature.end(), kSignature87.begin());
  const bool is89 = std::equal(signature.begin(), signature.end(), kSignature89.begin());
  if (!is87 && !is89) {
    return Fail(GifStatus::kNotGif);
  }
  if (!Fill(std::span(bytes).subspan(kSignature87.size()))) {
    return false;
  }
  const std::uint8_t packed = bytes[10];
  header_.width = LoadLe16(std::span(bytes).subspan<6, 2>());
  header_.height = LoadLe16(std::span(bytes).subspan<8, 2>());
  header_.version89 = is89;
  header_.colours = (packed & 0x80U) != 0 ? TableEntries(packed) : 0;
  if (header_.width == 0 || header_.height == 0) {
    return Fail(GifStatus::kBadHeader);
  }
  headerKnown_ = true;
  if (sink_ == nullptr) {
    return Finish();
  }
  if (tables_.size() < kTableBytes || rowMemory_.size() < RowBytesFor(header_)) {
    return Fail(GifStatus::kNoRoom);
  }
  row_ = rowMemory_.first(header_.width);
  std::fill(row_.begin(), row_.end(), kWhite);
  stage_ = header_.colours != 0 ? Stage::kGlobalTable : Stage::kBlock;
  return true;
}

bool GifReader::ReadTable(bool global) noexcept {
  const std::size_t entries = global ? header_.colours : localColours_;
  std::array<std::uint8_t, 768> colours{};
  if (!Fill(std::span(colours).first(entries * 3))) {
    return false;
  }
  // An image's local table replaces the global one, and the entries that
  // the local table lacks are black.
  gray_.fill(0);
  for (std::size_t entry = 0; entry < entries; ++entry) {
    gray_[entry] = GrayOf(colours[entry * 3], colours[(entry * 3) + 1], colours[(entry * 3) + 2]);
  }
  stage_ = global ? Stage::kBlock : Stage::kCodeSize;
  return true;
}

bool GifReader::StartBlock() noexcept {
  std::array<std::uint8_t, 1 + kImageBytes> bytes{};
  if (!Fill(std::span(bytes).first(1))) {
    return false;
  }
  switch (bytes[0]) {
    case kExtensionStart: {
      if (!Fill(std::span(bytes).subspan(1, 1))) {
        return false;
      }
      control_ = bytes[1] == kControlLabel;
      // A Graphic Control Extension before a plain text extension applies
      // to that text, not to the image after it.
      if (bytes[1] == kPlainTextLabel) {
        transparent_ = false;
      }
      firstBlock_ = true;
      taken_ = false;
      stage_ = Stage::kExtension;
      return true;
    }
    case kImageStart:
      return StartImage();
    case kTrailer:
      return Fail(GifStatus::kNoImage);
    default:
      return Fail(GifStatus::kBadBlock);
  }
}

bool GifReader::StartImage() noexcept {
  std::array<std::uint8_t, kImageBytes> bytes{};
  if (!Fill(bytes)) {
    return false;
  }
  left_ = LoadLe16(std::span(bytes).subspan<0, 2>());
  top_ = LoadLe16(std::span(bytes).subspan<2, 2>());
  width_ = LoadLe16(std::span(bytes).subspan<4, 2>());
  height_ = LoadLe16(std::span(bytes).subspan<6, 2>());
  imageKnown_ = true;
  const std::uint8_t packed = bytes[8];
  if ((packed & 0x40U) != 0) {
    return Fail(GifStatus::kInterlaced);
  }
  if ((packed & 0x80U) != 0) {
    localColours_ = TableEntries(packed);
    stage_ = Stage::kLocalTable;
  } else {
    stage_ = Stage::kCodeSize;
  }
  return true;
}

std::uint64_t GifReader::ImagePixels() const noexcept {
  if (!imageKnown_ || top_ >= header_.height) {
    return 0;
  }
  // The GIF reader stops at the screen's last row, so it decodes no row of
  // the image below that.
  return std::uint64_t{width_} * std::min<std::uint32_t>(height_, header_.height - top_);
}

bool GifReader::ReadExtension() noexcept {
  std::uint8_t length = 0;
  if (!Fill(std::span(&length, 1))) {
    return false;
  }
  if (length == 0) {
    passedOver_ += taken_ ? 0U : 1U;
    stage_ = Stage::kBlock;
    return true;
  }
  if (!Fill(std::span(block_).first(length))) {
    return false;
  }
  if (control_ && firstBlock_ && length == kControlBytes) {
    transparent_ = (block_[0] & 1U) != 0;
    transparentIndex_ = block_[3];
    taken_ = true;
  }
  firstBlock_ = false;
  return true;
}

bool GifReader::ReadCodeSize() noexcept {
  std::uint8_t size = 0;
  if (!Fill(std::span(&size, 1))) {
    return false;
  }
  if (size < 2 || size > 8) {
    return Fail(GifStatus::kBadData);
  }
  if (transparent_) {
    gray_[transparentIndex_] = kWhite;
  }
  minimumSize_ = size;
  clear_ = 1U << size;
  StartCodes();
  stage_ = Stage::kAbove;
  return true;
}

void GifReader::StartCodes() noexcept {
  codeSize_ = minimumSize_ + 1;
  next_ = clear_ + 2;
  previous_ = kMostCodes;
}

std::uint16_t GifReader::Prefix(std::uint32_t code) const noexcept {
  const std::size_t at = kPrefixesAt + (std::size_t{2} * code);
  return static_cast<std::uint16_t>(tables_[at] | (static_cast<unsigned>(tables_[at + 1]) << 8U));
}

void GifReader::SetPrefix(std::uint32_t code, std::uint32_t prefix) noexcept {
  const std::size_t at = kPrefixesAt + (std::size_t{2} * code);
  tables_[at] = static_cast<std::uint8_t>(prefix & 0xFFU);
  tables_[at + 1] = static_cast<std::uint8_t>(prefix >> 8U);
}

GifReader::Code GifReader::NextCode(std::uint32_t& code, std::size_t& taken) noexcept {
  while (bitCount_ < codeSize_) {
    if (taken == kDataBytesPerStep) {
      return Code::kPause;
    }
    if (blockAt_ == blockLength_) {
      std::uint8_t length = 0;
      if (!Fill(std::span(&length, 1))) {
        return Code::kFailed;
      }
      if (length == 0) {
        // The data's terminating block comes before the image's last pixel.
        Fail(GifStatus::kTruncated);
        return Code::kFailed;
      }
      if (!Fill(std::span(block_).first(length))) {
        return Code::kFailed;
      }
      blockLength_ = length;
      blockAt_ = 0;
    }
    bits_ |= static_cast<std::uint32_t>(block_[blockAt_]) << bitCount_;
    ++blockAt_;
    bitCount_ += 8;
    ++taken;
  }
  code = bits_ & ((1U << codeSize_) - 1U);
  bits_ >>= codeSize_;
  bitCount_ -= codeSize_;
  return Code::kGot;
}

bool GifReader::TakeCode(std::uint32_t code) noexcept {
  if (code == clear_) {
    StartCodes();
    return true;
  }
  if (code == clear_ + 1) {
    // The end code comes before the image's last pixel.
    return Fail(GifStatus::kTruncated);
  }
  const std::span<std::uint8_t> stack = tables_.subspan(kStackAt, kStackBytes);
  if (previous_ == kMostCodes) {
    // The first code after a clear code must be a single pixel's code.
    if (code > clear_) {
      return Fail(GifStatus::kBadData);
    }
    stack[0] = static_cast<std::uint8_t>(code);
    stacked_ = 1;
    previous_ = code;
    previousFirst_ = static_cast<std::uint8_t>(code);
    return true;
  }
  std::uint32_t walked = code;
  if (code == next_ && next_ < kMostCodes) {
    // A string that is not in the table yet: the previous string followed
    // by that string's first pixel.
    stack[stacked_++] = previousFirst_;
    walked = previous_;
  } else if (code >= next_) {
    return Fail(GifStatus::kBadData);
  }
  // A string is the string of its prefix code followed by one more pixel.
  // Each prefix code is less than the code it belongs to, down to a single
  // pixel's code. A string has at most kMostCodes pixels, which the stack
  // holds.
  while (walked > clear_ + 1) {
    stack[stacked_++] = tables_[kSuffixesAt + walked];
    walked = Prefix(walked);
  }
  stack[stacked_++] = static_cast<std::uint8_t>(walked);
  const auto first = static_cast<std::uint8_t>(walked);
  if (next_ < kMostCodes) {
    SetPrefix(next_, previous_);
    tables_[kSuffixesAt + next_] = first;
    ++next_;
    if (next_ == (1U << codeSize_) && codeSize_ < 12) {
      ++codeSize_;
    }
  }
  previous_ = code;
  previousFirst_ = first;
  return true;
}

void GifReader::PlacePixels(std::size_t count) noexcept {
  const std::span<const std::uint8_t> stack = tables_.subspan(kStackAt, kStackBytes);
  for (std::size_t i = 0; i < count; ++i) {
    const std::uint32_t column = left_ + x_;
    --stacked_;
    if (column < header_.width) {
      row_[column] = gray_[stack[stacked_]];
    }
    ++x_;
  }
}

bool GifReader::ReadImage() noexcept {
  std::size_t taken = 0;
  std::size_t placed = 0;
  while (placed < kPixelsPerStep) {
    if (stacked_ == 0) {
      std::uint32_t code = 0;
      const Code got = NextCode(code, taken);
      if (got == Code::kPause) {
        return true;
      }
      if (got == Code::kFailed || !TakeCode(code)) {
        return false;
      }
      continue;
    }
    const std::size_t count = std::min({stacked_, std::size_t{width_ - x_}, kPixelsPerStep - placed});
    PlacePixels(count);
    placed += count;
    if (x_ == width_) {
      // A row of the image is complete, so the screen's row that contains
      // it is complete too.
      x_ = 0;
      ++y_;
      if (y_ == height_) {
        stage_ = Stage::kBelow;
      }
      return GiveRow();
    }
  }
  return true;
}

bool GifReader::GiveRow() noexcept {
  sink_->Row(rowsGiven_, row_);
  ++rowsGiven_;
  std::fill(row_.begin(), row_.end(), kWhite);
  if (rowsGiven_ == header_.height) {
    return Finish();
  }
  return true;
}

bool GifReader::Fail(GifStatus status) noexcept {
  status_ = status;
  stage_ = Stage::kDone;
  return false;
}

bool GifReader::Finish() noexcept {
  stage_ = Stage::kDone;
  return false;
}

}  // namespace bn::draw
