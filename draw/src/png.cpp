#include "draw/png.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <span>
#include <string_view>

#include "core/checksum.h"
#include "core/endian.h"
#include "core/text.h"
#include "draw/gray.h"

namespace bn::draw {

namespace {

constexpr std::array<std::uint8_t, 8> kSignature = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
// The longest chunk that PNG allows.
constexpr std::uint32_t kLongestChunk = 0x7FFFFFFF;
// The most bytes and the most entries of a palette.
constexpr std::uint32_t kMostPaletteBytes = 768;
constexpr std::size_t kMostEntries = 256;

using Name = std::array<std::uint8_t, 4>;
constexpr Name kHeaderName = {'I', 'H', 'D', 'R'};
constexpr Name kPaletteName = {'P', 'L', 'T', 'E'};
constexpr Name kDataName = {'I', 'D', 'A', 'T'};
constexpr Name kEndName = {'I', 'E', 'N', 'D'};
constexpr Name kTransparencyName = {'t', 'R', 'N', 'S'};

// PNG's filters, by the byte that comes before each row. To reverse a filter,
// PngReader adds a prediction to each byte of the row.
constexpr std::uint8_t kNone = 0;
constexpr std::uint8_t kSub = 1;      // The byte to the left.
constexpr std::uint8_t kUp = 2;       // The byte above.
constexpr std::uint8_t kAverage = 3;  // The mean of those two bytes.
constexpr std::uint8_t kPaeth = 4;    // The result of Paeth().

bool Is(std::span<const std::uint8_t, 4> name, const Name& wanted) noexcept {
  return std::equal(name.begin(), name.end(), wanted.begin());
}

// Returns whether a chunk's name is four ASCII letters, as PNG requires.
bool IsName(std::span<const std::uint8_t, 4> name) noexcept {
  const std::string_view letters = core::TextOf(name);
  return std::ranges::all_of(letters, core::IsAsciiLetter);
}

// Returns whether a decoder must understand the chunk to read the picture. The
// name of such a chunk begins with an uppercase letter.
bool IsCritical(std::span<const std::uint8_t, 4> name) noexcept {
  return core::IsAsciiCapital(core::TextOf(name).front());
}

// Returns whether PNG allows samples of `depth` bits in this kind of picture.
bool DepthAllowed(PngColour colour, std::uint8_t depth) noexcept {
  switch (colour) {
    case PngColour::kGray:
      return depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16;
    case PngColour::kPalette:
      return depth == 1 || depth == 2 || depth == 4 || depth == 8;
    case PngColour::kRgb:
    case PngColour::kGrayAlpha:
    case PngColour::kRgba:
      return depth == 8 || depth == 16;
  }
  return false;
}

bool HeaderAllowed(const PngHeader& header) noexcept {
  return header.width >= 1 && header.width <= PngReader::kMaxSide && header.height >= 1 &&
         header.height <= PngReader::kMaxSide && DepthAllowed(header.colour, header.depth);
}

// Returns sample `index` of a row whose samples have `depth` bits, fewer than
// 8. The first sample is in the most significant bits of the first byte.
std::uint8_t PackedSample(std::span<const std::uint8_t> row, std::size_t index, unsigned depth) noexcept {
  const std::size_t bit = index * depth;
  const std::size_t shift = std::size_t{8} - depth - (bit & 7U);
  return static_cast<std::uint8_t>((static_cast<unsigned>(row[bit >> 3U]) >> shift) & ((1U << depth) - 1U));
}

// The predictor of PNG's Paeth filter. Returns the byte to the left, above, or
// above to the left (`corner`) that is nearest to left + above - corner. Uses
// stb_image's method (THIRD_PARTY.md), which compares two of the bytes with one
// number instead of computing and comparing three distances.
std::uint32_t Paeth(std::uint32_t left, std::uint32_t above, std::uint32_t corner) noexcept {
  if (above == corner) {
    return left;
  }
  const std::uint32_t low = std::min(left, above);
  const std::uint32_t high = std::max(left, above);
  const auto limit = static_cast<std::int32_t>((3U * corner) - left - above);
  if (static_cast<std::int32_t>(high) <= limit) {
    return low;
  }
  return limit <= static_cast<std::int32_t>(low) ? high : corner;
}

// The size of the words in which AddBytes() adds bytes.
constexpr std::size_t kWordBytes = sizeof(std::uint32_t);

// Returns how many bytes `bytes` is past the start of an aligned word.
std::size_t PastWord(const std::uint8_t* bytes) noexcept {
  return reinterpret_cast<std::uintptr_t>(bytes) % kWordBytes;
}

// Loads and stores an aligned word. std::memcpy() would be a call on the
// ESP32-S3, for which ESP-IDF disables the compiler's own version
// (`-fno-builtin-memcpy`).
std::uint32_t LoadWord(const std::uint8_t* from) noexcept {
  return core::LoadLe32(std::span<const std::uint8_t, kWordBytes>(std::assume_aligned<kWordBytes>(from), kWordBytes));
}

void StoreWord(std::uint8_t* to, std::uint32_t word) noexcept {
  core::StoreLe32(std::span<std::uint8_t, kWordBytes>(std::assume_aligned<kWordBytes>(to), kWordBytes), word);
}

// Adds each byte of `bytes` to the byte at the same place in `row`. Adds four
// at a time if both begin at the same place in a word, because loading an
// unaligned word can be as slow as loading its four bytes.
void AddBytes(std::span<const std::uint8_t> bytes, std::uint8_t* row) noexcept {
  const std::uint8_t* from = bytes.data();
  const std::uint8_t* const end = from + bytes.size();
  const auto addOne = [&from, &row]() noexcept {
    *row = static_cast<std::uint8_t>(*row + *from);
    ++from;
    ++row;
  };
  if (PastWord(from) == PastWord(row)) {
    while (from != end && PastWord(from) != 0) {
      addOne();
    }
    for (; static_cast<std::size_t>(end - from) >= kWordBytes; from += kWordBytes, row += kWordBytes) {
      const std::uint32_t add = LoadWord(from);
      if (add == 0) {
        continue;  // Every byte equals the one above, as in a flat area.
      }
      const std::uint32_t above = LoadWord(row);
      // Adds the low seven bits of each byte, and then the top bit without its
      // carry, which would change the next byte.
      StoreWord(row, ((above & 0x7F7F7F7FU) + (add & 0x7F7F7F7FU)) ^ ((above ^ add) & 0x80808080U));
    }
  }
  while (from != end) {
    addOne();
  }
}

}  // namespace

const char* PngStatusName(PngStatus status) noexcept {
  switch (status) {
    case PngStatus::kOk:
      return "ok";
    case PngStatus::kNotPng:
      return "not png";
    case PngStatus::kBadHeader:
      return "bad header";
    case PngStatus::kBadChecksum:
      return "bad checksum";
    case PngStatus::kBadChunk:
      return "bad chunk";
    case PngStatus::kUnknownChunk:
      return "unknown chunk";
    case PngStatus::kNoPalette:
      return "no palette";
    case PngStatus::kBadData:
      return "bad data";
    case PngStatus::kTruncated:
      return "truncated";
    case PngStatus::kInterlaced:
      return "interlaced";
    case PngStatus::kNoRoom:
      return "no room";
    case PngStatus::kSourceFailed:
      return "source failed";
  }
  return "unknown";
}

const char* PngColourName(PngColour colour) noexcept {
  switch (colour) {
    case PngColour::kGray:
      return "gray";
    case PngColour::kRgb:
      return "rgb";
    case PngColour::kPalette:
      return "palette";
    case PngColour::kGrayAlpha:
      return "gray+alpha";
    case PngColour::kRgba:
      return "rgba";
  }
  return "unknown";
}

std::uint32_t PngHeader::Samples() const noexcept {
  switch (colour) {
    case PngColour::kGray:
    case PngColour::kPalette:
      return 1;
    case PngColour::kGrayAlpha:
      return 2;
    case PngColour::kRgb:
      return 3;
    case PngColour::kRgba:
      return 4;
  }
  return 1;
}

std::uint64_t PngHeader::Stride() const noexcept { return ((std::uint64_t{width} * Samples() * depth) + 7U) / 8U; }

std::uint64_t PngReader::RowBytesFor(const PngHeader& header) noexcept {
  if (!HeaderAllowed(header)) {
    return 0;
  }
  const std::uint64_t stride = header.Stride();
  return stride + std::min<std::uint64_t>(stride + 1U, kRowBytesPerStep);
}

PngReader::PngReader(std::span<std::uint8_t> window, std::span<std::uint8_t> rows) noexcept
    : window_(window), rowMemory_(rows), inflater_(data_, window) {}

void PngReader::Begin(core::ByteSource& source, RowPieceSink* sink) noexcept {
  source_ = &source;
  sink_ = sink;
  status_ = PngStatus::kOk;
  stage_ = Stage::kSignature;
  header_ = PngHeader{};
  headerKnown_ = false;
  seenPalette_ = false;
  seenTransparency_ = false;
  paletteEntries_ = 0;
  hasKey_ = false;
  key_ = {};
  paletteGray_.fill(0);
  chunk_ = Chunk::kOther;
  chunkLeft_ = 0;
  chunkLength_ = 0;
  crc_ = 0;
  row_ = {};
  piece_ = {};
  filled_ = 0;
  filter_ = 0;
  rowsGiven_ = 0;
  passedOver_ = 0;
  badPassedOver_ = 0;
}

bool PngReader::Step() noexcept {
  switch (stage_) {
    case Stage::kSignature:
      return ReadSignature();
    case Stage::kChunkStart:
      return StartChunk();
    case Stage::kChunkData:
      return ReadChunkData();
    case Stage::kDataStart:
      return StartData();
    case Stage::kRows:
      return ReadRow();
    case Stage::kRest:
      return ReadRest();
    case Stage::kDone:
      return false;
  }
  return false;
}

PngStatus PngReader::Read(core::ByteSource& source, RowPieceSink* sink) noexcept {
  Begin(source, sink);
  while (Step()) {
  }
  return status_;
}

bool PngReader::Transparent() const noexcept {
  return header_.colour == PngColour::kGrayAlpha || header_.colour == PngColour::kRgba || seenTransparency_;
}

bool PngReader::Fill(std::span<std::uint8_t> dst) noexcept {
  std::size_t got = 0;
  while (got < dst.size()) {
    const std::ptrdiff_t read = source_->Read(dst.subspan(got));
    if (read < 0 || static_cast<std::size_t>(read) > dst.size() - got) {
      return Fail(PngStatus::kSourceFailed);
    }
    if (read == 0) {
      return Fail(PngStatus::kTruncated);
    }
    got += static_cast<std::size_t>(read);
  }
  return true;
}

bool PngReader::ReadSignature() noexcept {
  std::array<std::uint8_t, kSignatureBytes> bytes{};
  if (!Fill(bytes)) {
    // A file that is shorter than the signature is not a PNG.
    return status_ == PngStatus::kTruncated ? Fail(PngStatus::kNotPng) : false;
  }
  if (bytes != kSignature) {
    return Fail(PngStatus::kNotPng);
  }
  stage_ = Stage::kChunkStart;
  return true;
}

bool PngReader::StartChunk() noexcept {
  std::array<std::uint8_t, kChunkStartBytes> bytes{};
  if (!Fill(bytes)) {
    return false;
  }
  const std::uint32_t length = core::LoadBe32(bytes, 0);
  const std::span<const std::uint8_t, 4> name = std::span(bytes).last<4>();
  if (length > kLongestChunk || !IsName(name)) {
    return Fail(headerKnown_ ? PngStatus::kBadChunk : PngStatus::kBadHeader);
  }
  if (!headerKnown_) {
    if (!Is(name, kHeaderName) || length != kHeaderBytes) {
      return Fail(PngStatus::kBadHeader);
    }
    chunk_ = Chunk::kHeader;
  } else if (Is(name, kHeaderName)) {
    return Fail(PngStatus::kBadChunk);
  } else if (Is(name, kDataName)) {
    if (header_.colour == PngColour::kPalette && !seenPalette_) {
      return Fail(PngStatus::kNoPalette);
    }
    data_.Start(*source_, length);
    stage_ = Stage::kDataStart;
    return true;
  } else if (Is(name, kEndName)) {
    // The file has no `IDAT` chunk.
    return Fail(PngStatus::kTruncated);
  } else if (Is(name, kPaletteName)) {
    // Skips the palette of a picture that is not indexed. In a color picture,
    // the palette is only a suggestion for displays with few colors. PNG does
    // not allow a palette in a gray picture.
    if (header_.colour != PngColour::kPalette) {
      chunk_ = Chunk::kOther;
    } else if (seenPalette_ || length == 0 || length % 3 != 0 || length > kMostPaletteBytes) {
      return Fail(PngStatus::kBadChunk);
    } else {
      chunk_ = Chunk::kPalette;
    }
  } else if (Is(name, kTransparencyName)) {
    // Uses only the first valid `tRNS` chunk, and skips any other. The chunk of
    // an indexed picture must follow the palette, and have no more alpha values
    // than the palette has entries. A picture with alpha samples has no use for
    // the chunk.
    bool usable = false;
    if (!seenTransparency_) {
      switch (header_.colour) {
        case PngColour::kGray:
          usable = length == 2;
          break;
        case PngColour::kRgb:
          usable = length == 6;
          break;
        case PngColour::kPalette:
          usable = seenPalette_ && length <= paletteEntries_;
          break;
        case PngColour::kGrayAlpha:
        case PngColour::kRgba:
          break;
      }
    }
    chunk_ = usable ? Chunk::kTransparency : Chunk::kOther;
  } else if (IsCritical(name)) {
    return Fail(PngStatus::kUnknownChunk);
  } else {
    chunk_ = Chunk::kOther;
  }
  chunkLength_ = length;
  chunkLeft_ = length;
  crc_ = core::Crc32(name);
  stage_ = Stage::kChunkData;
  return true;
}

bool PngReader::ReadChunkData() noexcept {
  // One call reads all of a chunk that the reader uses, because StartChunk()
  // limits the header, a palette, and its alpha values to less than
  // kChunkBytes. A chunk that the reader skips can be longer, and then takes
  // several calls.
  //
  // Every chunk except the header goes into the inflater's window, which is
  // free until the picture's data begins. The window is large enough, because
  // TakeHeader() has checked it.
  const std::size_t take = std::min<std::size_t>(chunkLeft_, kChunkBytes);
  const std::span<std::uint8_t> bytes =
      chunk_ == Chunk::kHeader ? std::span<std::uint8_t>(headerBytes_) : window_.first(take);
  if (!Fill(bytes.first(take))) {
    return false;
  }
  crc_ = core::Crc32(bytes.first(take), crc_);
  chunkLeft_ -= static_cast<std::uint32_t>(take);
  if (chunkLeft_ > 0) {
    return true;
  }
  std::array<std::uint8_t, kChecksumBytes> stored{};
  if (!Fill(stored)) {
    return false;
  }
  return TakeChunk(core::LoadBe32(stored) == crc_, bytes.first(take));
}

bool PngReader::TakeChunk(bool sound, std::span<const std::uint8_t> bytes) noexcept {
  switch (chunk_) {
    case Chunk::kHeader:
      return sound ? TakeHeader() : Fail(PngStatus::kBadChecksum);
    case Chunk::kPalette:
      if (!sound) {
        return Fail(PngStatus::kBadChecksum);
      }
      TakePalette(bytes);
      break;
    case Chunk::kTransparency:
      if (sound) {
        TakeTransparency(bytes);
      } else {
        ++passedOver_;
        ++badPassedOver_;
      }
      break;
    case Chunk::kOther:
      ++passedOver_;
      badPassedOver_ += sound ? 0U : 1U;
      break;
  }
  stage_ = Stage::kChunkStart;
  return true;
}

bool PngReader::TakeHeader() noexcept {
  const std::span<const std::uint8_t, kHeaderBytes> bytes(headerBytes_);
  PngHeader header;
  header.width = core::LoadBe32(bytes, 0);
  header.height = core::LoadBe32(bytes, 4);
  header.depth = bytes[8];
  const std::uint8_t colour = bytes[9];
  const std::uint8_t compression = bytes[10];
  const std::uint8_t filtering = bytes[11];
  const std::uint8_t interlace = bytes[12];
  if (colour != 0 && colour != 2 && colour != 3 && colour != 4 && colour != 6) {
    return Fail(PngStatus::kBadHeader);
  }
  header.colour = static_cast<PngColour>(colour);
  header.interlaced = interlace == 1;
  if (compression != 0 || filtering != 0 || interlace > 1 || !HeaderAllowed(header)) {
    return Fail(PngStatus::kBadHeader);
  }
  header_ = header;
  headerKnown_ = true;
  if (sink_ == nullptr) {
    return Finish();
  }
  if (header_.interlaced) {
    // An interlaced file stores the pixels in seven passes over the picture, so
    // the reader would have to keep the whole picture to complete its rows.
    return Fail(PngStatus::kInterlaced);
  }
  const std::uint64_t needed = RowBytesFor(header_);
  if (window_.size() < kWindowBytes || needed > rowMemory_.size()) {
    return Fail(PngStatus::kNoRoom);
  }
  const auto stride = static_cast<std::size_t>(header_.Stride());
  row_ = rowMemory_.first(stride);
  // ReadRow() begins up to three bytes into the piece. If the caller's memory
  // has three more bytes, add them, so that a step still reads a whole piece.
  const std::size_t spare =
      std::min<std::size_t>(rowMemory_.size() - static_cast<std::size_t>(needed), kWordBytes - 1U);
  piece_ = rowMemory_.subspan(stride, static_cast<std::size_t>(needed) - stride + spare);
  // For the filters, the byte "to the left" is the same byte of the previous
  // pixel, or the previous byte if a pixel is smaller than a byte.
  pixelBytes_ = std::max<std::size_t>(1, (header_.Samples() * header_.depth) / 8U);
  stage_ = Stage::kChunkStart;
  return true;
}

void PngReader::TakePalette(std::span<const std::uint8_t> bytes) noexcept {
  paletteEntries_ = static_cast<std::uint16_t>(bytes.size() / 3U);
  for (std::size_t entry = 0; entry < paletteEntries_; ++entry) {
    paletteGray_[entry] = GrayOf(bytes[entry * 3U], bytes[(entry * 3U) + 1U], bytes[(entry * 3U) + 2U]);
  }
  seenPalette_ = true;
}

void PngReader::TakeTransparency(std::span<const std::uint8_t> bytes) noexcept {
  seenTransparency_ = true;
  if (header_.colour == PngColour::kPalette) {
    for (std::size_t entry = 0; entry < bytes.size() && entry < kMostEntries; ++entry) {
      paletteGray_[entry] = OverWhite(paletteGray_[entry], bytes[entry]);
    }
    return;
  }
  hasKey_ = true;
  for (std::size_t sample = 0; sample * 2U < bytes.size() && sample < key_.size(); ++sample) {
    key_[sample] = core::LoadBe16(bytes, sample * 2U);
  }
}

bool PngReader::StartData() noexcept {
  // The data begins with zlib's two header bytes. They must specify DEFLATE, a
  // window of at most 32 KB, and no preset dictionary. As a 16-bit number, they
  // must be a multiple of 31, which is zlib's check.
  std::array<std::uint8_t, 2> start{};
  std::size_t got = 0;
  while (got < start.size()) {
    const std::ptrdiff_t read = data_.Read(std::span(start).subspan(got));
    if (read <= 0) {
      return Fail(data_.Status() != PngStatus::kOk ? data_.Status() : PngStatus::kTruncated);
    }
    got += static_cast<std::size_t>(read);
  }
  const unsigned method = start[0] & 0x0FU;
  const unsigned windowBits = start[0] >> 4U;
  const unsigned check = core::LoadBe16(start);
  const bool dictionary = (start[1] & 0x20U) != 0;
  if (method != 8 || windowBits > 7 || check % 31U != 0 || dictionary) {
    return Fail(PngStatus::kBadData);
  }
  inflater_.Reset(data_);
  // For the filters, the row above the first row is all zeros.
  std::ranges::fill(row_, std::uint8_t{0});
  filled_ = 0;
  stage_ = Stage::kRows;
  return true;
}

bool PngReader::ReadRow() noexcept {
  const std::size_t length = row_.size() + 1U;
  // AddBytes() can add whole words only if the bytes begin at the same place in
  // a word as the row's bytes, which follow its filter. So begin up to three
  // bytes into the piece, unless the piece has only a few bytes.
  std::span<std::uint8_t> room = piece_;
  if (room.size() >= 2 * kWordBytes) {
    const std::size_t place = PastWord(row_.data()) + filled_ + kWordBytes - 1U;
    room = room.subspan((place - PastWord(room.data())) % kWordBytes);
  }
  const std::ptrdiff_t read = inflater_.Read(room.first(std::min({length - filled_, room.size(), kRowBytesPerStep})));
  if (read < 0) {
    return Fail(DataFailure());
  }
  if (read == 0) {
    // The compressed data is valid, but ends before the picture's last row.
    return Fail(PngStatus::kTruncated);
  }
  std::span<const std::uint8_t> bytes = room.first(static_cast<std::size_t>(read));
  if (filled_ == 0) {
    filter_ = bytes.front();
    bytes = bytes.subspan(1);
    filled_ = 1;
    corner_.fill(0);
  }
  Unfilter(bytes);
  filled_ += bytes.size();
  if (filled_ < length) {
    return true;
  }
  return FinishRow();
}

void PngReader::Unfilter(std::span<const std::uint8_t> bytes) noexcept {
  const std::size_t done = filled_ - 1U;
  const std::span<std::uint8_t> row = row_.subspan(done, bytes.size());
  if (filter_ == kUp) {
    AddBytes(bytes, row.data());
    return;
  }
  if (filter_ == kNone) {
    std::ranges::copy(bytes, row.begin());
    return;
  }
  // The other filters need the previous pixel. Each pass over the bytes decodes
  // one byte of every pixel, and keeps that byte of the previous pixel in a
  // register. Until a pass writes row[at], row[at] is the byte above.
  const std::size_t pixelBytes = pixelBytes_;
  for (std::size_t first = 0; first < std::min(pixelBytes, bytes.size()); ++first) {
    const std::size_t place = done + first;
    std::uint32_t left = place < pixelBytes ? 0U : row_[place - pixelBytes];
    if (filter_ == kSub) {
      for (std::size_t at = first; at < bytes.size(); at += pixelBytes) {
        left = (bytes[at] + left) & 0xFFU;
        row[at] = static_cast<std::uint8_t>(left);
      }
    } else if (filter_ == kAverage) {
      for (std::size_t at = first; at < bytes.size(); at += pixelBytes) {
        left = (bytes[at] + ((left + row[at]) / 2U)) & 0xFFU;
        row[at] = static_cast<std::uint8_t>(left);
      }
    } else {  // kPaeth, or a filter that PNG does not define. FinishRow() rejects the latter.
      std::uint32_t corner = corner_[place % pixelBytes];
      for (std::size_t at = first; at < bytes.size(); at += pixelBytes) {
        const std::uint32_t above = row[at];
        left = (bytes[at] + Paeth(left, above, corner)) & 0xFFU;
        row[at] = static_cast<std::uint8_t>(left);
        corner = above;
      }
      corner_[place % pixelBytes] = static_cast<std::uint8_t>(corner);
    }
  }
}

bool PngReader::FinishRow() noexcept {
  if (filter_ > kPaeth) {
    return Fail(PngStatus::kBadData);
  }
  for (std::uint32_t x = 0; x < header_.width;) {
    const auto count =
        static_cast<std::uint32_t>(std::min<std::size_t>({header_.width - x, piece_.size(), kRowBytesPerStep}));
    const std::span<std::uint8_t> gray = piece_.first(count);
    ToGray(x, gray);
    sink_->RowPiece(rowsGiven_, x, gray);
    x += count;
  }
  ++rowsGiven_;
  filled_ = 0;
  if (rowsGiven_ == header_.height) {
    // The inflater stops where the rows end, which may be before the CRC of the
    // last data chunk. ReadRest() continues to the end of the data.
    stage_ = Stage::kRest;
  }
  return true;
}

bool PngReader::ReadRest() noexcept {
  // Discards the bytes that it reads, because its only purpose is to make data_
  // check the CRCs. The window is free, because the inflater has finished.
  //
  // The reader does not check zlib's checksum (Adler-32) at the end of the
  // data. The inflater reads ahead and may already have consumed it, and the
  // CRCs cover the same bytes.
  const std::ptrdiff_t read = data_.Read(window_.first(kChunkBytes));
  if (read < 0) {
    return Fail(data_.Status());
  }
  if (read == 0) {
    return Finish();
  }
  return true;
}

void PngReader::ToGray(std::size_t from, std::span<std::uint8_t> gray) const noexcept {
  const unsigned depth = header_.depth;
  // If a pixel is smaller than a byte, pixel `from` may begin inside a byte, so
  // the loops for such pixels count from the start of the row.
  const std::span<const std::uint8_t> row = row_.subspan(depth < 8 ? 0 : from * pixelBytes_);
  switch (header_.colour) {
    case PngColour::kGray:
      if (depth == 16) {
        for (std::size_t x = 0; x < gray.size(); ++x) {
          const std::uint16_t sample = core::LoadBe16(row, x * 2U);
          gray[x] = hasKey_ && sample == key_[0] ? std::uint8_t{255} : row[x * 2U];
        }
      } else if (depth == 8) {
        std::ranges::copy(row.first(gray.size()), gray.begin());
        if (hasKey_) {
          std::ranges::replace(gray, key_[0], std::uint8_t{255});
        }
      } else {
        // Scales 1, 2, or 4 bits so that the largest value is white.
        const unsigned stretch = 255U / ((1U << depth) - 1U);
        for (std::size_t x = 0; x < gray.size(); ++x) {
          const std::uint8_t sample = PackedSample(row, from + x, depth);
          gray[x] = hasKey_ && sample == key_[0] ? std::uint8_t{255} : static_cast<std::uint8_t>(sample * stretch);
        }
      }
      break;
    case PngColour::kRgb:
      if (depth == 16) {
        for (std::size_t x = 0; x < gray.size(); ++x) {
          const std::span<const std::uint8_t> pixel = row.subspan(x * 6U, 6);
          const bool none = hasKey_ && core::LoadBe16(pixel, 0) == key_[0] && core::LoadBe16(pixel, 2) == key_[1] &&
                            core::LoadBe16(pixel, 4) == key_[2];
          gray[x] = none ? std::uint8_t{255} : GrayOf(pixel[0], pixel[2], pixel[4]);
        }
      } else {
        for (std::size_t x = 0; x < gray.size(); ++x) {
          const std::span<const std::uint8_t> pixel = row.subspan(x * 3U, 3);
          gray[x] = GrayOf(pixel[0], pixel[1], pixel[2]);
        }
        for (std::size_t x = 0; hasKey_ && x < gray.size(); ++x) {
          const std::span<const std::uint8_t> pixel = row.subspan(x * 3U, 3);
          if (pixel[0] == key_[0] && pixel[1] == key_[1] && pixel[2] == key_[2]) {
            gray[x] = 255;
          }
        }
      }
      break;
    case PngColour::kPalette:
      if (depth == 8) {
        for (std::size_t x = 0; x < gray.size(); ++x) {
          gray[x] = paletteGray_[row[x]];
        }
      } else {
        for (std::size_t x = 0; x < gray.size(); ++x) {
          gray[x] = paletteGray_[PackedSample(row, from + x, depth)];
        }
      }
      break;
    case PngColour::kGrayAlpha: {
      const std::size_t bytes = depth / 4U;  // Bytes per pixel: 2 or 4.
      for (std::size_t x = 0; x < gray.size(); ++x) {
        const std::span<const std::uint8_t> pixel = row.subspan(x * bytes, bytes);
        gray[x] = OverWhite(pixel[0], pixel[bytes / 2U]);
      }
      break;
    }
    case PngColour::kRgba: {
      const std::size_t sample = depth / 8U;  // Bytes per sample: 1 or 2.
      for (std::size_t x = 0; x < gray.size(); ++x) {
        const std::span<const std::uint8_t> pixel = row.subspan(x * sample * 4U, sample * 4U);
        gray[x] = OverWhite(GrayOf(pixel[0], pixel[sample], pixel[sample * 2U]), pixel[sample * 3U]);
      }
      break;
    }
  }
}

PngStatus PngReader::DataFailure() const noexcept {
  if (data_.Status() != PngStatus::kOk) {
    return data_.Status();
  }
  switch (inflater_.CurrentStatus()) {
    case core::Inflater::Status::kTruncated:
      return PngStatus::kTruncated;
    case core::Inflater::Status::kNoWindow:
      return PngStatus::kNoRoom;
    case core::Inflater::Status::kSourceFailed:
      return PngStatus::kSourceFailed;
    case core::Inflater::Status::kBadData:
    case core::Inflater::Status::kRunning:
    case core::Inflater::Status::kDone:
      break;
  }
  return PngStatus::kBadData;
}

bool PngReader::Fail(PngStatus status) noexcept {
  status_ = status;
  stage_ = Stage::kDone;
  return false;
}

bool PngReader::Finish() noexcept {
  stage_ = Stage::kDone;
  return false;
}

// ---- The compressed data, from the `IDAT` chunks ----

void PngReader::DataSource::Start(core::ByteSource& source, std::uint32_t length) noexcept {
  source_ = &source;
  status_ = PngStatus::kOk;
  ended_ = false;
  left_ = length;
  crc_ = core::Crc32(kDataName);
  emptyInARow_ = length == 0 ? 1U : 0U;
}

std::ptrdiff_t PngReader::DataSource::Read(std::span<std::uint8_t> dst) noexcept {
  if (status_ != PngStatus::kOk) {
    return kError;
  }
  while (!ended_ && left_ == 0) {
    if (!NextChunk()) {
      return status_ == PngStatus::kOk ? 0 : kError;
    }
  }
  if (ended_ || dst.empty()) {
    return 0;
  }
  const std::size_t want = std::min<std::size_t>(dst.size(), left_);
  const std::ptrdiff_t read = source_->Read(dst.first(want));
  if (read < 0 || static_cast<std::size_t>(read) > want) {
    Fail(PngStatus::kSourceFailed);
    return kError;
  }
  if (read == 0) {
    // The file ends inside the chunk. There is no CRC to check.
    ended_ = true;
    return 0;
  }
  crc_ = core::Crc32(dst.first(static_cast<std::size_t>(read)), crc_);
  left_ -= static_cast<std::uint32_t>(read);
  return read;
}

bool PngReader::DataSource::NextChunk() noexcept {
  // The CRC of the chunk that has ended, and the length and name of the next.
  std::array<std::uint8_t, kChunkSeam> seam{};
  std::size_t got = 0;
  while (got < seam.size()) {
    const std::ptrdiff_t read = source_->Read(std::span(seam).subspan(got));
    if (read < 0 || static_cast<std::size_t>(read) > seam.size() - got) {
      return Fail(PngStatus::kSourceFailed);
    }
    if (read == 0) {
      break;
    }
    got += static_cast<std::size_t>(read);
  }
  if (got >= kChecksumBytes && core::LoadBe32(seam, 0) != crc_) {
    return Fail(PngStatus::kBadChecksum);
  }
  const std::span<const std::uint8_t, 4> name = std::span(seam).last<4>();
  if (got < seam.size() || !Is(name, kDataName)) {
    // The data ends where the file ends or another kind of chunk begins.
    ended_ = true;
    return false;
  }
  const std::uint32_t length = core::LoadBe32(seam, 4);
  if (length > kLongestChunk) {
    return Fail(PngStatus::kBadChunk);
  }
  left_ = length;
  crc_ = core::Crc32(name);
  if (length > 0) {
    emptyInARow_ = 0;
  } else if (++emptyInARow_ > kMaxEmptyChunksInARow) {
    return Fail(PngStatus::kBadData);
  }
  return true;
}

bool PngReader::DataSource::Fail(PngStatus status) noexcept {
  status_ = status;
  ended_ = true;
  return false;
}

}  // namespace bn::draw
