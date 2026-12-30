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

// The character that represents a picture in a block's text.
constexpr char kPictureByte = layout::ChapterPager::kPictureByte;

// Returns the width, in pixels, of the spaces at the start of a line, in a
// block that preserves white space (ChapterLine::indent).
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
  bitmaps_ = target.bitmaps;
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
  cursor_ = layout::BlockCursor(reader);
  readStatus_ = SegmentStatus::kOk;
  text_ = {};
  draw_ = Draw::kGo;
  bitmapBytesUsed_ = 0;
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

bool PageDrawer::Went(layout::BlockCursor::Going going) noexcept {
  const std::optional<std::uint32_t> source = cursor_.Source();
  if (!sourceKnown_ && source) {
    // The place of the page's first block in the source document. If the index
    // does not list that block, this is the place of the last block that it
    // lists.
    source_ = *source;
    sourceKnown_ = true;
  }
  switch (going) {
    case layout::BlockCursor::Going::kThere:
      draw_ = Draw::kHead;
      return false;
    case layout::BlockCursor::Going::kOnTheWay:
      draw_ = Draw::kGoing;
      return false;
    case layout::BlockCursor::Going::kFailed:
      break;
  }
  return Failed(cursor_.Failure());
}

bool PageDrawer::Step() noexcept {
  if (lineAt_ >= lines_.size() || readStatus_ != SegmentStatus::kOk) {
    return true;
  }
  const std::uint32_t wanted = lines_[lineAt_].block;
  switch (draw_) {
    case Draw::kGo:
      return Went(cursor_.GoTo(wanted));

    case Draw::kGoing:
      return Went(cursor_.Step());

    case Draw::kHead: {
      const SegmentStatus status = reader_->ReadBlock(head_);
      if (status == SegmentStatus::kMore) {
        return false;
      }
      if (status != SegmentStatus::kOk) {
        return Failed(status);
      }
      cursor_.HeadRead(head_);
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
            // The drop cap's characters are not part of the first line's text.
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
          // A change of style ends a drop cap.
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
              ++characters_;  // The pager counts a picture as one character.
              break;
            }
          } else if (capital_.Gathering()) {
            CapitalSettled();
          }
          // The pager puts a picture on its own line if it is the first item
          // of a picture block, or if it is a large inline picture
          // (kLinePicture).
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
          cursor_.Ended(block_);
          GoOn(Draw::kGo);
          break;
        case ItemKind::kLinkStart: {
          // This limits the memory for a page that consists of links.
          constexpr std::size_t kMostFootnotes = 32;
          // For a link that the book does not mark as a note, guess whether it
          // leads back from a note to the text.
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
  // The pager makes the same two requests in this order. The face setting
  // assigns typefaces in the order of the requests, so each run gets the same
  // one again.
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
  // Gather the drop cap even if the page begins after the block's first line,
  // because its width limits the block's inline pictures. Skip it in a table
  // row with cells side by side, or if the next line is the block's first line
  // and has no drop cap beside it.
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
  // Draw the drop cap only if the block's first line is the next line of the
  // page.
  if (!setting_.Dropped(head_, capital, dropped_) || lineAt_ >= lines_.size() || lines_[lineAt_].block != block_ ||
      !lines_[lineAt_].Is(layout::kLineFirst) || lineOpen_) {
    return;
  }
  // A drop cap is on the side where lines start, without the first line's
  // indent.
  const std::int32_t start = margin_ + place_.restLeft;
  const std::int32_t left = head_.style.direction != 0 ? start + place_.restWidth - dropped_.across : start;
  const std::uint32_t top = std::min<std::uint32_t>(lines_[lineAt_].top, height_);
  const std::int32_t foot =
      top_ + static_cast<std::int32_t>(top) + setting_.Baseline(head_, lineHeight_) + dropped_.below;
  if (capital.picture) {
    // `file` is not null: Dropped() rejects a picture without a recorded file.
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
  // Without PSRAM, the glyphs of ordinary text use most of the memory for
  // bitmaps, and a large drop cap may not fit in the rest. Use the unused end
  // of the placement list then.
  auto room = bitmaps_.subspan(bitmapBytesUsed_);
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
    const auto top = letterBaseline_ - dropped_.up[i] - ink.top;
    const auto length = draw::PictureBytes(ink.width, ink.height);
    if (spare) {
      panel_->PlaceSpare(room.first(length), ink.width, ink.height, left, top);
    } else {
      panel_->PlaceBitmap(bitmapBytesUsed_, ink.width, ink.height, left, top);
      bitmapBytesUsed_ += static_cast<std::uint32_t>(length);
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
    const std::span<std::uint8_t> room(bitmaps_.data() + bitmapBytesUsed_, bitmaps_.size() - bitmapBytesUsed_);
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
      panel_->PlaceBitmap(bitmapBytesUsed_, measures.width, measures.height,
                          letterLeft_ + dropped_.pen[letterGlyph_] + measures.left,
                          letterBaseline_ - dropped_.up[letterGlyph_] - measures.top);
      bitmapBytesUsed_ += static_cast<std::uint32_t>(draw::PictureBytes(measures.width, measures.height));
    }
    ++letterGlyph_;
  }
  fillUs_ += clock_.NowUs() - began;
}

// The drawer reads a block from its start, even if the page begins later in the
// block. So it adds a link only when it places text of the link on the page.
void PageDrawer::MarkFootnote(std::string_view text) noexcept {
  if (reference_) {
    // The importer also marks a link to a non-linear chapter as an inferred
    // note. Skip such a link if it covers the whole first line of a block, as a
    // chapter title does.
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
        // Skip the text above the page, and the spaces between two lines.
        const std::size_t skip = std::min<std::size_t>(text.size(), line.begin - characters_);
        text.remove_prefix(skip);
        characters_ += static_cast<std::uint32_t>(skip);
        if (line.begin > characters_) {
          return;
        }
      }
      if (line.Is(layout::kLineFirst) && line.beside != 0) {
        // `begin` is the place of the drop cap, not of the line's first word.
        // If the drop cap is a whole word, such as "I" or "A", a space follows
        // it, and the paragraph setter has left that space out of the line.
        std::size_t spaces = 0;
        while (spaces < text.size() && layout::ParagraphSetter::IsSpace(text[spaces])) {
          ++spaces;
        }
        text.remove_prefix(spaces);
        characters_ += static_cast<std::uint32_t>(spaces);
        if (text.empty()) {
          return;  // The first word is in the next text item.
        }
      }
      OpenLine(line);
    }
    const std::size_t take = line.end > characters_ ? std::min<std::size_t>(text.size(), line.end - characters_) : 0;
    if (take != 0 && (reference_ || marking_)) {
      MarkFootnote(text.substr(0, take));
    }
    // Prepare the glyphs of all this text together. The placer would otherwise
    // request them one word at a time.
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
  // These lines are empty, or a damaged record gives them more text than the
  // block has.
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
  // Beside a drop cap, the first line has no indent.
  const bool beside = line.beside != 0 && dropped_.lines != 0;
  if (beside) {
    available = std::max<std::int32_t>(place_.restWidth - dropped_.width, 0);
    pen = margin_ + place_.restLeft + (head_.style.direction != 0 ? 0 : dropped_.width);
  }
  if (line.room != 0) {
    // The line is in a table row with cells side by side. Keep the block's
    // indent within the cell.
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
      // The last line of a paragraph is not justified.
      if (!line.Is(layout::kLineLast) && !line.Is(layout::kLineOverfull) && line.spaces > 0) {
        spread = static_cast<std::uint32_t>(over);
      }
      break;
  }
  const std::uint32_t top = std::min<std::uint32_t>(line.top, height_);
  // The last line beside a drop cap may be higher than the block's other lines.
  // Its text is at the top, so its baseline follows from the block's line
  // height.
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
  if (bitmapBytesUsed_ + bytes > bitmaps_.size()) {
    ++left_.markers;
    return;
  }
  if (draw::PaintMarker(marker.shape, marker.width, marker.height, {bitmaps_.data() + bitmapBytesUsed_, bytes})) {
    panel_->PlaceBitmap(bitmapBytesUsed_, marker.width, marker.height, pen + marker.left, baseline_ - marker.top);
    bitmapBytesUsed_ += static_cast<std::uint32_t>(bytes);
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
  // In a table row, the last line on the page can come earlier in the chapter
  // than a line above it.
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
      if (step.to != step.from) {
        EndTextLine(kind);
      }
      continue;
    }
    if (line.open && step.from == line.spaced) {
      // The drawn line includes a space only if a glyph of the stretch follows
      // it.
      line.spaced = step.to;
      if (!step.space) {
        line.to = step.to;
      }
      continue;
    }
    EndTextLine(kind);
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
  // Do not measure a picture above the page, because that reads the chapter's
  // directory of pictures from the card.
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
  const std::int32_t top = baseline_ + inline_.below - inline_.height;
  // Prefer a bitmap, because a page has few boxes.
  const std::uint32_t at = pictures_->AddBitmap(inlineNumber_, width, inline_.height, bitmaps_, bitmapBytesUsed_);
  if (at != PagePictures::kNone) {
    panel_->PlaceBitmap(at, static_cast<std::uint8_t>(width), static_cast<std::uint8_t>(inline_.height), pen, top);
    return;
  }
  const std::uint32_t index = pictures_->Add(inlineNumber_, width, inline_.height);
  if (index == PagePictures::kNone || !panel_->PlacePicture(index, pen, top, width, inline_.height)) {
    ++left_.pictures;
  }
}

