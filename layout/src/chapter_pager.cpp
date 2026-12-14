#include "layout/chapter_pager.h"

#include <algorithm>
#include <utility>

#include "core/utf8.h"

namespace bn::layout {

namespace {

using epub::ItemKind;
using epub::SegmentBlock;
using epub::SegmentItem;
using epub::SegmentStatus;

// The pager passes all of a block to the chooser.
constexpr std::uint32_t kNoLimit = 0xFFFFFFFFU;
// A height that no page has room for below a line already on it. The pager
// offers a line with this height when there is no record to store it in.
constexpr std::uint16_t kTallerThanAnyPage = 65535;

constexpr bool Has(std::uint16_t bits, std::uint16_t bit) noexcept {
  return (std::uint32_t{bits} & std::uint32_t{bit}) != 0;
}

constexpr std::uint16_t AtLeastOne(std::uint16_t height) noexcept { return height == 0 ? std::uint16_t{1} : height; }

}  // namespace

// The size that the header states.
static_assert(sizeof(ChapterLine) == 32);

const char* PagerStatusName(PagerStatus status) noexcept {
  switch (status) {
    case PagerStatus::kOk:
      return "ok";
    case PagerStatus::kMisused:
      return "misused";
    case PagerStatus::kNoMemory:
      return "no memory";
    case PagerStatus::kBadHeight:
      return "bad height";
    case PagerStatus::kNoSuchBlock:
      return "no such block";
    case PagerStatus::kReadFailed:
      return "read failed";
    case PagerStatus::kSetFailed:
      return "set failed";
    case PagerStatus::kGivenUp:
      return "given up";
  }
  return "unknown";
}

ChapterPager::ChapterPager(epub::SegmentReader& reader, ParagraphSetter& setter, TextMeasure& measure,
                           BlockSetting& setting, std::span<PageFromBottom::Entry> entries,
                           std::span<ChapterLine> lines) noexcept
    : reader_(reader), setter_(setter), measure_(measure), setting_(setting), lines_(lines), bottom_(entries) {}

// ---- Beginning and ending a piece of work ----

PagerStatus ChapterPager::Begin(Job job, std::uint16_t pageHeight) noexcept {
  if (job_ != Job::kNone || !reader_.IsOpen()) {
    return PagerStatus::kMisused;  // The work under way continues unchanged.
  }
  page_ = ChapterPage{};
  step_ = StepWork{};
  feed_ = Feed::kIdle;
  placed_ = false;
  sink_ = nullptr;
  count_ = 0;
  seeking_ = false;
  hasPending_ = false;
  over_ = false;
  hasRefused_ = false;
  forced_ = false;
  given_ = false;
  toPass_ = 0;
  y_ = 0;
  stop_ = false;
  inRow_ = false;
  rowTooHigh_ = false;
  rowSeeking_ = false;
  pastAsked_ = false;
  if (lines_.size() < kMinLines) {
    return Fail(PagerStatus::kNoMemory);
  }
  if (pageHeight == 0) {
    return Fail(PagerStatus::kBadHeight);
  }
  pageHeight_ = pageHeight;
  status_ = PagerStatus::kOk;
  job_ = job;
  return status_;
}

PagerStatus ChapterPager::Fail(PagerStatus status) noexcept {
  status_ = status;
  job_ = Job::kNone;
  feed_ = Feed::kIdle;
  placed_ = false;
  inRow_ = false;
  return status_;
}

void ChapterPager::FailRead(SegmentStatus status) noexcept {
  readerStatus_ = status;
  Fail(PagerStatus::kReadFailed);
}

void ChapterPager::GiveUp() noexcept {
  if (job_ != Job::kNone) {
    Fail(PagerStatus::kGivenUp);
  }
}

void ChapterPager::Done() noexcept {
  status_ = PagerStatus::kOk;
  job_ = Job::kNone;
  feed_ = Feed::kIdle;
}

void ChapterPager::Forget() noexcept {
  remembered_ = {};
  rememberNext_ = 0;
  kept_ = {};
  keepNext_ = 0;
  rows_ = {};
  rowNext_ = 0;
  firstRows_ = {};
  firstRowNext_ = 0;
  tables_ = {};
  tableNext_ = 0;
  placed_ = false;
}

PagerStatus ChapterPager::BeginDown(ChapterPlace first, std::uint16_t pageHeight) noexcept {
  if (const PagerStatus status = Begin(Job::kDown, pageHeight); status != PagerStatus::kOk) {
    return status;
  }
  asked_ = first;
  BeginFillingDown(first);
  return status_;
}

PagerStatus ChapterPager::BeginUp(ChapterPlace before, std::uint16_t pageHeight) noexcept {
  if (const PagerStatus status = Begin(Job::kUpFind, pageHeight); status != PagerStatus::kOk) {
    return status;
  }
  if (bottom_.Begin(pageHeight) != PageStatus::kOk) {
    return Fail(PagerStatus::kNoMemory);
  }
  asked_ = before;
  if (before.block >= reader_.Blocks()) {
    // The chapter's end: no part of a block there, and everything above it.
    block_ = reader_.Blocks();
    limit_ = 0;
  } else {
    block_ = before.block;
    limit_ = before.into;
  }
  NextUpBlock();
  return status_;
}

PagerStatus ChapterPager::BeginAbout(ChapterPlace place, std::uint16_t pageHeight) noexcept {
  if (const PagerStatus status = Begin(Job::kAboutFind, pageHeight); status != PagerStatus::kOk) {
    return status;
  }
  if (place.block >= reader_.Blocks()) {
    return Fail(PagerStatus::kNoSuchBlock);
  }
  (void)holding_.Begin(pageHeight);
  asked_ = place;
  firstGiven_ = place.block;
  seeking_ = true;
  holding_.BeginBlock();
  StartBlock(place.block);
  return status_;
}

PagerStatus ChapterPager::BeginLines(std::uint32_t block, ChapterLineSink& sink, std::uint16_t pageHeight) noexcept {
  if (const PagerStatus status = Begin(Job::kLines, pageHeight); status != PagerStatus::kOk) {
    return status;
  }
  if (block >= reader_.Blocks()) {
    return Fail(PagerStatus::kNoSuchBlock);
  }
  sink_ = &sink;
  StartBlock(block);
  return status_;
}

bool ChapterPager::Step() noexcept {
  if (job_ == Job::kNone) {
    return false;
  }
  step_ = StepWork{};
  FeedStep();
  return job_ != Job::kNone;
}

// ---- Reading a block and laying it out ----

void ChapterPager::Remember(std::uint32_t block, bool keepWithNext, std::uint16_t spaceAfter) noexcept {
  Remembered* slot = nullptr;
  for (Remembered& entry : remembered_) {
    if (entry.known && entry.block == block) {
      slot = &entry;
    }
  }
  if (slot == nullptr) {
    slot = &remembered_[rememberNext_];
    rememberNext_ = (rememberNext_ + 1) % remembered_.size();
  }
  *slot = {.known = true, .keepWithNext = keepWithNext, .spaceAfter = spaceAfter, .block = block};
}

const ChapterPager::Remembered* ChapterPager::Recall(std::uint32_t block) const noexcept {
  for (const Remembered& entry : remembered_) {
    if (entry.known && entry.block == block) {
      return &entry;
    }
  }
  return nullptr;
}

void ChapterPager::Keep(std::uint32_t block, std::uint32_t offset, std::uint32_t charactersBefore) noexcept {
  if (block == Kept::kNoBlock) {
    return;
  }
  Kept* slot = nullptr;
  for (Kept& entry : kept_) {
    if (entry.block == block) {
      slot = &entry;
    }
  }
  if (slot == nullptr) {
    slot = &kept_[keepNext_];
    keepNext_ = (keepNext_ + 1) % kept_.size();
  }
  *slot = {.block = block, .offset = offset, .charactersBefore = charactersBefore};
}

const ChapterPager::Kept* ChapterPager::PlaceOf(std::uint32_t block) const noexcept {
  if (block == Kept::kNoBlock) {
    return nullptr;
  }
  for (const Kept& entry : kept_) {
    if (entry.block == block) {
      return &entry;
    }
  }
  return nullptr;
}

void ChapterPager::StartBlock(std::uint32_t block) noexcept {
  ResetBlock(block);
  if (block == 0) {
    GoTo(block, Feed::kHead);
    return;
  }
  if (const Remembered* before = Recall(block - 1); before != nullptr) {
    keptWithBefore_ = before->keepWithNext;
    spaceAbove_ = before->spaceAfter;
    GoTo(block, Feed::kHead);
    return;
  }
  GoTo(block - 1, Feed::kBeforeHead);
}

void ChapterPager::ResetBlock(std::uint32_t block) noexcept {
  block_ = block;
  stop_ = false;
  blockLines_ = 0;
  somethingSeen_ = false;
  text_ = {};
  picture_ = {};
  keptWithBefore_ = false;
  spaceAbove_ = 0;
  capital_ = CapitalGatherer{};
  capitalText_ = {};
  beside_ = 0;
  droppedWidth_ = 0;
  droppedBytes_ = 0;
  hasHeld_ = false;
  carriedOn_ = false;
}

void ChapterPager::GoTo(std::uint32_t block, Feed then) noexcept {
  then_ = then;
  goingTo_ = block;
  if (placed_ && nextBlock_ == block) {
    feed_ = then;
    return;
  }
  placed_ = false;
  // Through the index; or, for a block past the last indexed block, by
  // reading on from that one. Not through the index where the pager kept the
  // block's location.
  const std::uint32_t indexed = reader_.IndexedBlocks();
  if (indexed == 0) {
    FailRead(SegmentStatus::kDamaged);
    return;
  }
  passing_ = block;
  const Kept* kept = PlaceOf(block);
  if (kept == nullptr) {
    passing_ = std::min(block, indexed - 1);
    kept = PlaceOf(passing_);
  }
  if (kept != nullptr) {
    epub::SegmentPlace place;
    place.found = true;
    place.block = kept->block;
    place.offset = kept->offset;
    place.charactersBefore = kept->charactersBefore;
    if (const SegmentStatus status = reader_.Seek(place); status != SegmentStatus::kOk) {
      FailRead(status);
      return;
    }
    ++blocksKnown_;
    if (passing_ == goingTo_) {
      placed_ = true;
      nextBlock_ = goingTo_;
      feed_ = then_;
    } else {
      feed_ = Feed::kPassHead;
    }
    return;
  }
  if (const SegmentStatus status = reader_.BeginFindBlock(passing_); status != SegmentStatus::kOk) {
    FailRead(status);
    return;
  }
  feed_ = Feed::kFinding;
}

void ChapterPager::StepFinding() noexcept {
  ++step_.readerCalls;
  if (reader_.Step()) {
    return;
  }
  if (reader_.Status() != SegmentStatus::kOk) {
    FailRead(reader_.Status());
    return;
  }
  const epub::SegmentPlace place = reader_.Place();
  if (!place.found || place.atEnd) {
    FailRead(SegmentStatus::kDamaged);
    return;
  }
  // The index page is in memory, so the pager keeps the locations of the
  // block after this one and of the blocks before it now, the furthest
  // last, so that the nearest are the first that other locations replace.
  epub::SegmentPlace other;
  if (reader_.PlaceInHand(place.block + 1, other)) {
    Keep(other.block, other.offset, other.charactersBefore);
  }
  Keep(place.block, place.offset, place.charactersBefore);
  for (std::uint32_t back = 1; back + 2 <= kPlacesKept && back <= place.block; ++back) {
    if (!reader_.PlaceInHand(place.block - back, other)) {
      break;
    }
    Keep(other.block, other.offset, other.charactersBefore);
  }
  if (const SegmentStatus status = reader_.Seek(place); status != SegmentStatus::kOk) {
    FailRead(status);
    return;
  }
  ++blocksFound_;
  if (passing_ == goingTo_) {
    placed_ = true;
    nextBlock_ = goingTo_;
    feed_ = then_;
  } else {
    feed_ = Feed::kPassHead;
  }
}

void ChapterPager::StepPassing() noexcept {
  ++step_.readerCalls;
  if (feed_ == Feed::kPassHead) {
    SegmentBlock head;
    const SegmentStatus status = reader_.ReadBlock(head);
    if (status == SegmentStatus::kOk) {
      Keep(head.index, head.offset, head.charactersBefore);
      feed_ = Feed::kPassItems;
    } else if (status != SegmentStatus::kMore) {
      FailRead(status);
    }
    return;
  }
  SegmentItem item;
  const SegmentStatus status = reader_.NextItem(item);
  if (status == SegmentStatus::kMore) {
    return;
  }
  if (status != SegmentStatus::kOk) {
    FailRead(status);
    return;
  }
  if (item.kind != ItemKind::kEnd) {
    return;
  }
  ++passing_;
  ++blocksPassed_;
  if (passing_ == goingTo_) {
    placed_ = true;
    nextBlock_ = goingTo_;
    feed_ = then_;
  } else {
    feed_ = Feed::kPassHead;
  }
}

void ChapterPager::StepBeforeHead() noexcept {
  ++step_.readerCalls;
  SegmentBlock head;
  const SegmentStatus status = reader_.ReadBlock(head);
  if (status == SegmentStatus::kMore) {
    return;
  }
  if (status != SegmentStatus::kOk) {
    FailRead(status);
    return;
  }
  Keep(head.index, head.offset, head.charactersBefore);
  BlockMeasures measures;
  setting_.MeasureBlock(head, measures);
  keptWithBefore_ = Has(head.style.breaking, epub::kBreakKeepWithNext);
  spaceAbove_ = measures.spaceAfter;
  Remember(block_ - 1, keptWithBefore_, spaceAbove_);
  ++headsRead_;
  placed_ = false;
  if (block_ >= reader_.IndexedBlocks()) {
    // The index has no location for the block: the pager reaches it by
    // reading through the block before it.
    passing_ = block_ - 1;
    goingTo_ = block_;
    then_ = Feed::kHead;
    feed_ = Feed::kPassItems;
    return;
  }
  GoTo(block_, Feed::kHead);
}

void ChapterPager::StepHead() noexcept {
  ++step_.readerCalls;
  const SegmentStatus status = reader_.ReadBlock(head_);
  if (status == SegmentStatus::kMore) {
    return;
  }
  if (status != SegmentStatus::kOk) {
    FailRead(status);
    return;
  }
  TakeHead();
}

void ChapterPager::TakeHead() noexcept {
  placed_ = false;
  Keep(head_.index, head_.offset, head_.charactersBefore);
  if (inRow_ ? RowHead() : EnterRow()) {
    return;
  }
  measures_ = BlockMeasures{};
  setting_.MeasureBlock(head_, measures_);
  if (inRow_ && block_ == row_.first && measures_.characterWidth != 0 && reader_.Tables() != 0 &&
      ColumnsOf(rowTable_) == nullptr) {
    // The pager first reads the measures of the table's columns, a step at a
    // time, and then resumes with the held head.
    if (const SegmentStatus status = reader_.BeginReadColumns(rowTable_); status != SegmentStatus::kOk) {
      FailRead(status);
      return;
    }
    feed_ = Feed::kColumns;
    return;
  }
  Remember(block_, Has(head_.style.breaking, epub::kBreakKeepWithNext), measures_.spaceAfter);
  lineHeight_ = AtLeastOne(measures_.lineHeight);
  // With a capital that may be dropped, the pager does not know how wide the
  // block's first lines are until it knows the capital, so it begins the
  // setter then. In a row laid out side by side, the pager drops no capital.
  if (inRow_) {
    if (!MeasureCell()) {
      RowInOrder();  // Its columns would be too narrow.
      return;
    }
  } else {
    capital_.Begin(head_);
  }
  if (!capital_.Gathering() && !BeginSetter()) {
    return;
  }
  RunMeasures run;
  setting_.MeasureRun(head_, epub::RunStyle{}, run);
  style_ = run.style;
  setter_.UseHyphenator(run.hyphenator);
  capitalStyle_ = style_;
  ++blocksSet_;
  feed_ = Feed::kItems;
}

bool ChapterPager::BeginSetter() noexcept {
  // The lines beside a drop cap are as wide as the block's later lines less
  // the capital. The first of them, the block's first line, has no indent,
  // since the capital stands where the line would begin. Without a drop
  // cap, the first line has its own width where the record sets one.
  std::size_t first = 0;
  if (beside_ != 0) {
    for (std::size_t i = 0; i < beside_; ++i) {
      firstWidths_[i] = static_cast<std::uint16_t>(measures_.restWidth - droppedWidth_);
    }
    first = beside_;
  } else if (measures_.firstWidth != measures_.restWidth) {
    firstWidths_[0] = measures_.firstWidth;
    first = 1;
  }
  const ParagraphSettings settings{
      .widths = {.first = std::span<const std::uint16_t>(firstWidths_).first(first), .rest = measures_.restWidth},
      .hyphenPenalty = measures_.hyphenPenalty,
      .hyphenCosts = measures_.hyphenCosts};
  if (const ParagraphStatus begun = setter_.Begin(settings, measure_, *this); begun != ParagraphStatus::kOk) {
    setterStatus_ = begun;
    Fail(PagerStatus::kSetFailed);
    return false;
  }
  return true;
}

std::uint8_t DroppedLines(std::uint16_t size) noexcept {
  constexpr std::uint16_t kDroppedFrom = 1800;
  constexpr std::uint16_t kThreeAbove = 4000;
  return size < kDroppedFrom ? 0 : size <= kThreeAbove ? 2 : 3;
}

BookPicture BookPictureSize(const epub::StyleLength& width, const epub::StyleLength& height,
                            const epub::SegmentPicture* picture) noexcept {
  if (picture == nullptr || !picture->sized || picture->width == 0 || picture->height == 0) {
    return {};
  }
  // A length in CSS pixels, rounded to the nearest: an em is 64 parts, and a
  // pixel is 8. A length that is not positive declares nothing.
  const auto pixels = [](const epub::StyleLength& length) {
    const std::int64_t eighths = ((std::int64_t{length.em} * kBookTextPixels * 8) / 64) + length.px;
    return std::max<std::int64_t>((eighths + 4) / 8, 0);
  };
  const std::int64_t declaredWidth = pixels(width);
  const std::int64_t declaredHeight = pixels(height);
  const std::int64_t across = picture->width;
  const std::int64_t down = picture->height;
  // As high as its declared width makes it, unless its declared height is
  // less; and as wide as that height makes it.
  std::int64_t high = declaredHeight > 0 ? declaredHeight : down;
  if (declaredWidth > 0) {
    const std::int64_t fromWidth = ((down * declaredWidth) + (across / 2)) / across;
    high = declaredHeight > 0 ? std::min(fromWidth, declaredHeight) : fromWidth;
  }
  high = std::max<std::int64_t>(high, 1);
  const std::int64_t wide = std::max<std::int64_t>(((across * high) + (down / 2)) / down, 1);
  return {.width = static_cast<std::uint32_t>(wide), .height = static_cast<std::uint32_t>(high)};
}

std::uint8_t DroppedPictureLines(const BookPicture& shown) noexcept {
  if (shown.width == 0 || shown.width > kWidestDroppedPicture) {
    return 0;
  }
  // Its height as a letter's size is stated: in thousandths of the text's size.
  const std::uint64_t size = (std::uint64_t{shown.height} * 1000) / kBookTextPixels;
  return DroppedLines(static_cast<std::uint16_t>(std::min<std::uint64_t>(size, 65535)));
}

namespace {

// A limit's share of `whole`, in thousandths, rounded down to a whole unit;
// or `none` where the limit sets no limit.
std::int64_t ShareOf(std::uint16_t thousandths, std::int64_t whole, std::int64_t none) noexcept {
  return thousandths == kNoSpacingLimit ? none : (whole * thousandths) / 1000;
}

}  // namespace

bool IsCentered(const epub::BlockStyle& said) noexcept {
  return (said.breaking & epub::kBreakCentred) != 0 && (said.has & epub::kBlockWidth) != 0;
}

SideMargins CenteredMargins(std::int64_t left, std::int64_t right, std::int64_t width,
                            std::int64_t pageWidth) noexcept {
  const std::int64_t spare = pageWidth - left - right - width;
  if (spare <= 0) {
    return {.left = left, .right = right};
  }
  return {.left = left + (spare / 2), .right = right + spare - (spare / 2)};
}

BlockSides HeldSides(std::int64_t left, std::int64_t right, std::int64_t indent, bool fromRight, std::int64_t pageWidth,
                     const SpacingLimits& limits) noexcept {
  const std::int64_t page = std::max<std::int64_t>(pageWidth, 0);
  const std::int64_t room = page - (page / 10);  // The most of the page that the margins may occupy.
  const std::int64_t mostMargin = std::min(ShareOf(limits.mostMargin, page, page), room);
  const std::int64_t mostIndent = ShareOf(limits.mostIndent, page, page);
  BlockSides sides;
  sides.left = std::clamp<std::int64_t>(left, 0, mostMargin);
  sides.right = std::clamp<std::int64_t>(right, 0, std::min(mostMargin, room - sides.left));
  sides.firstLeft = sides.left;
  sides.firstRight = sides.right;
  std::int64_t& start = fromRight ? sides.firstRight : sides.firstLeft;
  const std::int64_t other = fromRight ? sides.left : sides.right;
  start = std::clamp<std::int64_t>(start + std::clamp<std::int64_t>(indent, -mostIndent, mostIndent), 0, room - other);
  return sides;
}

std::int64_t HeldSpace(std::int64_t space, std::int64_t pageHeight, const SpacingLimits& limits) noexcept {
  return std::clamp<std::int64_t>(
      space, 0, std::min<std::int64_t>(ShareOf(limits.mostSpace, std::max<std::int64_t>(pageHeight, 0), 65535), 65535));
}

bool SaysLineHeight(const epub::BlockStyle& said) noexcept {
  return (said.has & epub::kBlockLineHeight) != 0 && (said.lineMultiple != 0 || !said.lineHeight.IsZero());
}

void CapitalGatherer::Begin(const epub::SegmentBlock& head) noexcept {
  *this = CapitalGatherer{};
  wanted_ = static_cast<std::uint8_t>((std::uint32_t{head.style.breaking} & std::uint32_t{epub::kBreakDropped}) >>
                                      epub::kBreakDroppedShift);
  gathering_ = wanted_ != 0;
}

void CapitalGatherer::Take(std::string_view& text) noexcept {
  while (gathering_ && !text.empty()) {
    if (goesOn_ != 0 && core::ContinuesCharacter(text.front())) {
      --goesOn_;
    } else if (wanted_ == 0) {
      gathering_ = false;  // The last character had fewer bytes than its first byte indicated.
      return;
    } else {
      // A character begins; its first byte shows how many more bytes it has.
      --wanted_;
      goesOn_ = static_cast<std::uint8_t>(core::CharacterBytes(text.front()) - 1);
    }
    bytes_[size_] = text.front();
    ++size_;
    text.remove_prefix(1);
    gathering_ = wanted_ != 0 || goesOn_ != 0;
  }
}

bool ChapterPager::ReadPictureSize(epub::SegmentPicture& sized, bool& found) noexcept {
  found = false;
  if (pictureNumber_ == epub::kSegmentNoPicture) {
    return true;
  }
  ++step_.readerCalls;
  if (const SegmentStatus status = reader_.ReadPicture(pictureNumber_, sized, found); status != SegmentStatus::kOk) {
    FailRead(status);
    return false;
  }
  return true;
}

bool ChapterPager::SettleCapital() noexcept {
  capital_.End();
  if (capital_.Started()) {
    const std::string_view capital = capital_.Capital();
    DroppedMeasures dropped;
    setting_.MeasureDropped(head_, capital_.Run(), capital, dropped);
    if (dropped.lines != 0 && dropped.width < measures_.restWidth) {
      beside_ = static_cast<std::uint8_t>(std::min<std::size_t>(dropped.lines, kMostBeside));
      droppedWidth_ = dropped.width;
      droppedBytes_ = static_cast<std::uint32_t>(capital.size());
      ++capitalsDropped_;
    } else {
      capitalText_ = capital;  // In the line, with the rest.
    }
  }
  return BeginSetter();
}

void ChapterPager::StepItems() noexcept {
  ++step_.readerCalls;
  SegmentItem item;
  const SegmentStatus status = reader_.NextItem(item);
  if (status == SegmentStatus::kMore) {
    return;
  }
  if (status != SegmentStatus::kOk) {
    FailRead(status);
    return;
  }
  switch (item.kind) {
    case ItemKind::kText:
      text_ = item.text;
      if (capital_.Gathering() && !text_.empty()) {
        somethingSeen_ = true;
        capital_.Take(text_);
        if (capital_.Gathering()) {
          break;  // More of it may come in the next item.
        }
        if (!SettleCapital()) {
          return;
        }
      }
      if (!text_.empty()) {
        somethingSeen_ = true;
        feed_ = Feed::kText;
      }
      break;
    case ItemKind::kStyle: {
      // A change of style after the capital's first character ends it.
      if (capital_.Gathering() && capital_.Started() && !SettleCapital()) {
        return;
      }
      RunMeasures run;
      setting_.MeasureRun(head_, item.style, run);
      style_ = run.style;
      setter_.UseHyphenator(run.hyphenator);
      if (capital_.Gathering()) {
        capital_.Under(item.style);
        capitalStyle_ = style_;
      }
      break;
    }
    case ItemKind::kPicture:
      if (capital_.TakesPicture()) {
        // The picture is the capital: the pager reads its size next, and then
        // queries the setting.
        capital_.End();
        pictureNumber_ = item.picture;
        pictureWidth_ = item.width;
        pictureHeight_ = item.height;
        feed_ = Feed::kDroppedPicture;
        break;
      }
      if (capital_.Gathering() && !SettleCapital()) {
        return;
      }
      if (head_.kind == std::to_underlying(epub::SegmentBlockKind::kPicture) && !somethingSeen_) {
        pictureNumber_ = item.picture;
        pictureWidth_ = item.width;
        pictureHeight_ = item.height;
        feed_ = Feed::kPictureSize;
      } else {
        picture_ = std::string_view(&kPictureByte, 1);
        feed_ = Feed::kPictureByte;
      }
      somethingSeen_ = true;
      break;
    case ItemKind::kEnd:
      if (capital_.Gathering() && !SettleCapital()) {
        return;
      }
      placed_ = true;
      nextBlock_ = block_ + 1;
      carriedOn_ = item.carriedOn;
      feed_ = Feed::kFinish;
      break;
    case ItemKind::kLinkStart:
    case ItemKind::kLinkEnd:
      break;  // Where a link begins and ends does not matter to a page.
  }
  if (!capitalText_.empty() && feed_ != Feed::kCapital) {
    // The pager passes a capital that is not dropped to the setter before
    // whatever this item brought.
    afterCapital_ = feed_;
    feed_ = Feed::kCapital;
  }
}

void ChapterPager::GiveSetter(std::string_view& text, std::uint16_t style) noexcept {
  ++step_.setterCalls;
  const std::size_t taken = setter_.AddText(text, style);
  charactersSet_ += taken;
  text.remove_prefix(taken);
}

void ChapterPager::FeedStep() noexcept {
  switch (feed_) {
    case Feed::kIdle:
      Fail(PagerStatus::kMisused);
      return;
    case Feed::kFinding:
      StepFinding();
      return;
    case Feed::kPassHead:
    case Feed::kPassItems:
      StepPassing();
      return;
    case Feed::kBeforeHead:
      StepBeforeHead();
      return;
    case Feed::kHead:
      StepHead();
      return;
    case Feed::kItems:
      StepItems();
      return;
    case Feed::kPictureSize: {
      epub::SegmentPicture sized;
      bool found = false;
      if (!ReadPictureSize(sized, found)) {
        return;
      }
      lineHeight_ = AtLeastOne(setting_.PictureHeight(head_, pictureWidth_, pictureHeight_, found ? &sized : nullptr));
      picture_ = std::string_view(&kPictureByte, 1);
      feed_ = Feed::kPictureByte;
      return;
    }
    case Feed::kDroppedPicture: {
      epub::SegmentPicture sized;
      bool found = false;
      if (!ReadPictureSize(sized, found)) {
        return;
      }
      DroppedMeasures dropped;
      setting_.MeasureDroppedPicture(head_, pictureWidth_, pictureHeight_, found ? &sized : nullptr, dropped);
      const bool drops = dropped.lines != 0 && dropped.width < measures_.restWidth;
      if (drops) {
        beside_ = static_cast<std::uint8_t>(std::min<std::size_t>(dropped.lines, kMostBeside));
        droppedWidth_ = dropped.width;
        droppedBytes_ = 1;  // The picture is one character of the block.
        ++capitalsDropped_;
      }
      if (!BeginSetter()) {
        return;
      }
      if (drops) {
        somethingSeen_ = true;
        feed_ = Feed::kItems;
        return;
      }
      // Not dropped: laid out as any other picture is, as high as the picture
      // in a block that is a picture, and in its line otherwise.
      if (head_.kind == std::to_underlying(epub::SegmentBlockKind::kPicture) && !somethingSeen_) {
        lineHeight_ =
            AtLeastOne(setting_.PictureHeight(head_, pictureWidth_, pictureHeight_, found ? &sized : nullptr));
      }
      somethingSeen_ = true;
      picture_ = std::string_view(&kPictureByte, 1);
      feed_ = Feed::kPictureByte;
      return;
    }
    case Feed::kCapital:
      GiveSetter(capitalText_, capitalStyle_);
      if (capitalText_.empty()) {
        feed_ = afterCapital_;
      }
      break;
    case Feed::kText:
      GiveSetter(text_, style_);
      if (text_.empty()) {
        feed_ = Feed::kItems;
      }
      break;
    case Feed::kPictureByte:
      GiveSetter(picture_, style_);
      if (picture_.empty()) {
        feed_ = Feed::kItems;
      }
      break;
    case Feed::kRowHead:
      StepRowHead();
      return;
    case Feed::kRowGive:
      StepRowGive();
      return;
    case Feed::kHeadInHand:
      TakeHead();
      return;
    case Feed::kColumns:
      StepColumns();
      return;
    case Feed::kFinish:
      ++step_.setterCalls;
      // A block that the next block continues ends no paragraph: the setter
      // lays out its last line as any other line.
      if (setter_.Finish(carriedOn_)) {
        if (blockLines_ == 0 && !stop_) {
          // A rule, or a block of nothing but spaces: one empty line.
          OnLine(TextLine{.last = !carriedOn_});
        }
        if (hasHeld_ && !stop_) {
          // The held line is the block's last. The pager keeps it with the
          // line before it, if there is one, unless the paragraph continues
          // in the next block; for a block that continues another, the line
          // before can be that block's last. If the block has fewer lines
          // than its capital stands beside, the pager also makes the line
          // higher by the lines it lacks.
          hasHeld_ = false;
          if ((blockLines_ > 1 || Has(head_.style.breaking, epub::kBreakCarriesOn)) && !carriedOn_) {
            held_.flags = static_cast<std::uint8_t>(std::uint32_t{held_.flags} | std::uint32_t{kLineKept});
          }
          if (blockLines_ < beside_) {
            held_.height = static_cast<std::uint16_t>(std::min<std::uint32_t>(
                std::uint32_t{held_.height} + ((std::uint32_t{beside_} - blockLines_) * lineHeight_), 65535U));
          }
          TakeLine(held_);
        }
        BlockOver(!stop_);
        return;
      }
      break;
  }
  if (stop_) {
    BlockOver(false);
  }
}

void ChapterPager::OnLine(const TextLine& line) noexcept {
  ++step_.lines;
  if (stop_) {
    return;
  }
  ChapterLine made;
  made.block = block_;
  made.begin = line.begin + droppedBytes_;
  made.end = line.end + droppedBytes_;
  made.width = line.width;
  made.height = lineHeight_;
  made.spaces = line.spaces;
  std::uint32_t flags = (line.hyphen ? std::uint32_t{kLineHyphen} : 0U) | (line.last ? std::uint32_t{kLineLast} : 0U) |
                        (line.overfull ? std::uint32_t{kLineOverfull} : 0U);
  const std::uint16_t breaking = head_.style.breaking;
  const bool carriesOn = Has(breaking, epub::kBreakCarriesOn);
  if (blockLines_ == 0) {
    // The block's first line: the space above the block is above it, it is
    // kept with the line before if the block before requests that, and it
    // starts a page if the block requests that or the chapter begins with
    // it. For a block that continues the one before, the line before belongs
    // to the same paragraph: there is no space between the two lines, and
    // the first line is kept with the line before as the paragraph's lines
    // are kept with each other.
    made.gap = carriesOn ? std::uint16_t{0}
                         : static_cast<std::uint16_t>(std::min<std::uint32_t>(
                               std::uint32_t{measures_.spaceBefore} + std::uint32_t{spaceAbove_}, 65535U));
    flags |= std::uint32_t{kLineFirst};
    flags |= (carriesOn ? Has(breaking, epub::kBreakKeepTogether) : keptWithBefore_) ? std::uint32_t{kLineKept} : 0U;
    flags |= block_ == 0 || Has(breaking, epub::kBreakPageBefore) ? std::uint32_t{kLineStarts} : 0U;
    if (beside_ != 0) {
      made.begin = 0;  // The capital's characters are the line's first.
    }
  } else {
    // The block's second line is kept with its first, unless the block
    // continues another, which holds the paragraph's second line. A line
    // beside a drop cap is kept with the one above it.
    flags |= Has(breaking, epub::kBreakKeepTogether) || (blockLines_ == 1 && !carriesOn) || blockLines_ < beside_
                 ? std::uint32_t{kLineKept}
                 : 0U;
  }
  if (blockLines_ < beside_) {
    made.beside = static_cast<std::uint8_t>(beside_ - blockLines_);
  }
  made.flags = static_cast<std::uint8_t>(flags);
  ++blockLines_;
  if (hasHeld_) {
    // Once a line has shown that no more of the block is wanted, the lines
    // after it are of no use to any piece of work, and each piece of work
    // skips them.
    hasHeld_ = false;
    TakeLine(held_);
  }
  if (line.last || blockLines_ < beside_) {
    // This may be the block's last line, which is kept with the one before
    // it and, if it is beside the capital, made higher than the others, so
    // the pager holds it back until it knows. A line that is not marked last
    // is not the block's last, because the setter always marks that line.
    held_ = made;
    hasHeld_ = true;
    return;
  }
  TakeLine(made);
}

// ---- What the pager does with a block's lines ----

PageLine ChapterPager::PageLineOf(const ChapterLine& line, std::uint32_t tag) noexcept {
  return {.height = line.height,
          .gapBefore = line.gap,
          .keepWithPrevious = line.Is(kLineKept),
          .startsPage = line.Is(kLineStarts),
          .tag = tag};
}

void ChapterPager::TakeLine(const ChapterLine& line) noexcept {
  if (inRow_ && job_ != Job::kNone) {
    RowLine(line);
    return;
  }
  switch (job_) {
    case Job::kNone:
      return;
    case Job::kLines:
      sink_->OnChapterLine(line);
      return;
    case Job::kDown:
      if (!seeking_) {
        Offer(line);
      } else if (hasPending_ && line.begin > fillFirst_.into) {
        // The line before this one holds the place: the page begins there.
        seeking_ = false;
        Offer(pending_);
        Offer(line);
      } else {
        pending_ = line;
        hasPending_ = true;
      }
      return;
    case Job::kUpFind:
      if (line.begin >= limit_) {
        stop_ = true;  // The page ends above this line.
        return;
      }
      bottom_.Add(PageLineOf(line, line.begin));
      return;
    case Job::kUpFill:
      if (line.block == fillFirst_.block && line.begin < fillFirst_.into) {
        return;  // Above the page.
      }
      if (line.block == asked_.block && line.begin >= asked_.into) {
        stop_ = true;
        return;
      }
      if (toPass_ != 0) {
        --toPass_;
        return;
      }
      if (count_ == lines_.size()) {
        // Rows above this line had more records than the chooser counted
        // lines, so the pager drops lines from the top of the page.
        MakeRoom(1);
      }
      lines_[count_] = line;
      lines_[count_].top = count_ == 0 ? 0U : y_ + line.gap;
      y_ = lines_[count_].top + line.height;
      ++count_;
      FitUp();
      return;
    case Job::kAboutFind:
      if (!seeking_) {
        holding_.Add(PageLineOf(line, line.begin));
      } else if (hasPending_ && line.begin > asked_.into) {
        stop_ = true;  // The line before this one holds the place.
      } else {
        if (hasPending_) {
          holding_.Add(PageLineOf(pending_, pending_.begin));
        }
        pending_ = line;
        hasPending_ = true;
      }
      return;
  }
}

void ChapterPager::BlockOver(bool whole) noexcept {
  if (inRow_ && job_ != Job::kNone) {
    if (rowTooHigh_) {
      // The pager stopped the block when the row grew too high: it lays out
      // the row in order, from the block that led to it.
      RowInOrder();
      return;
    }
    RowBlockOver();
    return;
  }
  switch (job_) {
    case Job::kNone:
      return;
    case Job::kLines:
      Done();
      return;
    case Job::kDown:
      if (seeking_) {
        // The block's last line holds the place.
        seeking_ = false;
        if (hasPending_) {
          Offer(pending_);
        }
      }
      if (over_ || block_ + 1 >= reader_.Blocks()) {
        FinishDown();
      } else {
        StartBlock(block_ + 1);
      }
      return;
    case Job::kUpFind:
      if (bottom_.EndBlock()) {
        FinishUpFind();
      } else {
        limit_ = 0;
        NextUpBlock();
      }
      return;
    case Job::kUpFill:
      // The page ends in the current block, or with it: where that is the
      // block of the requested place, where the place is the first
      // character of the next block, and where the chapter ends.
      if (!whole || block_ >= asked_.block || block_ + 1 >= reader_.Blocks() ||
          (block_ + 1 == asked_.block && asked_.into == 0)) {
        FinishUpFill();
      } else {
        StartBlock(block_ + 1);
      }
      return;
    case Job::kAboutFind:
      if (seeking_) {
        seeking_ = false;
        if (hasPending_) {
          holding_.Add(PageLineOf(pending_, pending_.begin));
          fillFirst_ = pending_.Place();
        }
      }
      if (holding_.EndBlock() || block_ == 0) {
        FinishAboutFind();
      } else {
        holding_.BeginBlock();
        StartBlock(block_ - 1);
      }
      return;
  }
}

// ---- Down from a line ----

void ChapterPager::BeginFillingDown(ChapterPlace first) noexcept {
  job_ = Job::kDown;
  (void)top_.Begin(pageHeight_);
  fillFirst_ = first;
  count_ = 0;
  over_ = false;
  hasRefused_ = false;
  forced_ = false;
  hasPending_ = false;
  if (first.block >= reader_.Blocks()) {
    FinishDown();
    return;
  }
  seeking_ = true;
  StartBlock(first.block);
}

void ChapterPager::Offer(const ChapterLine& line) noexcept {
  if (over_) {
    return;
  }
  // With no record to store it in, the pager offers the line as one that
  // cannot fit. The page then ends as it would have if it had been full,
  // and lines that are kept together move to the next page together. The
  // chooser rejects a line of that height whatever the page's height,
  // because there is a line of a pixel or more above it.
  const bool forced = count_ == lines_.size();
  PageLine offered = PageLineOf(line, 0);
  // Whether the page would have accepted the line if a record had been free.
  const bool fits =
      !offered.startsPage && top_.Height() + offered.gapBefore + offered.height <= std::uint32_t{pageHeight_};
  if (forced) {
    offered.height = kTallerThanAnyPage;
  }
  if (top_.Add(offered)) {
    lines_[count_] = line;
    lines_[count_].top = top_.Top();
    ++count_;
    return;
  }
  over_ = true;
  forced_ = forced && fits;
  hasRefused_ = true;
  refused_ = line.Place();
  stop_ = true;
}

void ChapterPager::FinishDown() noexcept {
  const std::uint32_t lines = RecordsOf(top_.Lines());
  page_.found = lines != 0;
  page_.filledDown = true;
  page_.cutShort = forced_;
  page_.first = lines != 0 ? lines_[0].Place() : fillFirst_;
  page_.next = lines < count_ ? lines_[lines].Place() : hasRefused_ ? refused_ : End();
  page_.height = top_.Height();
  page_.lines = lines;
  Done();
}

std::uint32_t ChapterPager::RecordsOf(std::uint32_t lines) const noexcept {
  std::uint32_t begun = 0;
  for (std::uint32_t at = 0; at < count_; ++at) {
    if (!lines_[at].Is(kLineSameRow)) {
      if (begun == lines) {
        return at;
      }
      ++begun;
    }
  }
  return count_;
}

// ---- Up to a line ----

void ChapterPager::NextUpBlock() noexcept {
  if (limit_ == 0) {
    // No part of the current block is above the page's end: go to the block
    // above it, whole.
    if (block_ == 0) {
      FinishUpFind();
      return;
    }
    --block_;
    limit_ = kNoLimit;
  }
  if (!given_) {
    given_ = true;
    firstGiven_ = block_;
  }
  bottom_.BeginBlock();
  StartBlock(block_);
}

void ChapterPager::FinishUpFind() noexcept {
  if (!given_ || !bottom_.Found()) {
    // Nothing is above the chapter's first line.
    page_.filledDown = false;
    page_.first = asked_;
    page_.next = asked_;
    Done();
    return;
  }
  const ChapterPlace first{.block = firstGiven_ - bottom_.FirstBlock(), .into = bottom_.FirstTag()};
  if (bottom_.AtPageStart()) {
    // Filling up reached a line that starts a page: the result is that
    // line's page, filled down.
    BeginFillingDown(first);
    return;
  }
  job_ = Job::kUpFill;
  fillFirst_ = first;
  count_ = 0;
  y_ = 0;
  toPass_ = bottom_.Lines() > lines_.size() ? bottom_.Lines() - static_cast<std::uint32_t>(lines_.size()) : 0U;
  forced_ = toPass_ != 0;
  StartBlock(first.block);
}

void ChapterPager::FinishUpFill() noexcept {
  page_.found = count_ != 0;
  page_.filledDown = false;
  page_.cutShort = forced_ || bottom_.CutShort();
  page_.first = count_ != 0 ? lines_[0].Place() : fillFirst_;
  page_.next = pastAsked_ ? afterRow_ : asked_;
  page_.height = y_;
  page_.lines = count_;
  Done();
}

// ---- About a place ----

void ChapterPager::FinishAboutFind() noexcept {
  const ChapterPlace first =
      holding_.Found() ? ChapterPlace{.block = firstGiven_ - holding_.FirstBlock(), .into = holding_.FirstTag()}
                       : fillFirst_;
  BeginFillingDown(first);
}

// ---- Rows of tables ----

ChapterPager::InTable ChapterPager::PlaceInTable(const SegmentBlock& head) noexcept {
  if (!Has(head.style.has, epub::kBlockTable) || head.style.tableDepth == 0) {
    return InTable::kNo;
  }
  return head.style.tableDepth == 1 ? InTable::kOuter : InTable::kDeeper;
}

bool ChapterPager::StartsOf(const SegmentBlock& head, std::uint32_t block, std::uint32_t& row,
                            std::uint32_t& table) noexcept {
  // A cell's row and table begin no further back than the chapter does, and
  // the table begins no later than the row. Neither begins so far back that
  // the record cannot record how far.
  const epub::BlockStyle& style = head.style;
  if (PlaceInTable(head) == InTable::kNo || !Has(style.has, epub::kBlockTableStart) || style.rowStart == 65535 ||
      style.tableStart == 65535 || style.rowStart > style.tableStart || style.tableStart > block) {
    return false;
  }
  row = block - style.rowStart;
  table = block - style.tableStart;
  return true;
}

bool ChapterPager::InRowInHand(const SegmentBlock& head, std::uint32_t block) const noexcept {
  std::uint32_t row = 0;
  std::uint32_t table = 0;
  return StartsOf(head, block, row, table) && row == row_.first;
}

const ChapterPager::Row* ChapterPager::RowAt(std::uint32_t first) const noexcept {
  for (const Row& row : rows_) {
    if (row.known && row.first == first) {
      return &row;
    }
  }
  return nullptr;
}

void ChapterPager::RememberRow(const Row& row) noexcept {
  for (Row& kept : rows_) {
    if (kept.known && kept.first == row.first) {
      kept = row;
      return;
    }
  }
  rows_[rowNext_] = row;
  rowNext_ = (rowNext_ + 1) % rows_.size();
}

namespace {

// How many columns a cell reaches to: its column and those it spans.
std::uint16_t Reach(const epub::BlockStyle& style) noexcept {
  const std::uint32_t span = style.columnSpan == 0 ? 1U : style.columnSpan;
  return static_cast<std::uint16_t>(std::min<std::uint32_t>(std::uint32_t{style.column} + span, 65535U));
}

}  // namespace

bool ChapterPager::EnterRow() noexcept {
  if (inRow_) {
    return false;  // A block of the row being laid out side by side.
  }
  std::uint32_t row = 0;
  std::uint32_t table = 0;
  if (!StartsOf(head_, block_, row, table)) {
    return false;  // In no cell, or in one whose row is not known: laid out as any other block.
  }
  const Row* kept = RowAt(row);
  if (kept != nullptr && !kept->sideBySide) {
    return false;
  }
  // How many columns: as many as when the pager last laid out the row; or as
  // many as the block records for its table's first row; or, in the first
  // row, as many as the pager found its cells to reach before, or finds now.
  std::uint16_t columns = kept != nullptr ? kept->columns : head_.style.tableColumns;
  if (columns == 0 && row == table) {
    columns = FirstRowColumns(table);
  }
  if (columns == 0 && row != table) {
    return false;  // A table whose first row has no cell of its own.
  }
  // Where the pager reached the row by its first block and knows the row's
  // columns, it lays out the row from the held head.
  const bool inHand = row == block_ && columns != 0;
  rowTable_ = table;
  StartRow(row, columns, inHand);
  return !inHand || RowHead();
}

void ChapterPager::StartRow(std::uint32_t first, std::uint16_t columns, bool inHand) noexcept {
  rowsFound_ += RowAt(first) != nullptr ? 0U : 1U;
  rowFrom_ = block_;
  rowSeeking_ = seeking_;
  rowGivenFirst_ = (job_ == Job::kUpFind || job_ == Job::kAboutFind) && block_ == firstGiven_;
  // The pager copies the kept location of the block that led to the row,
  // and what the block before passes to it, in case it must lay out the row
  // in order: laying out the row may push them out of what the pager
  // remembers.
  const Kept* place = PlaceOf(block_);
  hasFromPlace_ = place != nullptr;
  fromPlace_ = place != nullptr ? *place : Kept{};
  const Remembered* before = block_ != 0 ? Recall(block_ - 1) : nullptr;
  hasFromBefore_ = before != nullptr;
  fromBefore_ = before != nullptr ? *before : Remembered{};
  inRow_ = true;
  row_ = Row{.known = true, .sideBySide = true, .first = first, .last = first, .columns = columns};
  rowRecord_ = count_;
  rowLines_ = 0;
  rowHeight_ = 0;
  rowGap_ = 0;
  rowFlags_ = 0;
  rowTooHigh_ = false;
  cellHeight_ = 0;
  if (columns == 0) {
    // The table's first row: the pager reads its heads to find how far its
    // cells reach.
    rowScanning_ = true;
    rowAt_ = first;
    GoTo(first, Feed::kRowHead);
    return;
  }
  rowScanning_ = false;
  if (!inHand) {
    StartBlock(first);
  }
}

bool ChapterPager::RowHead() noexcept {
  if (block_ != row_.first && !InRowInHand(head_, block_)) {
    // The row ended with the block before. A row that ended before the block
    // that led to it is impossible, and the pager lays it out in order.
    row_.last = block_ - 1;
    if (row_.last < rowFrom_) {
      RowInOrder();
    } else {
      headAfterRow_ = true;
      RowOver();
      headAfterRow_ = false;
    }
    return true;
  }
  if (PlaceInTable(head_) == InTable::kDeeper) {
    RowInOrder();  // A table inside a cell.
    return true;
  }
  return false;
}

void ChapterPager::PassRowBlock() noexcept {
  row_.last = rowAt_;
  if (rowAt_ + 1 >= reader_.Blocks()) {
    RowScanned();
    return;
  }
  passing_ = rowAt_;
  ++rowAt_;
  goingTo_ = rowAt_;
  then_ = Feed::kRowHead;
  feed_ = Feed::kPassItems;
}

void ChapterPager::StepRowHead() noexcept {
  ++step_.readerCalls;
  SegmentBlock head;
  const SegmentStatus status = reader_.ReadBlock(head);
  if (status == SegmentStatus::kMore) {
    return;
  }
  if (status != SegmentStatus::kOk) {
    FailRead(status);
    return;
  }
  Keep(head.index, head.offset, head.charactersBefore);
  placed_ = false;
  if (!InRowInHand(head, rowAt_)) {
    row_.last = rowAt_ - 1;
    RowScanned();
    return;
  }
  if (PlaceInTable(head) != InTable::kOuter) {
    RowInOrder();  // A table inside a cell.
    return;
  }
  row_.columns = std::max(row_.columns, Reach(head.style));
  PassRowBlock();
}

std::uint16_t ChapterPager::FirstRowColumns(std::uint32_t table) const noexcept {
  for (const FirstRow& kept : firstRows_) {
    if (kept.first == table) {
      return kept.columns;
    }
  }
  return 0;
}

void ChapterPager::RowScanned() noexcept {
  if (row_.columns != 0) {
    firstRows_[firstRowNext_] = FirstRow{.first = row_.first, .columns = row_.columns};
    firstRowNext_ = (firstRowNext_ + 1) % firstRows_.size();
  }
  if (row_.columns == 0 || row_.last < rowFrom_) {
    RowInOrder();
    return;
  }
  rowScanning_ = false;
  StartBlock(row_.first);
}

void ChapterPager::RowInOrder() noexcept {
  inRow_ = false;
  rowScanning_ = false;
  Row row = row_;
  row.sideBySide = false;
  RememberRow(row);
  ++rowsInOrder_;
  seeking_ = rowSeeking_;
  // Lay out the block as any other block, now that the row is known,
  // starting from where the pager was before.
  if (hasFromPlace_) {
    Keep(fromPlace_.block, fromPlace_.offset, fromPlace_.charactersBefore);
  }
  if (hasFromBefore_) {
    Remember(fromBefore_.block, fromBefore_.keepWithNext, fromBefore_.spaceAfter);
  }
  StartBlock(rowFrom_);
}

const ChapterPager::TableColumns* ChapterPager::ColumnsOf(std::uint32_t table) const noexcept {
  for (const TableColumns& kept : tables_) {
    if (kept.first == table) {
      return &kept;
    }
  }
  return nullptr;
}

void ChapterPager::StepColumns() noexcept {
  ++step_.readerCalls;
  if (reader_.Step()) {
    return;
  }
  if (reader_.Status() != SegmentStatus::kOk) {
    FailRead(reader_.Status());
    return;
  }
  // The pager keeps the entry even where the table has none, so that it does
  // not read the columns page again.
  TableColumns kept{.first = rowTable_};
  const std::span<const epub::SegmentColumn> said = reader_.Columns();
  std::copy(said.begin(), said.end(), kept.columns.begin());
  kept.count = static_cast<std::uint8_t>(said.size());
  tables_[tableNext_] = kept;
  tableNext_ = (tableNext_ + 1) % tables_.size();
  feed_ = Feed::kHeadInHand;
}

bool ChapterPager::ShareColumns() noexcept {
  // The columns share the page's text width, less the gaps between them, and
  // must not be too narrow.
  const std::uint32_t columns = row_.columns;
  const std::uint64_t gaps = std::uint64_t{measures_.columnGap} * (columns - 1U);
  if (gaps >= measures_.pageWidth) {
    return false;
  }
  const std::uint64_t room = measures_.pageWidth - gaps;
  const std::uint64_t narrowest = std::max<std::uint16_t>(measures_.narrowestColumn, 1);
  rowLeft_ = 0;
  rowWidth_ = measures_.pageWidth;
  rowColumnGap_ = measures_.columnGap;
  rowShared_ = false;
  // By what their cells need, where the chapter records it. Each column is
  // at least as wide as its longest word and at most as wide as its longest
  // block, each measured as a character's width times its characters. A word
  // counts as half as wide again, for the capitals and wide letters it may
  // have, which even out over a line. A column past those that the chapter
  // records counts as needing nothing, and what the chapter records for
  // columns past the row's last counts for the last column.
  const TableColumns* known =
      measures_.characterWidth != 0 && columns <= epub::kSegmentTableColumns ? ColumnsOf(rowTable_) : nullptr;
  if (known != nullptr && known->count != 0) {
    std::array<std::uint64_t, epub::kSegmentTableColumns> least{};
    std::array<std::uint64_t, epub::kSegmentTableColumns> most{};
    std::uint64_t allLeast = 0;
    std::uint64_t allMost = 0;
    for (std::size_t i = 0; i < columns; ++i) {
      epub::SegmentColumn said = i < known->count ? known->columns[i] : epub::SegmentColumn{};
      for (std::size_t further = columns; i + 1 == columns && further < known->count; ++further) {
        said.word = std::max(said.word, known->columns[further].word);
        said.line = std::max(said.line, known->columns[further].line);
      }
      least[i] = std::max<std::uint64_t>(narrowest, (std::uint64_t{said.word} * measures_.characterWidth * 3) / 2);
      most[i] = std::max<std::uint64_t>(least[i], std::uint64_t{said.line} * measures_.characterWidth);
      allLeast += least[i];
      allMost += most[i];
    }
    if (allLeast <= room) {
      // Where every column fits at its widest, the pager divides the width
      // left over among the columns in proportion to their widest. Otherwise
      // each column gets its narrowest, and the pager divides the width left
      // over in proportion to how much more each column's widest is.
      const bool atMost = allMost <= room;
      const std::uint64_t over = room - (atMost ? allMost : allLeast);
      const std::uint64_t shares = atMost ? allMost : allMost - allLeast;
      std::uint64_t edge = 0;
      for (std::size_t i = 0; i < columns; ++i) {
        const std::uint64_t share = atMost ? most[i] : most[i] - least[i];
        const std::uint64_t width = (atMost ? most[i] : least[i]) + (over * share / shares);
        rowEdges_[i] = static_cast<std::uint32_t>(edge);
        edge += width + measures_.columnGap;
      }
      rowEdges_[columns] = static_cast<std::uint32_t>(edge);
      rowShared_ = true;
      return true;
    }
  }
  // Evenly.
  const std::uint64_t column = room / columns;
  if (column < narrowest) {
    return false;
  }
  rowColumn_ = static_cast<std::uint16_t>(column);
  return true;
}

bool ChapterPager::MeasureCell() noexcept {
  const epub::BlockStyle& style = head_.style;
  if (block_ == row_.first) {
    if (!ShareColumns()) {
      return false;
    }
    rowFromRight_ = style.direction != 0;
  }
  // A cell further over than the last column goes in the last column.
  const std::uint32_t columns = row_.columns;
  const std::uint32_t column = std::min<std::uint32_t>(style.column, columns - 1U);
  cellFirst_ = block_ == row_.first || column != cellColumn_;
  if (cellFirst_) {
    cellColumn_ = static_cast<std::uint16_t>(column);
    cellHeight_ = 0;
  }
  const std::uint32_t span = std::min<std::uint32_t>(style.columnSpan == 0 ? 1U : style.columnSpan, columns - column);
  const std::uint32_t cell = rowShared_ ? rowEdges_[column + span] - rowEdges_[column] - rowColumnGap_
                                        : (span * rowColumn_) + ((span - 1) * rowColumnGap_);
  const std::uint32_t from = rowShared_ ? rowEdges_[column] : column * (std::uint32_t{rowColumn_} + rowColumnGap_);
  const std::uint32_t cellLeft = rowFromRight_ ? rowLeft_ + rowWidth_ - from - cell : rowLeft_ + from;
  // The pager places the block's own margins, including its cell's padding,
  // inside its cell, unless they leave it no room. The block's first line
  // stays as much narrower than the rest as it was.
  const std::uint32_t margins =
      measures_.pageWidth > measures_.restWidth ? std::uint32_t{measures_.pageWidth} - measures_.restWidth : 0U;
  const bool inside = margins < cell;
  const std::uint32_t room = inside ? cell - margins : cell;
  cellLeft_ = static_cast<std::uint16_t>(cellLeft + (inside ? std::min<std::uint32_t>(measures_.left, margins) : 0U));
  cellRoom_ = static_cast<std::uint16_t>(room);
  const std::uint32_t indent =
      measures_.firstWidth < measures_.restWidth ? measures_.restWidth - measures_.firstWidth : 0U;
  measures_.restWidth = cellRoom_;
  measures_.firstWidth = static_cast<std::uint16_t>(indent < room ? room - indent : room);
  return true;
}

void ChapterPager::RowLine(ChapterLine line) noexcept {
  if (rowTooHigh_) {
    return;  // The row will be laid out in order, which lays out this line again.
  }
  line.left = cellLeft_;
  line.room = cellRoom_;
  // Down its cell: the space between a block of the cell and the block
  // before it, and no space above the cell's first block.
  const std::uint32_t above = line.Is(kLineFirst) && !cellFirst_ ? line.gap : 0U;
  line.top = cellHeight_ + above;
  if (rowLines_ == 0) {
    rowGap_ = line.gap;
    rowFlags_ =
        static_cast<std::uint8_t>(std::uint32_t{line.flags} & (std::uint32_t{kLineKept} | std::uint32_t{kLineStarts}));
  } else {
    line.flags = static_cast<std::uint8_t>(
        (std::uint32_t{line.flags} & ~(std::uint32_t{kLineKept} | std::uint32_t{kLineStarts})) |
        std::uint32_t{kLineSameRow});
  }
  cellHeight_ = line.top + line.height;
  rowHeight_ = std::max(rowHeight_, cellHeight_);
  // The row's first record is no further than the end of the records.
  if (rowLines_ < lines_.size() - rowRecord_) {
    lines_[rowRecord_ + rowLines_] = line;
  }
  ++rowLines_;
  if (RowTooHigh()) {
    // The row's height and its lines only grow as the pager lays out more of
    // it, so the row is laid out in order whatever the rest of it holds. The
    // pager stops the block here rather than laying out the rest of the row
    // side by side, and BlockOver() lays out the row in order.
    rowTooHigh_ = true;
    stop_ = true;
  }
}

bool ChapterPager::RowTooHigh() const noexcept { return rowHeight_ > pageHeight_ || rowLines_ > lines_.size(); }

void ChapterPager::RowBlockOver() noexcept {
  if (block_ + 1 < reader_.Blocks()) {
    StartBlock(block_ + 1);  // A block of the row, or the block after the row, as its head will show.
    return;
  }
  row_.last = block_;
  RowOver();
}

ChapterLine ChapterPager::RowAsLine() const noexcept {
  ChapterLine line;
  line.block = row_.first;
  line.height = static_cast<std::uint16_t>(std::clamp<std::uint32_t>(rowHeight_, 1, 65535));
  line.gap = rowGap_;
  line.flags = rowFlags_;
  return line;
}

void ChapterPager::GoOnAfterRow() noexcept {
  // The pager read the head of the block after the row to find where the
  // row ends. Where it remembers what the row's last block passes to that
  // block, it begins the block from the held head without reading it again.
  const std::uint32_t next = row_.last + 1;
  const Remembered* before = Recall(row_.last);
  if (!headAfterRow_ || head_.index != next || before == nullptr) {
    StartBlock(next);
    return;
  }
  headAfterRow_ = false;
  const bool keptWithBefore = before->keepWithNext;
  const std::uint16_t spaceAbove = before->spaceAfter;
  ResetBlock(next);
  keptWithBefore_ = keptWithBefore;
  spaceAbove_ = spaceAbove;
  feed_ = Feed::kHeadInHand;
}

void ChapterPager::RowOver() noexcept {
  if (RowTooHigh()) {
    // Higher than the page, or more lines than a page has records for: the
    // pager lays out the row in order, from the block that led to it.
    // RowLine() finds this first, at the line that makes the row too high.
    RowInOrder();
    return;
  }
  inRow_ = false;
  RememberRow(row_);
  ++rowsSideBySide_;
  const ChapterLine line = RowAsLine();
  const bool stored = std::uint64_t{rowRecord_} + rowLines_ <= lines_.size();
  switch (job_) {
    case Job::kNone:
      return;
    case Job::kLines:
      for (std::uint32_t at = 0; at < rowLines_; ++at) {
        if (lines_[at].block == rowFrom_) {
          sink_->OnChapterLine(lines_[at]);
        }
      }
      Done();
      return;
    case Job::kDown: {
      seeking_ = false;
      if (!over_) {
        // The pager offers the whole row at once, as it offers a line. It
        // offers a row that cannot be stored because the records ran out as
        // one that cannot fit.
        PageLine offered = PageLineOf(line, 0);
        const bool fits =
            !offered.startsPage && top_.Height() + offered.gapBefore + offered.height <= std::uint32_t{pageHeight_};
        if (!stored) {
          offered.height = kTallerThanAnyPage;
        }
        if (top_.Add(offered)) {
          for (std::uint32_t at = 0; at < rowLines_; ++at) {
            lines_[count_ + at].top += top_.Top();
          }
          count_ += rowLines_;
        } else {
          over_ = true;
          forced_ = !stored && fits;
          hasRefused_ = true;
          refused_ = line.Place();
        }
      }
      block_ = row_.last;
      if (over_ || block_ + 1 >= reader_.Blocks()) {
        FinishDown();
      } else {
        GoOnAfterRow();
      }
      return;
    }
    case Job::kUpFill: {
      if (toPass_ != 0) {
        --toPass_;
      } else if (!stored) {
        // The chooser counted the row as one line, but the row has a record
        // for each line of each cell. The pager drops lines from the top of
        // the page, one line (as pages are chosen) at a time, until there is
        // room for the row, and lays out the row again. The row has no more
        // lines than there are records, or the pager would lay it out in order.
        MakeRoom(rowLines_);
        block_ = row_.first;
        StartRow(row_.first, row_.columns, false);
        return;
      } else {
        const std::uint32_t top = count_ == 0 ? 0U : y_ + line.gap;
        for (std::uint32_t at = 0; at < rowLines_; ++at) {
          lines_[count_ + at].top += top;
        }
        count_ += rowLines_;
        y_ = top + line.height;
        FitUp();
      }
      if (asked_.block >= row_.first && asked_.block <= row_.last && (asked_.block != row_.first || asked_.into != 0)) {
        // The row holds the requested place, and is all on this page.
        pastAsked_ = true;
        afterRow_ = {.block = row_.last + 1, .into = 0};
      }
      block_ = row_.last;
      if (block_ >= asked_.block || block_ + 1 >= reader_.Blocks() ||
          (block_ + 1 == asked_.block && asked_.into == 0)) {
        FinishUpFill();
      } else {
        GoOnAfterRow();
      }
      return;
    }
    case Job::kUpFind:
    case Job::kAboutFind:
      // The chooser counts the blocks passed to it. The pager passes the
      // row's blocks after its first, from the block that led to the row,
      // with no line, and then the row's first block with the row's line. If
      // the row is the first block passed, the pager passes it as the first.
      if (rowGivenFirst_) {
        firstGiven_ = row_.first;
        toGive_ = 0;
      } else {
        toGive_ = rowFrom_ - row_.first;
      }
      if (toGive_ == 0) {
        GiveRow();
      } else {
        feed_ = Feed::kRowGive;
      }
      return;
  }
}

void ChapterPager::MakeRoom(std::uint32_t wanted) noexcept {
  // Dropping a line drops every record of its row.
  std::uint32_t first = 0;
  while (first < count_ && std::uint64_t{count_ - first} + wanted > lines_.size()) {
    ++first;
    while (first < count_ && lines_[first].Is(kLineSameRow)) {
      ++first;
    }
  }
  DropTop(first);
}

void ChapterPager::FitUp() noexcept {
  // The chooser counted lines that fit the page, from blocks that the first
  // pass reached through the index. This pass reads the blocks in sequence.
  // In a damaged chapter whose index holds a wrong offset for a block, this
  // pass reads different bytes, and its lines can exceed the page's height.
  if (count_ == 0) {
    return;  // The page has no record yet: a row added none.
  }
  std::uint32_t first = 0;
  while (y_ - lines_[first].top > pageHeight_) {
    std::uint32_t next = first + 1;
    while (next < count_ && lines_[next].Is(kLineSameRow)) {
      ++next;
    }
    if (next == count_) {
      break;  // One line remains. A line taller than the page gets a page to itself.
    }
    first = next;
  }
  if (first != 0) {
    DropTop(first);
  }
}

void ChapterPager::DropTop(std::uint32_t records) noexcept {
  if (records != 0) {
    for (std::uint32_t at = records; at < count_; ++at) {
      lines_[at - records] = lines_[at];
    }
    count_ -= records;
    forced_ = true;
  }
  // The page begins with what is now the first line.
  const std::uint32_t base = count_ != 0 ? lines_[0].top : y_;
  for (std::uint32_t at = 0; at < count_; ++at) {
    lines_[at].top -= base;
  }
  y_ -= base;
}

void ChapterPager::StepRowGive() noexcept {
  const bool found = job_ == Job::kUpFind ? bottom_.EndBlock() : holding_.EndBlock();
  if (found) {
    if (job_ == Job::kUpFind) {
      FinishUpFind();
    } else {
      FinishAboutFind();
    }
    return;
  }
  if (job_ == Job::kUpFind) {
    bottom_.BeginBlock();
  } else {
    holding_.BeginBlock();
  }
  --toGive_;
  if (toGive_ == 0) {
    GiveRow();
  }
}

void ChapterPager::GiveRow() noexcept {
  const ChapterLine line = RowAsLine();
  block_ = row_.first;
  if (job_ == Job::kUpFind) {
    bottom_.Add(PageLineOf(line, 0));
    if (bottom_.EndBlock()) {
      FinishUpFind();
    } else {
      limit_ = 0;
      NextUpBlock();
    }
    return;
  }
  if (rowSeeking_) {
    seeking_ = false;  // The row holds the place the chapter is entered at.
  }
  holding_.Add(PageLineOf(line, 0));
  if (holding_.EndBlock() || block_ == 0) {
    FinishAboutFind();
  } else {
    holding_.BeginBlock();
    StartBlock(block_ - 1);
  }
}

}  // namespace bn::layout
