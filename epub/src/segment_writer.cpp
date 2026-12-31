#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <string_view>
#include <utility>

#include "core/checksum.h"
#include "core/endian.h"
#include "core/text.h"
#include "core/utf8.h"
#include "epub/segment.h"
#include "segment_format.h"

namespace bn::epub {

namespace {

using core::LoadLe16;
using core::StoreLe16;
using core::StoreLe32;
using segment_format::kAnchorOther;
using segment_format::kCharactersEntry;
using segment_format::kColumnBytes;
using segment_format::kDirectoryHead;
using segment_format::kHead;
using segment_format::kIndexRecord;
using segment_format::kPage;
using segment_format::kPageEntry;
using segment_format::kPictureEntry;
using segment_format::kTableEntry;

// The parts of the writer's memory, after its three pages.
constexpr std::size_t kTextItem = 1024;  // A text item being assembled, with its head.
constexpr std::size_t kTextBytes = kTextItem - kHead;
constexpr std::size_t kIndexEntries = kSegmentIndexPages * kPageEntry;
constexpr std::size_t kAnchorEntries = kSegmentAnchorPages * kPageEntry;
constexpr std::size_t kPictureNumbers = kSegmentPictures * 2;
constexpr std::size_t kTags = kSegmentLanguages * (kSegmentMostLanguage + 1);
constexpr std::size_t kTableEntries = kSegmentTables * kTableEntry;
static_assert((3 * kPage) + kTextItem + kIndexEntries + kAnchorEntries + kPictureNumbers + kTags + kTableEntries ==
              kSegmentWriterBytes);
static_assert(kSegmentPictures * kPictureEntry <= kPage);
// The page of characters, with its head and every row it may hold, fits in a
// page, and its count of rows fits in the byte of its head.
static_assert(kHead + kCharacterSetRowsBytes <= kPage && kCharacterSetRows <= 255);

constexpr std::uint32_t kMostLeftOut = 65535;
constexpr std::uint8_t kMostFamilyClass = 7;
constexpr std::uint8_t kFamilyFromBook = 8;

// What ends a word, for a table's columns.
bool EndsWord(char byte) noexcept { return core::IsXmlSpace(byte); }

std::uint16_t Held(std::uint32_t count) noexcept {
  return static_cast<std::uint16_t>(std::min<std::uint32_t>(count, 65535));
}

std::array<std::uint8_t, kHead> HeadOf(std::uint8_t kind, std::uint8_t byte, std::size_t bytes) noexcept {
  std::array<std::uint8_t, kHead> head{};
  head[0] = kind;
  head[1] = byte;
  StoreLe16(head, 2, static_cast<std::uint16_t>(bytes));
  return head;
}

}  // namespace

SegmentWriter::SegmentWriter(std::span<std::uint8_t> memory, std::span<std::uint8_t> characters) noexcept
    : characterSet_(characters), keepCharacters_(characters.size() >= kCharacterSetBytes) {
  if (memory.size() < kSegmentWriterBytes) {
    return;
  }
  const auto take = [&memory](std::size_t bytes) {
    const std::span<std::uint8_t> part = memory.first(bytes);
    memory = memory.subspan(bytes);
    return part;
  };
  out_ = take(kPage);
  index_ = take(kPage);
  anchors_ = take(kPage);
  text_ = take(kTextItem);
  indexEntries_ = take(kIndexEntries);
  anchorEntries_ = take(kAnchorEntries);
  pictures_ = take(kPictureNumbers);
  tags_ = take(kTags);
  tableEntries_ = take(kTableEntries);
}

SegmentStatus SegmentWriter::Fail(SegmentStatus status) noexcept {
  status_ = status;
  stage_ = Stage::kIdle;
  inBlock_ = false;
  waiting_ = {};
  return status;
}

SegmentStatus SegmentWriter::Begin(core::BlockFile& file, std::uint32_t offset) noexcept {
  stage_ = Stage::kIdle;
  status_ = SegmentStatus::kMisused;
  if (out_.empty() || !file.IsOpen() || offset % kBundleSectorBytes != 0 || offset > file.Size()) {
    return status_;
  }
  file_ = &file;
  offset_ = offset;
  flushed_ = 0;
  fill_ = 0;
  inBlock_ = false;
  linkOpen_ = false;
  textFill_ = 0;
  blocks_ = 0;
  characters_ = 0;
  leftOut_ = 0;
  lastSource_ = 0;
  indexPages_ = 0;
  indexRecords_ = 0;
  indexFirst_ = 0;
  anchorPages_ = 0;
  anchorFill_ = 0;
  anchorIds_ = 0;
  pictureCount_ = 0;
  languages_ = 0;
  tagsFill_ = 0;
  blockMeasured_ = false;
  tableOpen_ = false;
  columnsMeasured_ = 0;
  tables_ = 0;
  waiting_ = {};
  waitingInDirectory_ = false;
  characterSet_.Clear();
  charactersEntry_ = {};
  chapter_ = BundleChapter{};
  status_ = SegmentStatus::kOk;
  stage_ = Stage::kBlocks;
  return status_;
}

bool SegmentWriter::Flush() noexcept {
  if (fill_ == 0) {
    return true;
  }
  const std::uint64_t at = std::uint64_t{offset_} + flushed_;
  if (at + fill_ > std::numeric_limits<std::uint32_t>::max()) {
    Fail(SegmentStatus::kTooBig);
    return false;
  }
  if (!file_->Seek(static_cast<std::uint32_t>(at)) || !file_->Write(out_.first(fill_))) {
    Fail(SegmentStatus::kStoreFailed);
    return false;
  }
  flushed_ += static_cast<std::uint32_t>(fill_);
  fill_ = 0;
  return true;
}

bool SegmentWriter::Append(std::span<const std::uint8_t> bytes) noexcept {
  while (!bytes.empty()) {
    const std::size_t take = std::min(out_.size() - fill_, bytes.size());
    std::memcpy(out_.data() + fill_, bytes.data(), take);
    fill_ += take;
    bytes = bytes.subspan(take);
    if (fill_ == out_.size() && !Flush()) {
      return false;
    }
  }
  return true;
}

bool SegmentWriter::AppendToBlock(std::span<const std::uint8_t> bytes) noexcept {
  blockChecksum_ = core::Crc32(bytes, blockChecksum_);
  return Append(bytes);
}

bool SegmentWriter::Drain() noexcept {
  const std::size_t take = std::min(out_.size() - fill_, waiting_.size());
  std::memcpy(out_.data() + fill_, waiting_.data(), take);
  if (waitingInDirectory_) {
    directoryChecksum_ = core::Crc32(waiting_.first(take), directoryChecksum_);
  }
  fill_ += take;
  waiting_ = waiting_.subspan(take);
  if (fill_ == out_.size() && !Flush()) {
    return false;
  }
  return waiting_.empty();
}

bool SegmentWriter::EmitItem(std::uint8_t kind, std::uint8_t byte, std::span<const std::uint8_t> bytes) noexcept {
  return AppendToBlock(HeadOf(kind, byte, bytes.size())) && AppendToBlock(bytes);
}

bool SegmentWriter::EmitText() noexcept {
  if (textFill_ == 0) {
    return true;
  }
  const std::array<std::uint8_t, kHead> head = HeadOf(std::to_underlying(ItemKind::kText), 0, textFill_);
  std::memcpy(text_.data(), head.data(), kHead);
  const std::size_t bytes = kHead + textFill_;
  textFill_ = 0;
  return AppendToBlock(text_.first(bytes));
}

SegmentStatus SegmentWriter::BeginBlock(SegmentBlockKind kind, std::uint8_t level, const BlockStyle& style,
                                        std::uint32_t source) noexcept {
  if (status_ != SegmentStatus::kOk) {
    return status_;
  }
  const bool levelIsRight = kind == SegmentBlockKind::kHeading ? (level >= 1 && level <= 6) : level == 0;
  if (stage_ != Stage::kBlocks || inBlock_ || !levelIsRight || std::to_underlying(kind) == 0 ||
      std::to_underlying(kind) >= kSegmentIndexPage) {
    return Fail(SegmentStatus::kMisused);
  }
  std::array<std::uint8_t, kBlockStyleMostBytes> record{};
  const std::size_t bytes = StoreBlockStyle(style, record);
  if (!TableBefore(style)) {
    return status_;
  }
  inBlock_ = true;
  linkOpen_ = false;
  blockKind_ = std::to_underlying(kind);
  blockBreaking_ = (style.has & kBlockBreaking) != 0 ? style.breaking : std::uint16_t{0};
  runClass_ = 0;
  blockStart_ = Bytes();
  blockSource_ = std::max(source, lastSource_);
  blockCharacters_ = 0;
  blockChecksum_ = 0;
  textFill_ = 0;
  if (!AppendToBlock(HeadOf(blockKind_, level, bytes)) || !AppendToBlock(std::span(record).first(bytes))) {
    return status_;
  }
  return SegmentStatus::kOk;
}

void SegmentWriter::CountCharacters(std::string_view text) noexcept {
  const bool keep = keepCharacters_;
  for (std::size_t at = 0; at < text.size();) {
    // Most text is ASCII, whose characters are all in the first row and need
    // no decoding.
    if (const auto byte = static_cast<std::uint8_t>(text[at]); byte < 0x80) {
      if (keep) {
        characterSet_.Add(byte);
      }
      chapter_.characterRows[0] |= 1U;
      ++at;
      continue;
    }
    const core::Character character = core::CharacterAt(text, at);
    at += character.bytes;
    if (!character.good) {
      continue;
    }
    if (keep) {
      characterSet_.Add(character.codePoint);
    }
    // One bit for each row of 256 characters; the last bit also stands for
    // every character past the first 65,536.
    const std::uint32_t row = character.codePoint < 65536 ? character.codePoint >> 8U : 255U;
    chapter_.characterRows[row / 8] |= static_cast<std::uint8_t>(1U << (row % 8));
  }
  if (blockKind_ != std::to_underlying(SegmentBlockKind::kHeading) && runClass_ < kBundleClasses) {
    chapter_.classCharacters[runClass_] += static_cast<std::uint32_t>(text.size());
  }
}

SegmentStatus SegmentWriter::Text(std::string_view text) noexcept {
  if (status_ != SegmentStatus::kOk) {
    return status_;
  }
  if (stage_ != Stage::kBlocks || !inBlock_ || text.size() > kSegmentMostText ||
      text.size() > kSegmentMostBlockCharacters - blockCharacters_) {
    return Fail(SegmentStatus::kMisused);
  }
  CountCharacters(text);
  blockCharacters_ += static_cast<std::uint32_t>(text.size());
  if (blockMeasured_) {
    for (const char byte : text) {
      if (core::ContinuesCharacter(byte)) {
        continue;
      }
      ++blockLetters_;
      if (EndsWord(byte)) {
        blockWord_ = std::max(blockWord_, wordRun_);
        wordRun_ = 0;
      } else {
        ++wordRun_;
      }
    }
  }
  while (!text.empty()) {
    const std::size_t room = kTextBytes - textFill_;
    std::size_t take = std::min(room, text.size());
    if (take < text.size()) {
      // The text does not all fit in this item, so the item ends at the end
      // of a character. Text that is not made of characters is cut where the
      // item is full.
      std::size_t cut = take;
      for (int back = 0; back < 3 && cut > 0 && core::ContinuesCharacter(text[cut]); ++back) {
        --cut;
      }
      if (!core::ContinuesCharacter(text[cut]) && (cut > 0 || textFill_ > 0)) {
        take = cut;
      }
    }
    std::memcpy(text_.data() + kHead + textFill_, text.data(), take);
    textFill_ += take;
    text.remove_prefix(take);
    if (!text.empty() && !EmitText()) {
      return status_;
    }
  }
  return SegmentStatus::kOk;
}

SegmentStatus SegmentWriter::Style(const RunStyle& style) noexcept {
  if (status_ != SegmentStatus::kOk) {
    return status_;
  }
  if (stage_ != Stage::kBlocks || !inBlock_ || style.familyClass > kMostFamilyClass || style.language > languages_) {
    return Fail(SegmentStatus::kMisused);
  }
  std::array<std::uint8_t, segment_format::kNamedStyleBytes> bytes{};
  StoreLe16(bytes, 0, style.bits);
  StoreLe16(bytes, 2, style.fromBook);
  bytes[4] = static_cast<std::uint8_t>(style.familyClass | (style.familyFromBook ? kFamilyFromBook : 0U));
  bytes[5] = style.language;
  StoreLe16(bytes, 6, style.size);
  StoreLe16(bytes, 8, static_cast<std::uint16_t>(style.letterSpacing));
  core::StoreLe32(bytes, segment_format::kStyleBytes, style.familyKey);
  const auto size = style.familyKey != 0 ? bytes.size() : segment_format::kStyleBytes;
  runClass_ = style.familyClass;
  if (!EmitText() || !EmitItem(std::to_underlying(ItemKind::kStyle), 0, std::span(bytes).first(size))) {
    return status_;
  }
  return SegmentStatus::kOk;
}

SegmentStatus SegmentWriter::LinkStart(LinkKind kind, std::uint16_t chapter, std::string_view fragment) noexcept {
  if (status_ != SegmentStatus::kOk) {
    return status_;
  }
  if (stage_ != Stage::kBlocks || !inBlock_ || linkOpen_ || fragment.size() > kSegmentMostName ||
      kind > LinkKind::kBacklink) {
    return Fail(SegmentStatus::kMisused);
  }
  linkOpen_ = true;
  std::array<std::uint8_t, segment_format::kLinkBytes> start{};
  StoreLe16(start, 0, chapter);
  start[2] = static_cast<std::uint8_t>(fragment.size());
  if (!EmitText() ||
      !AppendToBlock(
          HeadOf(std::to_underlying(ItemKind::kLinkStart), std::to_underlying(kind), start.size() + fragment.size())) ||
      !AppendToBlock(start) || !AppendToBlock(core::BytesOf(fragment))) {
    return status_;
  }
  return SegmentStatus::kOk;
}

SegmentStatus SegmentWriter::LinkEnd() noexcept {
  if (status_ != SegmentStatus::kOk) {
    return status_;
  }
  if (stage_ != Stage::kBlocks || !inBlock_ || !linkOpen_) {
    return Fail(SegmentStatus::kMisused);
  }
  linkOpen_ = false;
  if (!EmitText() || !EmitItem(std::to_underlying(ItemKind::kLinkEnd), 0, {})) {
    return status_;
  }
  return SegmentStatus::kOk;
}

void SegmentWriter::NotePicture(std::uint16_t number) noexcept {
  if (number == kSegmentNoPicture) {
    return;
  }
  // Finds where the number is, or belongs, among the pictures met so far,
  // which the writer keeps in order.
  std::size_t low = 0;
  std::size_t high = pictureCount_;
  while (low < high) {
    const std::size_t middle = (low + high) / 2;
    if (LoadLe16(pictures_, middle * 2) < number) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  if (low < pictureCount_ && LoadLe16(pictures_, low * 2) == number) {
    return;
  }
  if (pictureCount_ == kSegmentPictures) {
    CountLeftOut(1);
    return;
  }
  std::memmove(pictures_.data() + ((low + 1) * 2), pictures_.data() + (low * 2), (pictureCount_ - low) * 2);
  StoreLe16(pictures_, low * 2, number);
  ++pictureCount_;
}

SegmentStatus SegmentWriter::Picture(std::uint16_t number, std::uint16_t bits, const StyleLength& width,
                                     const StyleLength& height, std::string_view alt) noexcept {
  if (status_ != SegmentStatus::kOk) {
    return status_;
  }
  if (stage_ != Stage::kBlocks || !inBlock_ || alt.size() > kSegmentMostName ||
      blockCharacters_ >= kSegmentMostBlockCharacters) {
    return Fail(SegmentStatus::kMisused);
  }
  std::array<std::uint8_t, segment_format::kPictureBytes> start{};
  StoreLe16(start, 0, number);
  StoreLe16(start, 2, bits);
  StoreLe16(start, 4, static_cast<std::uint16_t>(width.em));
  StoreLe16(start, 6, static_cast<std::uint16_t>(width.px));
  StoreLe16(start, 8, static_cast<std::uint16_t>(width.percent));
  StoreLe16(start, 10, static_cast<std::uint16_t>(height.em));
  StoreLe16(start, 12, static_cast<std::uint16_t>(height.px));
  StoreLe16(start, 14, static_cast<std::uint16_t>(height.percent));
  NotePicture(number);
  ++blockCharacters_;
  if (blockMeasured_) {
    ++blockLetters_;
    ++wordRun_;
  }
  if (!EmitText() || !AppendToBlock(HeadOf(std::to_underlying(ItemKind::kPicture), 0, start.size() + alt.size())) ||
      !AppendToBlock(start) || !AppendToBlock(core::BytesOf(alt))) {
    return status_;
  }
  return SegmentStatus::kOk;
}

std::span<const std::uint8_t> SegmentWriter::BeginIndexPage() noexcept {
  const std::span<const std::uint8_t> page = index_.first(indexRecords_ * kIndexRecord);
  if (!Append(HeadOf(kSegmentIndexPage, 0, page.size()))) {
    return {};
  }
  const std::span<std::uint8_t> entry = indexEntries_.subspan(indexPages_ * kPageEntry, kPageEntry);
  StoreLe32(entry, 0, Bytes());
  StoreLe32(entry, 4, indexFirst_);
  StoreLe32(entry, 8, core::Crc32(page));
  ++indexPages_;
  indexRecords_ = 0;
  return page;
}

std::span<const std::uint8_t> SegmentWriter::BeginAnchorPage() noexcept {
  const std::span<const std::uint8_t> page = anchors_.first(anchorFill_);
  if (!Append(HeadOf(kSegmentAnchorPage, 0, page.size()))) {
    return {};
  }
  const std::span<std::uint8_t> entry = anchorEntries_.subspan(anchorPages_ * kPageEntry, kPageEntry);
  StoreLe32(entry, 0, Bytes());
  StoreLe16(entry, 4, static_cast<std::uint16_t>(anchorFill_));
  StoreLe16(entry, 6, static_cast<std::uint16_t>(anchorIds_));
  StoreLe32(entry, 8, core::Crc32(page));
  ++anchorPages_;
  anchorFill_ = 0;
  anchorIds_ = 0;
  return page;
}

SegmentStatus SegmentWriter::EndBlock(bool carriedOn) noexcept {
  if (status_ != SegmentStatus::kOk) {
    return status_;
  }
  if (stage_ != Stage::kBlocks || !inBlock_ || linkOpen_) {
    return Fail(SegmentStatus::kMisused);
  }
  // A block always has at least one character.
  const std::uint32_t characters = blockCharacters_ == 0 ? 1U : blockCharacters_;
  std::array<std::uint8_t, 4> number{};
  StoreLe32(number, 0, characters);
  if (!EmitText() ||
      !AppendToBlock(HeadOf(std::to_underlying(ItemKind::kEnd), carriedOn ? kEndCarriedOn : std::uint8_t{0},
                            segment_format::kEndBytes)) ||
      !AppendToBlock(number)) {
    return status_;
  }
  StoreLe32(number, 0, blockChecksum_);
  if (!Append(number)) {
    return status_;
  }
  inBlock_ = false;
  MeasureBlock();
  if (blocks_ < kSegmentIndexedBlocks) {
    if (indexRecords_ == 0) {
      indexFirst_ = characters_;
    }
    const std::span<std::uint8_t> record = index_.subspan(indexRecords_ * kIndexRecord, kIndexRecord);
    StoreLe32(record, segment_format::kIndexAtOffset, blockStart_);
    StoreLe32(record, segment_format::kIndexAtCharacters, characters_);
    StoreLe32(record, segment_format::kIndexAtSource, blockSource_);
    record[segment_format::kIndexAtKind] = blockKind_;
    StoreLe16(record, segment_format::kIndexAtBreaking, blockBreaking_);
    record[15] = 0;
    ++indexRecords_;
  } else {
    CountLeftOut(1);
  }
  ++blocks_;
  characters_ += characters;
  lastSource_ = blockSource_;
  if (indexRecords_ == kSegmentBlocksInPage) {
    const std::span<const std::uint8_t> page = BeginIndexPage();
    if (status_ != SegmentStatus::kOk || !Append(page)) {
      return status_;
    }
  }
  return SegmentStatus::kOk;
}

bool SegmentWriter::TableBefore(const BlockStyle& style) noexcept {
  const bool inCell = (style.has & kBlockTable) != 0 && (style.has & kBlockTableStart) != 0;
  const bool begins = inCell && style.tableStart == 0;
  if (tableOpen_ && (!inCell || begins) && !EndTable()) {
    return false;
  }
  if (begins) {
    tableOpen_ = true;
    tableFirst_ = blocks_;
    columns_ = {};
    columnsMeasured_ = 0;
  }
  blockMeasured_ = tableOpen_ && inCell && style.tableDepth == 1 && style.columnSpan <= 1;
  blockColumn_ = static_cast<std::uint8_t>(std::min<std::size_t>(style.column, kSegmentTableColumns - 1));
  blockLetters_ = 0;
  wordRun_ = 0;
  blockWord_ = 0;
  return true;
}

void SegmentWriter::MeasureBlock() noexcept {
  if (!blockMeasured_) {
    return;
  }
  blockMeasured_ = false;
  SegmentColumn& column = columns_[blockColumn_];
  column.word = std::max(column.word, Held(std::max(blockWord_, wordRun_)));
  column.line = std::max(column.line, Held(blockLetters_));
  columnsMeasured_ = std::max<std::size_t>(columnsMeasured_, blockColumn_ + std::size_t{1});
}

bool SegmentWriter::EndTable() noexcept {
  if (!tableOpen_) {
    return true;
  }
  tableOpen_ = false;
  if (columnsMeasured_ < 2) {
    return true;  // Fewer than two columns: no width to share among them.
  }
  if (tables_ == kSegmentTables) {
    CountLeftOut(1);
    return true;
  }
  std::array<std::uint8_t, kSegmentTableColumns * kColumnBytes> body{};
  const std::size_t bytes = columnsMeasured_ * kColumnBytes;
  for (std::size_t i = 0; i < columnsMeasured_; ++i) {
    StoreLe16(body, i * kColumnBytes, columns_[i].word);
    StoreLe16(body, (i * kColumnBytes) + 2, columns_[i].line);
  }
  const std::span<const std::uint8_t> page = std::span<const std::uint8_t>(body).first(bytes);
  if (!Append(HeadOf(kSegmentColumnsPage, static_cast<std::uint8_t>(columnsMeasured_), bytes))) {
    return false;
  }
  const std::span<std::uint8_t> entry = tableEntries_.subspan(tables_ * kTableEntry, kTableEntry);
  StoreLe32(entry, 0, tableFirst_);
  StoreLe32(entry, 4, Bytes());
  StoreLe32(entry, 8, core::Crc32(page));
  ++tables_;
  return Append(page);
}

SegmentStatus SegmentWriter::Anchor(std::string_view name) noexcept {
  if (status_ != SegmentStatus::kOk) {
    return status_;
  }
  if (stage_ != Stage::kBlocks) {
    return Fail(SegmentStatus::kMisused);
  }
  if (name.empty()) {
    return SegmentStatus::kOk;
  }
  // The id is in the current block, or in the block that follows: either
  // way, in the next block to be ended.
  if (name.size() > kSegmentMostName || blocks_ >= kSegmentIndexedBlocks) {
    CountLeftOut(1);
    return SegmentStatus::kOk;
  }
  const std::size_t bytes = name.size() + kAnchorOther;
  if (anchorFill_ + bytes > anchors_.size()) {
    if (anchorPages_ + 1 == kSegmentAnchorPages) {
      CountLeftOut(1);  // This page is the last one allowed.
      return SegmentStatus::kOk;
    }
    // The page goes between two items, never inside one: the text item
    // being assembled is not in the segment yet, and follows the page.
    const std::span<const std::uint8_t> page = BeginAnchorPage();
    if (status_ != SegmentStatus::kOk || !Append(page)) {
      return status_;
    }
  }
  const std::span<std::uint8_t> entry = anchors_.subspan(anchorFill_, bytes);
  entry[0] = static_cast<std::uint8_t>(name.size());
  std::memcpy(entry.data() + 1, name.data(), name.size());
  StoreLe16(entry, 1 + name.size(), static_cast<std::uint16_t>(blocks_));
  StoreLe32(entry, 3 + name.size(), inBlock_ ? blockCharacters_ : 0U);
  anchorFill_ += bytes;
  ++anchorIds_;
  return SegmentStatus::kOk;
}

std::uint8_t SegmentWriter::Language(std::string_view tag) noexcept {
  if (tag.empty() || stage_ != Stage::kBlocks) {
    return 0;
  }
  std::size_t at = 0;
  for (std::size_t number = 1; number <= languages_; ++number) {
    const std::size_t length = tags_[at];
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): bytes as the characters they are.
    if (tag == std::string_view(reinterpret_cast<const char*>(tags_.data()) + at + 1, length)) {
      return static_cast<std::uint8_t>(number);
    }
    at += 1 + length;
  }
  if (tag.size() > kSegmentMostLanguage || languages_ == kSegmentLanguages) {
    CountLeftOut(1);
    return 0;
  }
  tags_[tagsFill_] = static_cast<std::uint8_t>(tag.size());
  std::memcpy(tags_.data() + tagsFill_ + 1, tag.data(), tag.size());
  tagsFill_ += 1 + tag.size();
  ++languages_;
  return static_cast<std::uint8_t>(languages_);
}

void SegmentWriter::CountLeftOut(std::uint32_t count) noexcept {
  leftOut_ = count > kMostLeftOut - std::min(leftOut_, kMostLeftOut) ? kMostLeftOut : leftOut_ + count;
}

SegmentStatus SegmentWriter::BeginEndBlocks() noexcept {
  if (status_ != SegmentStatus::kOk) {
    return status_;
  }
  if (stage_ != Stage::kBlocks || inBlock_) {
    return Fail(SegmentStatus::kMisused);
  }
  if (!EndTable()) {
    return status_;
  }
  stage_ = Stage::kEndIndex;
  waitingInDirectory_ = false;
  return SegmentStatus::kOk;
}

std::uint16_t SegmentWriter::PictureNumber(std::size_t index) const noexcept {
  return index < pictureCount_ ? LoadLe16(pictures_, index * 2) : kSegmentNoPicture;
}

SegmentStatus SegmentWriter::SetPictureSize(std::size_t index, std::uint16_t width, std::uint16_t height) noexcept {
  if (status_ != SegmentStatus::kOk) {
    return status_;
  }
  if (stage_ != Stage::kPictures || index >= pictureCount_) {
    return Fail(SegmentStatus::kMisused);
  }
  const std::span<std::uint8_t> entry = index_.subspan(index * kPictureEntry, kPictureEntry);
  StoreLe16(entry, 2, width);
  StoreLe16(entry, 4, height);
  entry[6] = 1;
  return SegmentStatus::kOk;
}

SegmentStatus SegmentWriter::BeginFinish(ChapterState state, std::uint8_t reason, std::uint32_t sourceBytes) noexcept {
  if (status_ != SegmentStatus::kOk) {
    return status_;
  }
  if (stage_ != Stage::kPictures || !HoldsText(state)) {
    return Fail(SegmentStatus::kMisused);
  }
  chapter_.state = state;
  chapter_.reason = reason;
  directoryOffset_ = Bytes();
  directoryChecksum_ = 0;
  std::array<std::uint8_t, kDirectoryHead> head{};
  StoreLe16(head, segment_format::kDirectoryAtIndexPages, static_cast<std::uint16_t>(indexPages_));
  StoreLe16(head, segment_format::kDirectoryAtAnchorPages, static_cast<std::uint16_t>(anchorPages_));
  StoreLe16(head, segment_format::kDirectoryAtPictures, static_cast<std::uint16_t>(pictureCount_));
  StoreLe16(head, segment_format::kDirectoryAtLanguages, static_cast<std::uint16_t>(languages_));
  StoreLe32(head, segment_format::kDirectoryAtBlocks, blocks_);
  StoreLe32(head, segment_format::kDirectoryAtCharacters, characters_);
  StoreLe32(head, segment_format::kDirectoryAtSourceBytes, sourceBytes);
  StoreLe16(head, segment_format::kDirectoryAtTables, static_cast<std::uint16_t>(tables_));
  // Where the writer does not keep the characters, the directory records no
  // rows, and records them as not whole if the text had any.
  const bool whole = keepCharacters_
                         ? characterSet_.Whole()
                         : std::ranges::all_of(chapter_.characterRows, [](std::uint8_t bits) { return bits == 0; });
  StoreLe16(head, segment_format::kDirectoryAtCharacterRows,
            static_cast<std::uint16_t>(characterSet_.Rows() | (whole ? 0U : kSegmentCharactersLeftOut)));
  directoryChecksum_ = core::Crc32(head);
  if (!Append(head)) {
    return status_;
  }
  stage_ = Stage::kDirectory;
  directoryPart_ = 0;
  waitingInDirectory_ = true;
  return SegmentStatus::kOk;
}

bool SegmentWriter::Step() noexcept {
  if (status_ != SegmentStatus::kOk) {
    return false;
  }
  if (!waiting_.empty()) {
    // Adds more of what an earlier step began; the next stage runs once all
    // of it is added.
    static_cast<void>(Drain());
    return status_ == SegmentStatus::kOk;
  }
  switch (stage_) {
    case Stage::kEndIndex:
      stage_ = Stage::kEndAnchors;
      if (indexRecords_ > 0) {
        waiting_ = BeginIndexPage();
      }
      return status_ == SegmentStatus::kOk;
    case Stage::kEndAnchors:
      // Where the writer does not keep the characters, there is no page of
      // characters and no step for it.
      stage_ = keepCharacters_ ? Stage::kEndCharacters : Stage::kEndLast;
      if (anchorFill_ > 0) {
        waiting_ = BeginAnchorPage();
      }
      return status_ == SegmentStatus::kOk;
    case Stage::kEndCharacters:
      stage_ = Stage::kEndLast;
      if (keepCharacters_ && !characterSet_.Whole()) {
        CountLeftOut(1);
      }
      if (characterSet_.Rows() > 0) {
        const std::span<const std::uint8_t> page = characterSet_.Bytes();
        if (!Append(HeadOf(kSegmentCharactersPage, static_cast<std::uint8_t>(characterSet_.Rows()), page.size()))) {
          return false;
        }
        StoreLe32(charactersEntry_, 0, Bytes());
        StoreLe32(charactersEntry_, 4, core::Crc32(page));
        waiting_ = page;
      }
      return status_ == SegmentStatus::kOk;
    case Stage::kEndLast:
      // The writer no longer needs the index page: from here on its memory
      // holds the pictures' records, each with no size until the caller sets
      // one.
      for (std::size_t i = 0; i < pictureCount_; ++i) {
        const std::span<std::uint8_t> entry = index_.subspan(i * kPictureEntry, kPictureEntry);
        std::ranges::fill(entry, std::uint8_t{0});
        StoreLe16(entry, 0, LoadLe16(pictures_, i * 2));
      }
      stage_ = Stage::kPictures;
      return false;
    case Stage::kDirectory:
      switch (directoryPart_++) {
        case 0:
          waiting_ = indexEntries_.first(indexPages_ * kPageEntry);
          return true;
        case 1:
          waiting_ = anchorEntries_.first(anchorPages_ * kPageEntry);
          return true;
        case 2:
          waiting_ = index_.first(pictureCount_ * kPictureEntry);
          return true;
        case 3:
          waiting_ = tableEntries_.first(tables_ * kTableEntry);
          return true;
        case 4:
          // The entry of the page of characters, where there is such a page;
          // otherwise the tags, in the same step.
          if (characterSet_.Rows() > 0) {
            waiting_ = std::span<const std::uint8_t>(charactersEntry_).first(kCharactersEntry);
            return true;
          }
          ++directoryPart_;
          [[fallthrough]];
        case 5:
          waiting_ = tags_.first(tagsFill_);
          return true;
        default:
          stage_ = Stage::kLastPage;
          return true;
      }
    case Stage::kLastPage:
      if (!Flush()) {
        return false;
      }
      chapter_.leftOut = static_cast<std::uint16_t>(std::min(leftOut_, kMostLeftOut));
      chapter_.segmentOffset = offset_;
      chapter_.segmentBytes = flushed_;
      chapter_.directoryOffset = directoryOffset_;
      chapter_.directoryBytes = flushed_ - directoryOffset_;
      chapter_.directoryChecksum = directoryChecksum_;
      chapter_.blocks = blocks_;
      chapter_.characters = characters_;
      stage_ = Stage::kDone;
      return false;
    case Stage::kIdle:
    case Stage::kBlocks:
    case Stage::kPictures:
    case Stage::kDone:
      return false;
  }
  return false;
}

}  // namespace bn::epub