void PageDrawer::PlacePicture(const epub::SegmentItem& item) noexcept {
  // The pager counts a picture as one character.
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
  // The pager has made the line as high as the picture. Calculate the width
  // from that height.
  epub::SegmentPicture sized;
  const layout::PictureShape shape = layout::PictureShape::Of(Declared(item, sized).file);
  const bool known = shape.Known();
  const bool first = line.Is(layout::kLineFirst);
  std::int32_t available = std::max<std::int32_t>(first ? place_.firstWidth : place_.restWidth, 1);
  std::int32_t left = margin_ + (first ? place_.firstLeft : place_.restLeft);
  if (line.room != 0) {
    // The line is in a table row with cells side by side.
    available = place_.CellRoom(line.room, first);
    left = margin_ + (line.left / layout::FaceMeasure::kUnitsToAPixel) +
           (head_.style.direction != 0 ? 0 : place_.CellIndent(first));
  }
  std::uint32_t height = line.height;
  std::uint32_t width = 0;
  if (known) {
    width = static_cast<std::uint32_t>(shape.WidthAt(height));
    if (line.room != 0 && width > static_cast<std::uint32_t>(available)) {
      // The pager prevents this, because it lays out the cells of such a row
      // one below another. If it happens, make the picture as wide as the cell.
      width = static_cast<std::uint32_t>(available);
      height = static_cast<std::uint32_t>(shape.HeightAt(width));
    }
    width = std::clamp<std::uint32_t>(width, 1, static_cast<std::uint32_t>(available));
  }
  if (!known || height == 0 || height > 65535) {
    ++left_.pictures;
  } else {
    // A wide picture reduces the indentation.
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
