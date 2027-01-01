#include "reader/page_drawer.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <expected>
#include <optional>
#include <utility>

#include "core/log_line.h"
#include "core/text.h"
#include "draw/marker.h"
#include "epub/style_values.h"
#include "layout/chapter_pager.h"
#include "layout/picture_shape.h"

namespace bn::reader {

namespace {

using epub::ItemKind;
using epub::SegmentStatus;
using layout::ChapterLine;

// The character that stands for a picture among a block's characters, as the
// pager passes it to the paragraph setter.
constexpr char kPictureByte = layout::ChapterPager::kPictureByte;

// How many pixels in from where its line begins the line's text does, in a
// block that keeps its spaces as written. It narrows the line on the side
// where lines start.
std::int32_t WrittenIndent(const ChapterLine& line) noexcept {
  return line.indent / layout::FaceMeasure::kUnitsToAPixel;
}

}  // namespace

PageDrawer::PageDrawer(core::Clock& clock, core::TraceStream& stream, layout::FaceSetting& setting,
                       layout::FaceMeasure& measure) noexcept
    : clock_(clock), stream_(stream), setting_(setting), placer_(measure) {}

PageDrawer::~PageDrawer() = default;

bool PageDrawer::Start(WorkspaceRegion* region) noexcept {
  if (!setting_.HasOutlineFaces()) {
    return true;
  }
  constexpr std::size_t kRows = draw::LetterPainter::kMostStripRows;
  cells_ = ArrayIn<std::int16_t>(region, draw::LetterPainter::CellsFor(kWidestLetter, kRows));
  gray_ = ArrayIn<std::uint8_t>(region, draw::LetterPainter::GrayFor(kWidestLetter, kRows));
  if (cells_ && gray_) {
    painter_ = MakeIn<draw::LetterPainter>(region,
                                           std::span{cells_.get(), draw::LetterPainter::CellsFor(kWidestLetter, kRows)},
                                           std::span{gray_.get(), draw::LetterPainter::GrayFor(kWidestLetter, kRows)});
  }
  return painter_ != nullptr;
}

void PageDrawer::Stop() noexcept {
  painter_.reset();
  gray_.reset();
  cells_.reset();
}

void PageDrawer::Begin(epub::SegmentReader& reader, std::size_t chapter, std::span<const ChapterLine> lines,
                       const Target& target, std::uint16_t margin, std::uint16_t top, std::uint16_t height) noexcept {
  reader_ = &reader;
  chapter_ = chapter;
  lines_ = lines;
  panel_ = &target.panel;
  own_ = target.own;
  pictures_ = &target.pictures;
  margin_ = margin;
  top_ = top;
  height_ = height;
  panel_->Clear();
  pictures_->Clear();
  footnotes_.clear();
  left_ = {};
  sourceKnown_ = false;
  through_ = 0;
  pageCharacters_ = 0;
  lineAt_ = 0;
  lineOpen_ = false;
  readerPlaced_ = false;
  readStatus_ = SegmentStatus::kOk;
  text_ = {};
  draw_ = Draw::kGo;
  ownAt_ = 0;
}

bool PageDrawer::Failed(SegmentStatus status) noexcept {
  core::LogLine line;
  line.Text("book: the drawer could not read chapter ")
      .Number(chapter_ + 1)
      .Text(" again (")
      .Text(epub::SegmentStatusName(status))
      .Text(")");
  stream_.SendText(line.View());
  readStatus_ = status;
  return true;
}

bool PageDrawer::Step() noexcept {
  if (lineAt_ >= lines_.size() || readStatus_ != SegmentStatus::kOk) {
    return true;
  }
  const std::uint32_t wanted = lines_[lineAt_].block;
  switch (draw_) {
    case Draw::kGo: {
      if (readerPlaced_ && readerAt_ == wanted) {
        draw_ = Draw::kHead;
        return false;
      }
      // By the index, or, for a block past the last indexed block, from that
      // block on.
      const std::uint32_t indexed = reader_->IndexedBlocks();
      if (indexed == 0) {
        return Failed(SegmentStatus::kDamaged);
      }
      readerPlaced_ = false;
      readerAt_ = std::min(wanted, indexed - 1);
      if (const SegmentStatus status = reader_->BeginFindBlock(readerAt_); status != SegmentStatus::kOk) {
        return Failed(status);
      }
      draw_ = Draw::kFinding;
      return false;
    }

    case Draw::kFinding: {
      if (reader_->Step()) {
        return false;
      }
      if (reader_->Status() != SegmentStatus::kOk) {
        return Failed(reader_->Status());
      }
      const epub::SegmentPlace& place = reader_->Place();
      if (!place.found || place.atEnd) {
        return Failed(SegmentStatus::kDamaged);
      }
      if (lineAt_ == 0) {
        // Where the page's first block began in the source, which the viewer
        // saves the page's place with; or, for a block past the last indexed
        // block, where that block began.
        source_ = place.source;
        sourceKnown_ = true;
      }
      if (const SegmentStatus status = reader_->Seek(place); status != SegmentStatus::kOk) {
        return Failed(status);
      }
      readerPlaced_ = true;
      draw_ = readerAt_ == wanted ? Draw::kHead : Draw::kPassHead;
      return false;
    }

    case Draw::kPassHead: {
      epub::SegmentBlock head;
      const SegmentStatus status = reader_->ReadBlock(head);
      if (status == SegmentStatus::kOk) {
        draw_ = Draw::kPassItems;
      } else if (status != SegmentStatus::kMore) {
        return Failed(status);
      }
      return false;
    }

    case Draw::kPassItems: {
      epub::SegmentItem item;
      const SegmentStatus status = reader_->NextItem(item);
      if (status == SegmentStatus::kMore) {
        return false;
      }
      if (status != SegmentStatus::kOk) {
        return Failed(status);
      }
      if (item.kind == ItemKind::kEnd) {
        ++readerAt_;
        draw_ = readerAt_ == wanted ? Draw::kHead : Draw::kPassHead;
      }
      return false;
    }

    case Draw::kHead: {
      const SegmentStatus status = reader_->ReadBlock(head_);
      if (status == SegmentStatus::kMore) {
        return false;
      }
      if (status != SegmentStatus::kOk) {
        return Failed(status);
      }
      readerPlaced_ = false;
      block_ = wanted;
      BlockBegun();
      draw_ = setting_.WantsParagraph(head_) ? Draw::kFirstItem : Draw::kItems;
      return false;
    }

    case Draw::kFace: {
      bool ends = false;
      const auto status = reader_->GatherText(text_, ends);
      if (status == SegmentStatus::kMore) {
        return false;
      }
      if (status != SegmentStatus::kOk) {
        return Failed(status);
      }
      layout::BlockMeasures measures;
      if (ends && setting_.MeasureParagraph(head_, text_, style_, measures)) {
        lineHeight_ = measures.lineHeight;
        textStyle_ = ownStyle_ = style_;
      }
      draw_ = Draw::kText;
      return false;
    }

    case Draw::kFirstItem:
    case Draw::kItems: {
      const bool first = draw_ == Draw::kFirstItem;
      draw_ = Draw::kItems;
      epub::SegmentItem item;
      const SegmentStatus status = reader_->NextItem(item);
      if (status == SegmentStatus::kMore) {
        return false;
      }
      if (status != SegmentStatus::kOk) {
        return Failed(status);
      }
      switch (item.kind) {
        case ItemKind::kText:
          text_ = item.text;
          textStyle_ = style_;
          blockSeen_ = blockSeen_ || !text_.empty();
          if (capital_.Gathering() && !text_.empty()) {
            // The drawer draws the capital's characters beside the lines, not
            // in the first line, so it skips them here.
            const std::size_t before = text_.size();
            capital_.Take(text_);
            characters_ += static_cast<std::uint32_t>(before - text_.size());
            if (!capital_.Gathering()) {
              CapitalSettled();
            }
          }
          if (!text_.empty()) {
            GoOn(first ? Draw::kFace : Draw::kText);
          }
          break;
        case ItemKind::kStyle: {
          // A change of style after the capital's first character ends it.
          if (capital_.Gathering() && capital_.Started()) {
            CapitalSettled();
          }
          layout::RunMeasures run;
          setting_.MeasureRun(head_, item.style, run);
          style_ = run.style;
          raised_ = (item.style.bits & epub::kTextRaised) != 0;
          marks_ = static_cast<std::uint8_t>(((item.style.bits & epub::kTextUnderline) != 0 ? kUnderlined : 0U) |
                                             ((item.style.bits & epub::kTextLineThrough) != 0 ? kStruck : 0U));
          if (capital_.Gathering()) {
            capital_.Under(item.style);
          }
          break;
        }
        case ItemKind::kPicture:
          if (capital_.TakesPicture()) {
            epub::SegmentPicture sized;
            DropCapital({.picture = Declared(item, sized)});
            if (dropped_.lines != 0) {
              blockSeen_ = true;
              ++characters_;  // It is one character of the block, as the pager counted it.
              break;
            }
          } else if (capital_.Gathering()) {
            CapitalSettled();
          }
          // As the pager laid it out: as high as the picture in a picture block
          // where it comes first, or on a line of its own that is as high as
          // the picture, and among the words otherwise.
          if ((head_.kind == std::to_underlying(epub::SegmentBlockKind::kPicture) && !blockSeen_) ||
              (lineAt_ < lines_.size() && lines_[lineAt_].block == block_ && lines_[lineAt_].Is(layout::kLinePicture) &&
               lines_[lineAt_].begin == characters_)) {
            blockSeen_ = true;
            PlacePicture(item);
            break;
          }
          blockSeen_ = true;
          GiveInline(item);
          break;
        case ItemKind::kEnd:
          if (capital_.Gathering()) {
            CapitalSettled();
          }
          BlockOver();
          readerPlaced_ = true;
          readerAt_ = block_ + 1;
          GoOn(Draw::kGo);
          break;
        case ItemKind::kLinkStart: {
          // Bound the memory even on a page made entirely of links.
          constexpr std::size_t kMostFootnotes = 32;
          // Only guess the direction of links the book left unmarked.
          const bool inferred = item.link == epub::LinkKind::kInferredNote;
          const bool startsNote = characters_ == 0 && (head_.style.breaking & epub::kBreakNoteStart) != 0;
          if (epub::IsNoteLink(item.link) && footnotes_.size() < kMostFootnotes &&
              !(inferred && (startsNote || Footnote::Backlink(item.text)))) {
            reference_.emplace();
            reference_->inferred = inferred;
            reference_->startsNote = startsNote;
            reference_->chapter = item.chapter;
            reference_->id = item.text;
          }
          break;
        }
        case ItemKind::kLinkEnd:
          reference_.reset();
          marking_ = false;
          break;
      }
      return false;
    }

    case Draw::kText: {
      const std::size_t take = std::min(text_.size(), kFeedBytes);
      Feed(text_.substr(0, take));
      text_.remove_prefix(take);
      if (text_.empty()) {
        draw_ = Draw::kItems;
      }
      return false;
    }

    case Draw::kLetter:
      FillStep();
      return false;
  }
  return true;
}

void PageDrawer::BlockBegun() noexcept {
  // Queries the face setting as the pager queried it: about the block's record,
  // and then about a run that specifies no style, so that each run receives the
  // face it was laid out in.
  layout::BlockMeasures measures;
  setting_.MeasureBlock(head_, measures);
  place_ = setting_.PlaceOf(head_);
  lineHeight_ = measures.lineHeight;
  layout::RunMeasures run;
  setting_.MeasureRun(head_, epub::RunStyle{}, run);
  style_ = run.style;
  ownStyle_ = run.style;
  marks_ = 0;
  reference_.reset();
  marking_ = false;
  raised_ = false;
  characters_ = 0;
  lineOpen_ = false;
  blockSeen_ = false;
  // Even on a later page, the capital sets how wide the pager let each picture
  // among the block's words be. A row laid out side by side drops none.
  dropped_ = layout::DroppedCapital{};
  capital_.Begin(head_);
  if (lineAt_ >= lines_.size() || lines_[lineAt_].block != block_ || lines_[lineAt_].room != 0 ||
      (lines_[lineAt_].Is(layout::kLineFirst) && lines_[lineAt_].beside == 0)) {
    capital_.End();
  }
}

void PageDrawer::CapitalSettled() noexcept {
  capital_.End();
  if (capital_.Started()) {
    DropCapital(capital_.Letters());
  }
}

void PageDrawer::DropCapital(const layout::Capital& capital) noexcept {
  capital_.End();
  // The drawer draws it only where the block's first line is on the page, as
  // the next line to draw.
  if (!setting_.Dropped(head_, capital, dropped_) || lineAt_ >= lines_.size() || lines_[lineAt_].block != block_ ||
      !lines_[lineAt_].Is(layout::kLineFirst) || lineOpen_) {
    return;
  }
  // On the side of the block where lines start, as a book's floated first
  // letter is, where the first line would have begun without its indent.
  const std::int32_t start = margin_ + place_.restLeft;
  const std::int32_t left = head_.style.direction != 0 ? start + place_.restWidth - dropped_.across : start;
  const std::uint32_t top = std::min<std::uint32_t>(lines_[lineAt_].top, height_);
  const std::int32_t foot =
      top_ + static_cast<std::int32_t>(top) + setting_.Baseline(head_, lineHeight_) + dropped_.below;
  if (capital.picture) {
    // The setting drops only a picture whose file the chapter records.
    const std::uint32_t index = pictures_->Add(capital.picture->file->number, dropped_.across, dropped_.down);
    if (index == PagePictures::kNone ||
        !panel_->PlacePicture(index, left, foot - dropped_.down, dropped_.across, dropped_.down)) {
      ++left_.pictures;
    }
    return;
  }
  letterLeft_ = left;
  letterBaseline_ = foot;
  letterGlyph_ = 0;
  filling_ = false;
  fillUs_ = 0;
  afterLetter_ = draw_;
  draw_ = Draw::kLetter;
}

layout::DeclaredPicture PageDrawer::Declared(const epub::SegmentItem& item, epub::SegmentPicture& sized) noexcept {
  bool found = false;
  if (item.picture != epub::kSegmentNoPicture) {
    const std::expected<std::optional<epub::SegmentPicture>, SegmentStatus> read = reader_->ReadPicture(item.picture);
    if (!read) {
      if (read.error() == SegmentStatus::kStoreFailed) {
        Failed(read.error());
      }
    } else if (const std::optional<epub::SegmentPicture>& picture = *read) {
      sized = *picture;
      found = true;
    }
  }
  return {.width = item.width, .height = item.height, .file = found ? &sized : nullptr};
}

void PageDrawer::GoOn(Draw next) noexcept {
  if (draw_ == Draw::kLetter) {
    afterLetter_ = next;
  } else {
    draw_ = next;
  }
}

bool PageDrawer::FillFileCapital() noexcept {
  auto& file = dropped_.file;
  const auto letters = std::span(file.letters).first(file.count);
  std::size_t bytes = 0;
  for (const auto& letter : letters) {
    bytes += draw::PictureBytes(letter.ink.width, letter.ink.height);
  }
  // On a small reader the ordinary glyphs may already occupy most of
  // the page's picture buffer. Keep a large initial with the placements.
  auto room = own_.subspan(ownAt_);
  const bool spare = bytes > room.size();
  if (spare) {
    room = panel_->TakeSpare(bytes, letters.size());
  }
  if (bytes > room.size() || !setting_.PaintCapital(file, room.first(bytes))) {
    return false;
  }
  for (std::size_t i = 0; i < letters.size(); ++i) {
    const auto& ink = letters[i].ink;
    const auto left = letterLeft_ + dropped_.pen[i] + ink.left;
    const auto top = letterBaseline_ - ink.top;
    const auto length = draw::PictureBytes(ink.width, ink.height);
    if (spare) {
      panel_->PlaceSpare(room.first(length), ink.width, ink.height, left, top);
    } else {
      panel_->PlaceOwn(ownAt_, ink.width, ink.height, left, top);
      ownAt_ += static_cast<std::uint32_t>(length);
    }
    room = room.subspan(length);
  }
  return true;
}

void PageDrawer::FillStep() noexcept {
  const std::uint64_t began = clock_.NowUs();
  if (letterGlyph_ >= dropped_.glyphs) {
    core::LogLine line;
    line.Text("book: a drop cap beside ")
        .Number(dropped_.lines)
        .Text(" lines, ")
        .Number(dropped_.across)
        .Text(" pixels across at ")
        .Number(static_cast<std::uint32_t>(dropped_.size / draw::kFixedOne))
        .Text(" to the em: filled in ")
        .Number(fillUs_)
        .Text(" us");
    stream_.SendText(line.View());
    draw_ = afterLetter_;
    return;
  }
  if (dropped_.file.count != 0) {
    if (!FillFileCapital()) {
      left_.letters += dropped_.glyphs;
    }
    letterGlyph_ = dropped_.glyphs;
    fillUs_ += clock_.NowUs() - began;
    return;
  }
  if (!filling_) {
    const std::span<std::uint8_t> room(own_.data() + ownAt_, own_.size() - ownAt_);
    const draw::LetterStatus status =
        painter_->Begin(dropped_.glyph[letterGlyph_], dropped_.face.Units(), dropped_.size, room);
    if (status != draw::LetterStatus::kOk) {
      left_.letters += status == draw::LetterStatus::kNoMemory ? 1 : 0;
      ++letterGlyph_;
      fillUs_ += clock_.NowUs() - began;
      return;
    }
    filling_ = true;
  }
  if (!painter_->Step()) {
    filling_ = false;
    const draw::LetterMeasures& measures = painter_->Measures();
    if (painter_->Status() == draw::LetterStatus::kOk) {
      panel_->PlaceOwn(ownAt_, measures.width, measures.height,
                       letterLeft_ + dropped_.pen[letterGlyph_] + measures.left, letterBaseline_ - measures.top);
      ownAt_ += static_cast<std::uint32_t>(draw::PictureBytes(measures.width, measures.height));
    }
    ++letterGlyph_;
  }
  fillUs_ += clock_.NowUs() - began;
}

// A block is read from its start even on a later page. Only collect a
// reference when some of its text is actually placed on this page.
void PageDrawer::MarkFootnote(std::string_view text) noexcept {
  if (reference_) {
    // A link to a non-linear chapter is also tagged as a note. Exclude
    // chapter titles linking the entire first line, even if they wrap.
    const auto& line = lines_[lineAt_];
    if (reference_->inferred && !raised_ && characters_ == 0 && text.size() == line.end &&
        std::ranges::any_of(text, core::IsAsciiLetter)) {
      reference_.reset();
      return;
    }
    footnotes_.push_back(std::move(*reference_));
    reference_.reset();
    marking_ = true;
  }
  if (marking_ && text != std::string_view(&kPictureByte, 1)) {
    footnotes_.back().marker.AppendCollapsed(text);
  }
}

void PageDrawer::Feed(std::string_view text) noexcept {
  bool prefetched = false;
  while (!text.empty() && lineAt_ < lines_.size() && lines_[lineAt_].block == block_) {
    const ChapterLine& line = lines_[lineAt_];
    if (!lineOpen_) {
      if (line.begin > characters_) {
        // The text before the line: the lines above the page, or the text at
        // which the line before ended.
        const std::size_t skip = std::min<std::size_t>(text.size(), line.begin - characters_);
        text.remove_prefix(skip);
        characters_ += static_cast<std::uint32_t>(skip);
        if (line.begin > characters_) {
          return;
        }
      }
      if (line.Is(layout::kLineFirst) && line.beside != 0) {
        // The pager records this line as beginning with the capital's
        // characters, so `begin` does not mark where the line's first word
        // begins. The setter received the text after the capital and left
        // out the spaces before its first word, as it does at the start of
        // any paragraph, so the drawer skips them too. A capital that is a
        // whole word, such as "I" or "A", has such a space after it.
        std::size_t spaces = 0;
        while (spaces < text.size() && layout::ParagraphSetter::IsSpace(text[spaces])) {
          ++spaces;
        }
        text.remove_prefix(spaces);
        characters_ += static_cast<std::uint32_t>(spaces);
        if (text.empty()) {
          return;  // The first word has not arrived yet.
        }
      }
      OpenLine(line);
    }
    const std::size_t take = line.end > characters_ ? std::min<std::size_t>(text.size(), line.end - characters_) : 0;
    if (take != 0 && (reference_ || marking_)) {
      MarkFootnote(text.substr(0, take));
    }
    // Give the source bounded lookahead from the first visible
    // byte. The placer would otherwise fetch one word at a time.
    if (!prefetched && take != 0 && !layout::IsPictureStyle(textStyle_)) {
      setting_.Prefetch(text, textStyle_);
      prefetched = true;
    }
    placer_.Add(text.substr(0, take), textStyle_, marks_);
    text.remove_prefix(take);
    characters_ += static_cast<std::uint32_t>(take);
    if (characters_ >= line.end) {
      CloseLine(line);
    }
  }
  characters_ += static_cast<std::uint32_t>(text.size());
}

void PageDrawer::BlockOver() noexcept {
  // A line with nothing on it, and a line whose record claims more text than
  // the block has.
  while (lineAt_ < lines_.size() && lines_[lineAt_].block == block_) {
    const ChapterLine& line = lines_[lineAt_];
    if (!lineOpen_) {
      OpenLine(line);
    }
    CloseLine(line);
  }
}

void PageDrawer::OpenLine(const ChapterLine& line) noexcept {
  textLines_ = {};
  const bool first = line.Is(layout::kLineFirst);
  std::int32_t available = first ? place_.firstWidth : place_.restWidth;
  std::int32_t pen = margin_ + (first ? place_.firstLeft : place_.restLeft);
  // A line beside a drop cap is as wide as the block's lines after its first,
  // less the capital's width, on the side where lines start. The first line has
  // no indent.
  const bool beside = line.beside != 0 && dropped_.lines != 0;
  if (beside) {
    available = std::max<std::int32_t>(place_.restWidth - dropped_.width, 0);
    pen = margin_ + place_.restLeft + (head_.style.direction != 0 ? 0 : dropped_.width);
  }
  if (line.room != 0) {
    // In a row of a table laid out side by side: within its cell's columns,
    // with the first line narrower by as much as the block's first line is.
    const std::int32_t indent = first ? std::max<std::int32_t>(place_.restWidth - place_.firstWidth, 0) : 0;
    available = std::max<std::int32_t>((line.room / layout::FaceMeasure::kUnitsToAPixel) - indent, 0);
    pen = margin_ + (line.left / layout::FaceMeasure::kUnitsToAPixel) + (head_.style.direction != 0 ? 0 : indent);
  }
  const std::int32_t written = WrittenIndent(line);
  available = std::max<std::int32_t>(available - written, 0);
  pen += head_.style.direction != 0 ? 0 : written;
  const auto width = static_cast<std::int32_t>(line.width / layout::FaceMeasure::kUnitsToAPixel);
  const std::int32_t over = std::max<std::int32_t>(available - width, 0);
  std::uint32_t spread = 0;
  switch (place_.align) {
    case layout::LineAlign::kLeft:
      break;
    case layout::LineAlign::kRight:
      pen += over;
      break;
    case layout::LineAlign::kCentre:
      pen += over / 2;
      break;
    case layout::LineAlign::kJustified:
      // The space left over goes between the words, except in a line that ends
      // its paragraph or is already too wide.
      if (!line.Is(layout::kLineLast) && !line.Is(layout::kLineOverfull) && line.spaces > 0) {
        spread = static_cast<std::uint32_t>(over);
      }
      break;
  }
  const std::uint32_t top = std::min<std::uint32_t>(line.top, height_);
  // The last line beside a capital may be taller than the block's lines, with
  // its text at its top.
  baseline_ =
      top_ + static_cast<std::int32_t>(top) + setting_.Baseline(head_, beside ? lineHeight_ : line.height, ownStyle_);
  if (first && line.room == 0 && (head_.style.has & epub::kBlockMarker) != 0) {
    PlaceMarkers(beside);
  }
  if (head_.kind == std::to_underlying(epub::SegmentBlockKind::kRule)) {
    PlaceRule(line, top);
  }
  placer_.Begin(*this, pen, spread, line.spaces);
  placer_.OrderLine(head_.style.direction != 0);
  lineOpen_ = true;
}

void PageDrawer::PlaceMarkers(bool besideCapital) noexcept {
  std::array<layout::ListMarker, layout::kMostMarkers> markers;
  const std::size_t count = setting_.Markers(head_, ownStyle_, besideCapital, markers);
  for (std::size_t i = 0; i < count; ++i) {
    PlaceMarker(markers[i]);
  }
}

void PageDrawer::PlaceMarker(const layout::ListMarker& marker) noexcept {
  const std::int32_t pen = margin_ + marker.pen;
  if (!marker.picture) {
    placer_.Begin(*this, pen, 0, 0);
    placer_.Add(marker.Text(), marker.style);
    placer_.End(false);
    return;
  }
  const std::size_t bytes = draw::PictureBytes(marker.width, marker.height);
  if (ownAt_ + bytes > own_.size()) {
    ++left_.markers;
    return;
  }
  if (draw::PaintMarker(marker.shape, marker.width, marker.height, {own_.data() + ownAt_, bytes})) {
    panel_->PlaceOwn(ownAt_, marker.width, marker.height, pen + marker.left, baseline_ - marker.top);
    ownAt_ += static_cast<std::uint32_t>(bytes);
  }
}

void PageDrawer::PlaceRule(const ChapterLine& line, std::uint32_t top) noexcept {
  layout::RuleLine rule;
  if (setting_.Rule(head_, line.height, line.left, line.room, rule)) {
    panel_->PlaceInk({.left = margin_ + rule.left,
                      .top = top_ + static_cast<std::int32_t>(top) + rule.top,
                      .width = rule.width,
                      .height = rule.thickness});
  }
}

void PageDrawer::CloseLine(const ChapterLine& line) noexcept {
  if (!line.Is(layout::kLinePicture) && line.end > line.begin) {
    pageCharacters_ += line.end - line.begin;
  }
  // Table cells can put a line earlier in the chapter below a later one.
  const std::uint64_t through = std::uint64_t{head_.charactersBefore} + line.end;
  through_ = std::max(through_, static_cast<std::uint32_t>(std::min<std::uint64_t>(through, UINT32_MAX)));
  placer_.End(line.Is(layout::kLineHyphen));
  EndTextLine(0);
  EndTextLine(1);
  lineOpen_ = false;
  ++lineAt_;
}

void PageDrawer::OnStep(const layout::GlyphSink::Step& step) noexcept {
  for (std::size_t kind = 0; kind < textLines_.size(); ++kind) {
    TextLine& line = textLines_[kind];
    if ((step.marks & (kind == 0 ? kUnderlined : kStruck)) == 0) {
      // Text without the mark ends the stretch that has it.
      if (step.to != step.from) {
        EndTextLine(kind);
      }
      continue;
    }
    if (line.open && step.from == line.spaced) {
      // The stretch continues past a glyph, or past a space, which the line
      // covers only if a glyph follows it.
      line.spaced = step.to;
      if (!step.space) {
        line.to = step.to;
      }
      continue;
    }
    EndTextLine(kind);
    // A stretch begins with a glyph, not a space.
    if (!step.space) {
      line = {
          .open = true, .from = step.from, .to = step.to, .spaced = step.to, .style = step.style, .rise = step.rise};
    }
  }
}

void PageDrawer::EndTextLine(std::size_t kind) noexcept {
  TextLine& line = textLines_[kind];
  if (!line.open) {
    return;
  }
  line.open = false;
  const draw::FaceLines lines = setting_.Lines(line.style);
  const std::int16_t top = kind == 0 ? lines.underline : lines.strikeout;
  const std::uint16_t thickness = kind == 0 ? lines.underlineThickness : lines.strikeoutThickness;
  panel_->PlaceInk(
      {.left = line.from, .top = baseline_ - line.rise - top, .width = line.to - line.from, .height = thickness});
}

void PageDrawer::OnGlyph(const draw::Glyph& glyph, std::int32_t pen, std::int32_t rise) noexcept {
  panel_->Place(glyph, pen, baseline_ - rise);
}

void PageDrawer::GiveInline(const epub::SegmentItem& item) noexcept {
  inline_ = {};
  // Feed skips the bytes above the page. Looking up the size of each
  // skipped picture would read the chapter's picture directory again.
  if (lineAt_ < lines_.size() && lines_[lineAt_].block == block_ && characters_ >= lines_[lineAt_].begin) {
    epub::SegmentPicture sized;
    layout::DeclaredPicture picture = Declared(item, sized);
    picture.cellRoom = lines_[lineAt_].room;
    if (dropped_.lines != 0) {
      picture.besideRoom =
          static_cast<std::uint16_t>((place_.restWidth - dropped_.width) * layout::FaceMeasure::kUnitsToAPixel);
    }
    inline_ = setting_.MeasureInline(head_, picture, style_);
  }
  inlineNumber_ = item.picture;
  text_ = std::string_view(&kPictureByte, 1);
  textStyle_ = inline_.drawn ? inline_.style : style_;
  GoOn(Draw::kText);
}

void PageDrawer::OnPicture(std::int32_t pen, std::uint16_t width) noexcept {
  if (!inline_.drawn) {
    return;
  }
  // Its foot is as far below the line's baseline as the setting placed it.
  const std::int32_t top = baseline_ + inline_.below - inline_.height;
  // One of the page's own pictures, which take none of its boxes; or a box,
  // where PagePictures does not add it so.
  const std::uint32_t at = pictures_->AddOwn(inlineNumber_, width, inline_.height, own_, ownAt_);
  if (at != PagePictures::kNone) {
    panel_->PlaceOwn(at, static_cast<std::uint8_t>(width), static_cast<std::uint8_t>(inline_.height), pen, top);
    return;
  }
  const std::uint32_t index = pictures_->Add(inlineNumber_, width, inline_.height);
  if (index == PagePictures::kNone || !panel_->PlacePicture(index, pen, top, width, inline_.height)) {
    ++left_.pictures;
  }
}

void PageDrawer::PlacePicture(const epub::SegmentItem& item) noexcept {
  // It is one character of the block, as the pager counted it.
  const std::uint32_t at = characters_++;
  if (lineAt_ >= lines_.size() || lines_[lineAt_].block != block_ || lines_[lineAt_].begin > at) {
    return;  // Its line is above the page.
  }
  const ChapterLine& line = lines_[lineAt_];
  if (reference_) {
    MarkFootnote(item.text);
  }
  if (!lineOpen_) {
    OpenLine(line);
  }
  // As high as its line, which the pager made as high as the picture, and
  // as wide as that makes it.
  epub::SegmentPicture sized;
  const layout::PictureShape shape = layout::PictureShape::Of(Declared(item, sized).file);
  const bool known = shape.Known();
  const bool first = line.Is(layout::kLineFirst);
  std::int32_t available = std::max<std::int32_t>(first ? place_.firstWidth : place_.restWidth, 1);
  std::int32_t left = margin_ + (first ? place_.firstLeft : place_.restLeft);
  if (line.room != 0) {
    // In a row of a table laid out side by side: within its cell's columns.
    available = place_.CellRoom(line.room, first);
    left = margin_ + (line.left / layout::FaceMeasure::kUnitsToAPixel) +
           (head_.style.direction != 0 ? 0 : place_.CellIndent(first));
  }
  std::uint32_t height = line.height;
  std::uint32_t width = 0;
  if (known) {
    width = static_cast<std::uint32_t>(shape.WidthAt(height));
    if (line.room != 0 && width > static_cast<std::uint32_t>(available)) {
      // Wider than its cell, which the pager prevents by laying out such a
      // row in order: as wide as the cell, with its height reduced in
      // proportion, at the top of its line.
      width = static_cast<std::uint32_t>(available);
      height = static_cast<std::uint32_t>(shape.HeightAt(width));
    }
    width = std::clamp<std::uint32_t>(width, 1, static_cast<std::uint32_t>(available));
  }
  if (!known || height == 0 || height > 65535) {
    ++left_.pictures;
  } else {
    // Aligned across as the block's lines are. In a justified block, the drawer
    // places it where the lines start.
    // An indentation gives way to a wide picture, as it does to a long word.
    const std::int32_t room = available - static_cast<std::int32_t>(width);
    const std::int32_t written = std::min(WrittenIndent(line), room);
    const std::int32_t over = room - written;
    std::int32_t x = left + (head_.style.direction != 0 ? 0 : written);
    switch (place_.align) {
      case layout::LineAlign::kLeft:
        break;
      case layout::LineAlign::kRight:
        x += over;
        break;
      case layout::LineAlign::kCentre:
        x += over / 2;
        break;
      case layout::LineAlign::kJustified:
        x += head_.style.direction != 0 ? over : 0;
        break;
    }
    const std::int32_t y = top_ + static_cast<std::int32_t>(std::min<std::uint32_t>(line.top, height_));
    const std::uint32_t index =
        pictures_->Add(item.picture, static_cast<std::uint16_t>(width), static_cast<std::uint16_t>(height));
    if (index == PagePictures::kNone ||
        !panel_->PlacePicture(index, x, y, static_cast<std::uint16_t>(width), static_cast<std::uint16_t>(height))) {
      ++left_.pictures;
    }
  }
  if (characters_ >= line.end) {
    CloseLine(line);
  }
}

}  // namespace bn::reader
