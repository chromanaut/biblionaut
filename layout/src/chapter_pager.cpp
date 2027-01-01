#include "layout/chapter_pager.h"

#include <algorithm>
#include <expected>
#include <optional>
#include <utility>

#include "core/flags.h"

namespace bn::layout {

namespace {

using core::Has;
using epub::ItemKind;
using epub::SegmentBlock;
using epub::SegmentItem;
using epub::SegmentStatus;

// The value of `limit_` if all lines of a block are above the page's end.
constexpr std::uint32_t kNoLimit = 0xFFFFFFFFU;
// The height with which the pager offers a line when no record is free. It does
// not fit on any page that already has a line.
constexpr std::uint16_t kTallerThanAnyPage = 65535;

// Many books mark a title only by keeping it with the next block.
constexpr bool IsHeading(const epub::SegmentBlock& head) noexcept {
  return head.kind == std::to_underlying(epub::SegmentBlockKind::kHeading) ||
         Has(head.style.breaking, epub::kBreakKeepWithNext);
}

constexpr std::uint16_t AtLeastOne(std::uint16_t height) noexcept { return height == 0 ? std::uint16_t{1} : height; }

}  // namespace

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
    : reader_(reader),
      setter_(setter),
      measure_(measure),
      setting_(setting),
      lines_(lines),
      bottom_(entries),
      cursor_(reader, &known_) {}

// ---- Beginning and ending a piece of work ----

PagerStatus ChapterPager::Begin(Job job, std::uint16_t pageHeight) noexcept {
  if (job_ != Job::kNone || !reader_.IsOpen()) {
    return PagerStatus::kMisused;  // The work under way continues unchanged.
  }
  page_ = ChapterPage{};
  step_ = StepWork{};
  feed_ = Feed::kIdle;
  cursor_.Lost();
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
  rowGoesInOrder_ = false;
  rowSeeking_ = false;
  pastAsked_ = false;
  continues_ = false;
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
  cursor_.Lost();
  inRow_ = false;
  return status_;
}

void ChapterPager::FailRead(SegmentStatus status) noexcept {
  readerStatus_ = status;
  Fail(PagerStatus::kReadFailed);
}

void ChapterPager::GiveUp() noexcept {
  if (job_ != Job::kNone) {
    // The segment reader may be looking up a block, and would reject the next
    // request.
    reader_.GiveUp();
    Fail(PagerStatus::kGivenUp);
  }
}

void ChapterPager::Done() noexcept {
  status_ = PagerStatus::kOk;
  job_ = Job::kNone;
  feed_ = Feed::kIdle;
}

void ChapterPager::Forget() noexcept {
  continues_ = false;
  known_.Forget();
  cursor_.Lost();
  pictures_ = {};
  pictureNext_ = 0;
  rows_ = {};
  rowNext_ = 0;
  firstRows_ = {};
  firstRowNext_ = 0;
  tables_ = {};
  tableNext_ = 0;
}

PagerStatus ChapterPager::BeginDown(ChapterPlace first, std::uint16_t pageHeight) noexcept {
  if (CanContinue(first, pageHeight)) {
    ContinueDown();
    return status_;
  }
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

void ChapterPager::StartBlock(std::uint32_t block) noexcept {
  ResetBlock(block);
  if (block == 0) {
    GoTo(block, Feed::kHead);
    return;
  }
  if (const Remembered* before = known_.Recall(block - 1); before != nullptr) {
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
  pictureBlock_ = false;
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
  blockGiven_ = 0;
  lones_ = 0;
  lonesLined_ = 0;
  givingLone_ = false;
  endAfterLone_ = false;
}

void ChapterPager::GoTo(std::uint32_t block, Feed then) noexcept {
  then_ = then;
  Went(cursor_.GoTo(block));
}

void ChapterPager::Went(BlockCursor::Going going) noexcept {
  switch (going) {
    case BlockCursor::Going::kThere:
      feed_ = then_;
      return;
    case BlockCursor::Going::kOnTheWay:
      feed_ = Feed::kGoing;
      return;
    case BlockCursor::Going::kFailed:
      FailRead(cursor_.Failure());
      return;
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
  cursor_.HeadRead(head);
  BlockMeasures measures;
  setting_.MeasureBlock(head, measures);
  keptWithBefore_ = Has(head.style.breaking, epub::kBreakKeepWithNext);
  spaceAbove_ = measures.spaceAfter;
  known_.Remember(block_ - 1, keptWithBefore_, spaceAbove_);
  ++headsRead_;
  if (block_ >= reader_.IndexedBlocks()) {
    // The index does not list this block, so the pager reads the rest of the
    // previous block.
    cursor_.PassRestOf(block_ - 1);
    then_ = Feed::kHead;
    feed_ = Feed::kGoing;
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
  cursor_.HeadRead(head_);
  if (inRow_ ? RowHead() : EnterRow()) {
    return;
  }
  measures_ = BlockMeasures{};
  setting_.MeasureBlock(head_, measures_);
  if (inRow_ && block_ == row_.first && measures_.characterWidth != 0 && reader_.Tables() != 0 &&
      ColumnsOf(rowTable_) == nullptr) {
    // The widths of the columns need the table's columns page. StepColumns()
    // continues with this head.
    if (const SegmentStatus status = reader_.BeginReadColumns(rowTable_); status != SegmentStatus::kOk) {
      FailRead(status);
      return;
    }
    feed_ = Feed::kColumns;
    return;
  }
  known_.Remember(block_, Has(head_.style.breaking, epub::kBreakKeepWithNext), measures_.spaceAfter);
  lineHeight_ = AtLeastOne(measures_.lineHeight);
  // A drop cap changes the widths of the block's first lines, so the pager
  // begins the setter only once it has the whole drop cap. A row laid out side
  // by side has no drop caps.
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
  feed_ = !inRow_ && setting_.WantsParagraph(head_) ? Feed::kFirstItem : Feed::kItems;
}

bool ChapterPager::BeginSetter(TextMeasure* paragraph) noexcept {
  // The first line beside a drop cap has no indent, because the drop cap is
  // where the line would begin.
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
      .hyphenCosts = measures_.hyphenCosts,
      .keepsIndent = Has(head_.style.breaking, epub::kBreakSpaceAsWritten)};
  if (const ParagraphStatus begun = setter_.Begin(settings, paragraph ? *paragraph : measure_, *this);
      begun != ParagraphStatus::kOk) {
    setterStatus_ = begun;
    Fail(PagerStatus::kSetFailed);
    return false;
  }
  return true;
}

bool ChapterPager::ReadPictureSize(epub::SegmentPicture& sized, bool& found) noexcept {
  found = false;
  if (pictureNumber_ == epub::kSegmentNoPicture) {
    return true;
  }
  for (const PictureEntry& entry : pictures_) {
    if (entry.file.number == pictureNumber_) {
      sized = entry.file;
      found = entry.found;
      return true;
    }
  }
  ++step_.readerCalls;
  const std::expected<std::optional<epub::SegmentPicture>, SegmentStatus> read = reader_.ReadPicture(pictureNumber_);
  if (!read) {
    FailRead(read.error());
    return false;
  }
  if (const std::optional<epub::SegmentPicture>& picture = *read) {
    sized = *picture;
    found = true;
  }
  // The document can declare another size at each use of a picture, so only the
  // chapter's record of the file is stored.
  PictureEntry& entry = pictures_[pictureNext_];
  entry.file = sized;
  entry.file.number = pictureNumber_;
  entry.found = found;
  pictureNext_ = static_cast<std::uint8_t>((pictureNext_ + 1U) % pictures_.size());
  return true;
}

bool ChapterPager::SettleCapital(const Capital& capital) noexcept {
  capital_.End();
  // A picture counts as one byte.
  const std::size_t bytes = capital.picture ? 1 : capital.letters.size();
  if (bytes != 0) {
    DroppedMeasures dropped;
    setting_.MeasureDropped(head_, capital, dropped);
    if (dropped.lines != 0 && dropped.width < measures_.restWidth) {
      beside_ = static_cast<std::uint8_t>(std::min<std::size_t>(dropped.lines, kMostBeside));
      droppedWidth_ = dropped.width;
      droppedBytes_ = static_cast<std::uint32_t>(bytes);
      ++capitalsDropped_;
    } else {
      capitalText_ = capital.letters;  // Laid out as text.
    }
  }
  return BeginSetter();
}

void ChapterPager::StepItems() noexcept {
  ++step_.readerCalls;
  SegmentItem item;
  const bool first = feed_ == Feed::kFirstItem;
  feed_ = Feed::kItems;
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
          break;  // The next item may have more of the drop cap.
        }
        if (!SettleCapital(capital_.Letters())) {
          return;
        }
      }
      if (!text_.empty()) {
        measure_.Prefetch(text_, style_);
        const bool candidate = source_ != nullptr && !somethingSeen_ && !inRow_ &&
                               head_.kind == std::to_underlying(epub::SegmentBlockKind::kParagraph) &&
                               !Has(head_.style.breaking, epub::kBreakCarriesOn);
        somethingSeen_ = true;
        if (first) {
          feed_ = Feed::kFace;
        } else {
          feed_ = candidate ? Feed::kParagraph : Feed::kText;
        }
        if (endAfterLone_) {
          // The picture's line ends before the first byte that is not a space.
          // If that byte is a line feed, it ends the line itself.
          const std::size_t word = text_.find_first_not_of(" \t\r");
          if (word != std::string_view::npos) {
            endAfterLone_ = false;
            if (text_[word] != '\n') {
              afterLone_ = Feed::kText;
              feed_ = Feed::kLoneAfter;
            }
          }
        }
      }
      break;
    case ItemKind::kStyle: {
      // A change of style ends a drop cap that has begun.
      if (capital_.Gathering() && capital_.Started() && !SettleCapital(capital_.Letters())) {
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
      if (capital_.TakesPicture() ||
          (head_.kind == std::to_underlying(epub::SegmentBlockKind::kPicture) && !somethingSeen_)) {
        // The picture may be the drop cap, or may set the height of the block's
        // lines.
        pictureNumber_ = item.picture;
        pictureWidth_ = item.width;
        pictureHeight_ = item.height;
        feed_ = Feed::kPictureSize;
        break;
      }
      if (capital_.Gathering() && !SettleCapital(capital_.Letters())) {
        return;
      }
      somethingSeen_ = true;
      // The size decides whether the picture gets a separate line.
      pictureNumber_ = item.picture;
      pictureWidth_ = item.width;
      pictureHeight_ = item.height;
      feed_ = Feed::kPictureSize;
      break;
    case ItemKind::kEnd:
      if (capital_.Gathering() && !SettleCapital(capital_.Letters())) {
        return;
      }
      endAfterLone_ = false;
      cursor_.Ended(block_);
      carriedOn_ = item.carriedOn;
      feed_ = Feed::kFinish;
      break;
    case ItemKind::kLinkStart:
    case ItemKind::kLinkEnd:
      break;  // Links do not affect the lines.
  }
  if (!capitalText_.empty() && feed_ != Feed::kCapital) {
    // The characters of a drop cap laid out as text come before the text of
    // this item.
    afterCapital_ = feed_;
    feed_ = Feed::kCapital;
  }
}

void ChapterPager::GiveSetter(std::string_view& text, std::uint16_t style) noexcept {
  ++step_.setterCalls;
  const std::size_t taken = setter_.AddText(text, style);
  charactersSet_ += taken;
  blockGiven_ += static_cast<std::uint32_t>(taken);
  text.remove_prefix(taken);
}

void ChapterPager::GivePicture(std::uint16_t loneHeight, std::uint16_t style) noexcept {
  picture_ = std::string_view(&kPictureByte, 1);
  pictureStyle_ = style;
  if (loneHeight != 0) {
    lone_[lones_] = {.at = blockGiven_, .height = loneHeight};
    ++lones_;
    givingLone_ = true;
    endAfterLone_ = false;
    feed_ = setter_.AtLineStart() ? Feed::kPictureByte : Feed::kLoneBefore;
    return;
  }
  givingLone_ = false;
  feed_ = Feed::kPictureByte;
  if (endAfterLone_) {
    endAfterLone_ = false;
    afterLone_ = Feed::kPictureByte;
    feed_ = Feed::kLoneAfter;
  }
}

void ChapterPager::GiveSizedPicture(DeclaredPicture picture, bool block) noexcept {
  if (inRow_ && columnAssumed_ && block_ == row_.first && picture.firstLine && job_ != Job::kNone) {
    CountColumns();
    return;
  }
  picture.cellRoom = inRow_ ? cellRoom_ : 0;
  const PictureMeasures measured = setting_.MeasurePicture(head_, picture);
  if (inRow_ && measured.widerThanCell && job_ != Job::kNone) {
    row_.startsWithWidePicture = block_ == row_.first && picture.firstLine;
    RowInOrder();
    return;
  }
  const std::uint16_t height = AtLeastOne(measured.height);
  if (block) {
    pictureBlock_ = true;
    lineHeight_ = height;
  }
  GivePicture(block ? 0 : height, style_);
}

void ChapterPager::GiveInline(DeclaredPicture picture) noexcept {
  picture.cellRoom = inRow_ ? cellRoom_ : 0;
  if (beside_ != 0) {
    picture.besideRoom = firstWidths_[0];
  }
  const InlinePicture measured = setting_.MeasureInline(head_, picture, style_);
  GivePicture(0, measured.drawn ? measured.style : style_);
}

void ChapterPager::FeedStep() noexcept {
  switch (feed_) {
    case Feed::kIdle:
      Fail(PagerStatus::kMisused);
      return;
    case Feed::kGoing:
      ++step_.readerCalls;
      Went(cursor_.Step());
      return;
    case Feed::kBeforeHead:
      StepBeforeHead();
      return;
    case Feed::kHead:
      StepHead();
      return;
    case Feed::kFirstItem:
    case Feed::kItems:
      StepItems();
      return;
    case Feed::kPictureSize: {
      epub::SegmentPicture sized;
      bool found = false;
      if (!ReadPictureSize(sized, found)) {
        return;
      }
      DeclaredPicture picture{.width = pictureWidth_, .height = pictureHeight_, .file = found ? &sized : nullptr};
      if (!somethingSeen_) {
        // The block's first picture, before any text.
        somethingSeen_ = true;
        if (capital_.TakesPicture()) {
          if (!SettleCapital({.picture = picture})) {
            return;
          }
          if (beside_ != 0) {
            feed_ = Feed::kItems;
            return;
          }
        }
        // The picture is not a drop cap. It sets the height of the lines in a
        // picture block, and is an inline picture in any other block.
        if (head_.kind == std::to_underlying(epub::SegmentBlockKind::kPicture)) {
          GiveSizedPicture(picture, true);
          return;
        }
      }
      const bool alone = beside_ == 0 && lones_ < kMostLonePictures && PictureStandsAlone(BookPictureSize(picture));
      if (alone) {
        picture.firstLine = setter_.AtParagraphStart();
        GiveSizedPicture(picture, false);
      } else {
        GiveInline(picture);
      }
      return;
    }
    case Feed::kCapital:
      GiveSetter(capitalText_, capitalStyle_);
      if (capitalText_.empty()) {
        feed_ = afterCapital_;
      }
      break;
    case Feed::kFace:
    case Feed::kParagraph: {
      // The setter has received no text yet, so it can begin again with another
      // face. Begin() keeps the hyphenator.
      ++step_.readerCalls;
      bool ends = false;
      const auto status = reader_.GatherText(text_, ends);
      if (status == SegmentStatus::kMore) {
        return;
      }
      if (status != SegmentStatus::kOk) {
        FailRead(status);
        return;
      }
      if (ends && feed_ == Feed::kFace && setting_.MeasureParagraph(head_, text_, style_, measures_)) {
        lineHeight_ = AtLeastOne(measures_.lineHeight);
        if (!BeginSetter()) {
          return;
        }
      } else if (ends && source_) {
        if (auto* paragraph = source_->Prepare(text_, style_); paragraph && !BeginSetter(paragraph)) {
          return;
        }
      }
      feed_ = Feed::kText;
      return;
    }
    case Feed::kText:
      GiveSetter(text_, style_);
      if (text_.empty()) {
        feed_ = Feed::kItems;
      }
      break;
    case Feed::kPictureByte:
      GiveSetter(picture_, pictureStyle_);
      if (picture_.empty()) {
        feed_ = Feed::kItems;
        endAfterLone_ = givingLone_;
        givingLone_ = false;
      }
      break;
    case Feed::kLoneBefore:
      ++step_.setterCalls;
      if (setter_.EndLine()) {
        feed_ = Feed::kPictureByte;
      }
      break;
    case Feed::kLoneAfter:
      ++step_.setterCalls;
      if (setter_.EndLine()) {
        feed_ = afterLone_;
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
      if (setter_.Finish(carriedOn_)) {
        if (blockLines_ == 0 && !stop_) {
          // A rule, or a block of only spaces, becomes one empty line.
          OnLine(TextLine{.last = !carriedOn_});
        }
        if (hasHeld_ && !stop_) {
          // The held line is the block's last. In a heading, and in a block
          // with a large picture, the paragraph's last line is kept with the
          // previous line. If this block continues the previous block, the
          // previous line can be in that block. If the next block continues
          // this block, the held line does not end the paragraph.
          hasHeld_ = false;
          if ((IsHeading(head_) || lones_ != 0) &&
              (blockLines_ > 1 || Has(head_.style.breaking, epub::kBreakCarriesOn)) && !carriedOn_) {
            held_.flags = static_cast<std::uint8_t>(std::uint32_t{held_.flags} | std::uint32_t{kLineKept});
          }
          if (blockLines_ < beside_) {
            // The next block must begin below the drop cap.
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
  } else if (over_) {
    // The page is full, and the next page can continue in the same block.
    blockEnded_ = false;
    nextFeed_ = feed_;
    FinishDown();
  }
}

void ChapterPager::OnLine(const TextLine& line) noexcept {
  ++step_.lines;
  if (stop_) {
    return;
  }
  if (line.cut && inRow_ && cellNarrows_ && job_ != Job::kNone) {
    // The cell is too narrow for a word or a number. BlockOver() lays out the
    // row in order, where the block's lines are wider.
    rowGoesInOrder_ = true;
    stop_ = true;
    return;
  }
  ChapterLine made;
  made.block = block_;
  made.begin = line.begin + droppedBytes_;
  made.end = static_cast<std::uint16_t>(line.end + droppedBytes_);
  made.indent = line.indent;
  made.width = line.width;
  made.height = lineHeight_;
  made.spaces = line.spaces;
  // A line that holds only the byte of a large picture is as high as the
  // picture.
  while (lonesLined_ < lones_ && lone_[lonesLined_].at < line.begin) {
    ++lonesLined_;
  }
  const bool lone = lonesLined_ < lones_ && lone_[lonesLined_].at == line.begin && line.end == line.begin + 1;
  if (lone) {
    made.height = lone_[lonesLined_].height;
    ++lonesLined_;
  }
  std::uint32_t flags = (line.hyphen ? std::uint32_t{kLineHyphen} : 0U) | (line.last ? std::uint32_t{kLineLast} : 0U) |
                        (line.overfull ? std::uint32_t{kLineOverfull} : 0U) | (lone ? std::uint32_t{kLinePicture} : 0U);
  const std::uint16_t breaking = head_.style.breaking;
  const bool carriesOn = Has(breaking, epub::kBreakCarriesOn);
  if (blockLines_ == 0) {
    // If this block continues the previous block, the previous line is in the
    // same paragraph. There is then no space between the two lines, and they
    // are kept together only if the paragraph keeps all its lines together.
    made.gap = carriesOn ? std::uint16_t{0}
                         : static_cast<std::uint16_t>(std::min<std::uint32_t>(
                               std::uint32_t{measures_.spaceBefore} + std::uint32_t{spaceAbove_}, 65535U));
    flags |= std::uint32_t{kLineFirst};
    const bool kept = carriesOn ? Has(breaking, epub::kBreakKeepTogether)
                                : keptWithBefore_ || Has(breaking, epub::kBreakKeepWithPrevious);
    flags |= kept ? std::uint32_t{kLineKept} : 0U;
    // In a row laid out in order, a picture that begins a later block is kept
    // with the previous line, which may be its caption in the previous cell. In
    // a row laid out side by side, RowLine() clears the flag.
    std::uint32_t row = 0;
    std::uint32_t table = 0;
    if ((lone || pictureBlock_) && StartsOf(head_, block_, row, table) && row != block_) {
      flags |= std::uint32_t{kLineKept};
    }
    flags |= block_ == 0 || Has(breaking, epub::kBreakPageBefore) ? std::uint32_t{kLineStarts} : 0U;
    if (beside_ != 0) {
      made.begin = 0;  // The line includes the drop cap's characters.
    }
  } else {
    // docs/chapter-pager.md (Lines kept together) explains these rules. The
    // second line of a block that continues another block is not the second
    // line of its paragraph. A picture that is the second line may have its
    // caption above it.
    const bool caption = !lone && hasHeld_ && held_.Is(kLinePicture);
    const bool second = blockLines_ == 1 && !carriesOn &&
                        (lone || keptWithBefore_ || Has(breaking, epub::kBreakKeepWithPrevious) || IsHeading(head_));
    flags |= Has(breaking, epub::kBreakKeepTogether) || second || blockLines_ < beside_ || caption
                 ? std::uint32_t{kLineKept}
                 : 0U;
  }
  if (blockLines_ < beside_) {
    made.beside = static_cast<std::uint8_t>(beside_ - blockLines_);
  }
  made.flags = static_cast<std::uint8_t>(flags);
  ++blockLines_;
  if (hasHeld_) {
    hasHeld_ = false;
    TakeLine(held_);
  }
  if (line.last || blockLines_ < beside_) {
    // This may be the block's last line, whose flags and height can still
    // change. The setter marks the last line of every paragraph, and also each
    // line that ends at a forced break.
    held_ = made;
    hasHeld_ = true;
    return;
  }
  TakeLine(made);
}

// ---- The lines of a block ----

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
        // The previous line holds the place, so the page begins with it.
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
        // The chooser counted each row above this line as one line, but a row
        // has several records.
        MakeRoom(1);
      }
      lines_[count_] = line;
      lines_[count_].top = 0;
      PlaceUp(1, line);
      return;
    case Job::kAboutFind:
      if (!seeking_) {
        holding_.Add(PageLineOf(line, line.begin));
      } else if (hasPending_ && line.begin > asked_.into) {
        stop_ = true;  // The previous line holds the place.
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
    if (rowGoesInOrder_) {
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
      blockEnded_ = true;
      if (over_ || block_ + 1 >= reader_.Blocks()) {
        FinishDown();
      } else {
        StartBlock(block_ + 1);
      }
      return;
    case Job::kUpFind:
      EndUpFindBlock();
      return;
    case Job::kUpFill:
      if (!whole || UpFillEndsAt(block_)) {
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
      EndAboutFindBlock();
      return;
  }
}

// ---- Down from a line ----

void ChapterPager::ClearPageDown(ChapterPlace first) noexcept {
  job_ = Job::kDown;
  (void)top_.Begin(pageHeight_);
  fillFirst_ = first;
  count_ = 0;
  below_ = 0;
  lostBelow_ = false;
  over_ = false;
  hasRefused_ = false;
  forced_ = false;
  hasPending_ = false;
}

void ChapterPager::BeginFillingDown(ChapterPlace first) noexcept {
  ClearPageDown(first);
  if (first.block >= reader_.Blocks()) {
    FinishDown();
    return;
  }
  seeking_ = true;
  StartBlock(first.block);
}

void ChapterPager::Offer(const ChapterLine& line) noexcept {
  if (over_ || !OfferDown(line, count_ == lines_.size())) {
    KeepBelow(line);
    return;
  }
  lines_[count_] = line;
  lines_[count_].top = top_.Top();
  ++count_;
}

void ChapterPager::KeepBelow(const ChapterLine& line) noexcept {
  const std::size_t at = std::size_t{count_} + below_;
  if (at >= lines_.size()) {
    lostBelow_ = true;
    return;
  }
  lines_[at] = line;
  ++below_;
}

bool ChapterPager::OfferDown(const ChapterLine& line, bool forced) noexcept {
  // If no record is free, the pager offers the line with a height that cannot
  // fit. The chooser then ends the page as if it were full, so lines that are
  // kept together move to the next page together. The chooser always rejects
  // that height, because the page already has a line at least a pixel high.
  PageLine offered = PageLineOf(line, 0);
  // Whether the page would have accepted the line if a record had been free.
  const bool fits =
      !offered.startsPage && top_.Height() + offered.gapBefore + offered.height <= std::uint32_t{pageHeight_};
  if (forced) {
    offered.height = kTallerThanAnyPage;
  }
  if (top_.Add(offered)) {
    return true;
  }
  over_ = true;
  forced_ = forced && fits;
  hasRefused_ = true;
  refused_ = line.Place();
  return false;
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
  // The next page cannot continue with a table row that moved to it, because the
  // chooser takes a row as one line, and the records hold the lines of its
  // cells.
  const auto below = lines_.subspan(lines, count_ + below_ - lines);
  const auto inRow = [](const ChapterLine& line) { return line.room != 0; };
  continues_ = over_ && !lostBelow_ && std::ranges::none_of(below, inRow);
  uses_ = UsesNow();
}

bool ChapterPager::CanContinue(ChapterPlace first, std::uint16_t pageHeight) const noexcept {
  return continues_ && job_ == Job::kNone && first == page_.next && pageHeight == pageHeight_ && uses_ == UsesNow();
}

void ChapterPager::ContinueDown() noexcept {
  const std::uint32_t from = page_.lines;
  const std::uint32_t to = count_ + below_;
  asked_ = page_.next;
  page_ = ChapterPage{};
  step_ = StepWork{};
  continues_ = false;
  ClearPageDown(asked_);
  // Each line moves toward the start of the records, so none overwrites a line
  // that has not moved yet.
  for (std::uint32_t at = from; at < to; ++at) {
    const ChapterLine line = lines_[at];
    Offer(line);
  }
  if (over_ || (blockEnded_ && block_ + 1 >= reader_.Blocks())) {
    FinishDown();
  } else if (blockEnded_) {
    StartBlock(block_ + 1);
  } else {
    feed_ = nextFeed_;
  }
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

void ChapterPager::EndUpFindBlock() noexcept {
  if (bottom_.EndBlock()) {
    FinishUpFind();
  } else {
    limit_ = 0;
    NextUpBlock();
  }
}

void ChapterPager::NextUpBlock() noexcept {
  if (limit_ == 0) {
    // The page ends above the current block, so the pager passes all of the
    // previous block.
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
    // The page would begin with a line that starts a page, and might not be
    // full, so the pager fills it down from that line.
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

void ChapterPager::PlaceUp(std::uint32_t records, const ChapterLine& line) noexcept {
  const std::uint32_t top = count_ == 0 ? 0U : y_ + line.gap;
  for (std::uint32_t at = 0; at < records; ++at) {
    lines_[count_ + at].top += top;
  }
  count_ += records;
  y_ = top + line.height;
  FitUp();
}

bool ChapterPager::UpFillEndsAt(std::uint32_t block) const noexcept {
  // If the requested place is the start of a block, the page ends with the
  // previous block.
  return block >= asked_.block || block + 1 >= reader_.Blocks() || (block + 1 == asked_.block && asked_.into == 0);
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

void ChapterPager::MakeRoom(std::uint32_t wanted) noexcept {
  // Drops all the records of a row together.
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
  // The first pass reached the blocks through the index, and this pass reads
  // them in sequence. If a damaged index holds a wrong offset, this pass reads
  // different lines, which can be higher than the page.
  if (count_ == 0) {
    return;  // A row added no record.
  }
  std::uint32_t first = 0;
  while (y_ - lines_[first].top > pageHeight_) {
    std::uint32_t next = first + 1;
    while (next < count_ && lines_[next].Is(kLineSameRow)) {
      ++next;
    }
    if (next == count_) {
      break;  // A line taller than the page has a page to itself.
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
  const std::uint32_t base = count_ != 0 ? lines_[0].top : y_;
  for (std::uint32_t at = 0; at < count_; ++at) {
    lines_[at].top -= base;
  }
  y_ -= base;
}

// ---- About a place ----

void ChapterPager::EndAboutFindBlock() noexcept {
  if (holding_.EndBlock() || block_ == 0) {
    FinishAboutFind();
  } else {
    holding_.BeginBlock();
    StartBlock(block_ - 1);
  }
}

void ChapterPager::FinishAboutFind() noexcept {
  const ChapterPlace first =
      holding_.Found() ? ChapterPlace{.block = firstGiven_ - holding_.FirstBlock(), .into = holding_.FirstTag()}
                       : fillFirst_;
  BeginFillingDown(first);
}

}  // namespace bn::layout
