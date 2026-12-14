#include "reader/page_drawer.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <new>
#include <utility>

#include "draw/marker.h"
#include "log_line.h"

namespace bn::reader {

namespace {

using epub::ItemKind;
using epub::SegmentStatus;
using layout::ChapterLine;

// The character that stands for a picture among a block's characters, as the
// pager passes it to the paragraph setter.
constexpr char kPictureByte = layout::ChapterPager::kPictureByte;

}  // namespace

PageDrawer::PageDrawer(core::Clock& clock, core::TraceStream& stream, layout::FaceSetting& setting,
                       layout::FaceMeasure& measure) noexcept
    : clock_(clock), stream_(stream), setting_(setting), placer_(measure) {}

PageDrawer::~PageDrawer() = default;

bool PageDrawer::Start() noexcept {
  constexpr std::size_t kRows = draw::LetterPainter::kMostStripRows;
  cells_.reset(new (std::nothrow) std::int16_t[draw::LetterPainter::CellsFor(kWidestLetter, kRows)]);
  gray_.reset(new (std::nothrow) std::uint8_t[draw::LetterPainter::GrayFor(kWidestLetter, kRows)]);
  if (cells_ && gray_) {
    painter_.reset(new (std::nothrow)
                       draw::LetterPainter({cells_.get(), draw::LetterPainter::CellsFor(kWidestLetter, kRows)},
                                           {gray_.get(), draw::LetterPainter::GrayFor(kWidestLetter, kRows)}));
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
  left_ = {};
  sourceKnown_ = false;
  lineAt_ = 0;
  lineOpen_ = false;
  readerPlaced_ = false;
  failed_ = false;
  text_ = {};
  draw_ = Draw::kGo;
  ownAt_ = 0;
  inkAt_ = 0;
  inkThickness_ = 0;
}

bool PageDrawer::Failed(SegmentStatus status) noexcept {
  LogLine line;
  line.Text("book: the drawer could not read chapter ")
      .Number(chapter_ + 1)
      .Text(" again (")
      .Text(epub::SegmentStatusName(status))
      .Text("); it draws the page as far as it read it");
  stream_.SendText(line.View());
  failed_ = true;
  return true;
}

bool PageDrawer::Step() noexcept {
  if (lineAt_ >= lines_.size() || failed_) {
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
      draw_ = Draw::kItems;
      return false;
    }

    case Draw::kItems: {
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
            GoOn(Draw::kText);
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
          marks_ = static_cast<std::uint8_t>(((item.style.bits & epub::kTextUnderline) != 0 ? kUnderlined : 0U) |
                                             ((item.style.bits & epub::kTextLineThrough) != 0 ? kStruck : 0U));
          if (capital_.Gathering()) {
            capital_.Under(item.style);
          }
          break;
        }
        case ItemKind::kPicture:
          if (capital_.TakesPicture() && DropPicture(item)) {
            blockSeen_ = true;
            break;
          }
          if (capital_.Gathering()) {
            CapitalSettled();
          }
          // As the pager laid it out: as high as the picture in a picture block
          // where it comes first, and as one character otherwise.
          if (head_.kind == std::to_underlying(epub::SegmentBlockKind::kPicture) && !blockSeen_) {
            blockSeen_ = true;
            PlacePicture(item);
            break;
          }
          blockSeen_ = true;
          text_ = std::string_view(&kPictureByte, 1);
          GoOn(Draw::kText);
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
        case ItemKind::kLinkStart:
        case ItemKind::kLinkEnd:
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
  characters_ = 0;
  lineOpen_ = false;
  blockSeen_ = false;
  // The drawer needs the block's capital only where the pager laid out lines of
  // the page beside it.
  dropped_ = false;
  capital_.Begin(head_);
  if (lineAt_ >= lines_.size() || lines_[lineAt_].block != block_ || lines_[lineAt_].beside == 0) {
    capital_.End();
  }
}

void PageDrawer::CapitalSettled() noexcept {
  capital_.End();
  dropped_ = capital_.Started() && setting_.Dropped(head_, capital_.Run(), capital_.Capital(), letter_);
  droppedWidth_ = letter_.width;
  // The drawer draws it only where the block's first line is on the page, as
  // the next line to draw.
  if (!dropped_ || lineAt_ >= lines_.size() || lines_[lineAt_].block != block_ ||
      !lines_[lineAt_].Is(layout::kLineFirst) || lineOpen_) {
    return;
  }
  const ChapterLine& first = lines_[lineAt_];
  // On the side of the block where lines start, as a book's floated first
  // letter is, where the first line would have begun without its indent.
  const std::int32_t left = margin_ + place_.restLeft;
  letterLeft_ = head_.style.direction != 0 ? left + place_.restWidth - letter_.ink : left;
  const std::uint32_t top = std::min<std::uint32_t>(first.top, height_);
  letterBaseline_ = top_ + static_cast<std::int32_t>(top) + setting_.Baseline(head_, lineHeight_) + letter_.below;
  letterGlyph_ = 0;
  filling_ = false;
  fillUs_ = 0;
  afterLetter_ = draw_;
  draw_ = Draw::kLetter;
}

bool PageDrawer::DropPicture(const epub::SegmentItem& item) noexcept {
  capital_.End();
  epub::SegmentPicture sized;
  bool found = false;
  const bool known = item.picture != epub::kSegmentNoPicture &&
                     reader_->ReadPicture(item.picture, sized, found) == epub::SegmentStatus::kOk && found;
  layout::DroppedPicture picture;
  dropped_ = setting_.Dropped(head_, item.width, item.height, known ? &sized : nullptr, picture);
  if (!dropped_) {
    return false;
  }
  droppedWidth_ = picture.width;
  ++characters_;  // It is one character of the block, as the pager counted it.
  // The drawer places it only where the block's first line is on the page, as
  // the next line to draw.
  if (lineAt_ >= lines_.size() || lines_[lineAt_].block != block_ || !lines_[lineAt_].Is(layout::kLineFirst) ||
      lineOpen_) {
    return true;
  }
  // On the side of the block where lines start, as a letter is, with its top
  // level with the tops of the first line's capitals.
  const std::int32_t left = margin_ + place_.restLeft;
  const std::int32_t x = head_.style.direction != 0 ? left + place_.restWidth - picture.across : left;
  const std::uint32_t top = std::min<std::uint32_t>(lines_[lineAt_].top, height_);
  const std::int32_t y = top_ + static_cast<std::int32_t>(top) + setting_.Baseline(head_, lineHeight_) - picture.above;
  const std::uint32_t index = pictures_->Add(item.picture, picture.across, picture.down);
  if (index == PagePictures::kNone || !panel_->PlacePicture(index, x, y, picture.across, picture.down)) {
    ++left_.pictures;
  }
  return true;
}

void PageDrawer::GoOn(Draw next) noexcept {
  if (draw_ == Draw::kLetter) {
    afterLetter_ = next;
  } else {
    draw_ = next;
  }
}

void PageDrawer::FillStep() noexcept {
  const std::uint64_t began = clock_.NowUs();
  if (letterGlyph_ >= letter_.glyphs) {
    LogLine line;
    line.Text("book: a drop cap beside ")
        .Number(letter_.lines)
        .Text(" lines, ")
        .Number(letter_.ink)
        .Text(" pixels across at ")
        .Number(static_cast<std::uint32_t>(letter_.size / draw::kFixedOne))
        .Text(" to the em: filled in ")
        .Number(fillUs_)
        .Text(" us");
    stream_.SendText(line.View());
    draw_ = afterLetter_;
    return;
  }
  if (!filling_) {
    const std::span<std::uint8_t> room(own_.data() + ownAt_, own_.size() - ownAt_);
    const draw::LetterStatus status =
        painter_->Begin(letter_.glyph[letterGlyph_], letter_.face.Units(), letter_.size, room);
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
      panel_->PlaceOwn(ownAt_, measures.width, measures.height, letterLeft_ + letter_.pen[letterGlyph_] + measures.left,
                       letterBaseline_ - measures.top);
      ownAt_ += static_cast<std::uint32_t>(draw::PictureBytes(measures.width, measures.height));
    }
    ++letterGlyph_;
  }
  fillUs_ += clock_.NowUs() - began;
}

void PageDrawer::Feed(std::string_view text) noexcept {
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
    placer_.Add(text.substr(0, take), style_, marks_);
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
  const bool beside = line.beside != 0 && dropped_;
  if (beside) {
    available = std::max<std::int32_t>(place_.restWidth - droppedWidth_, 0);
    pen = margin_ + place_.restLeft + (head_.style.direction != 0 ? 0 : droppedWidth_);
  }
  if (line.room != 0) {
    // In a row of a table laid out side by side: within its cell's columns,
    // with the first line narrower by as much as the block's first line is.
    const std::int32_t indent = first ? std::max<std::int32_t>(place_.restWidth - place_.firstWidth, 0) : 0;
    available = std::max<std::int32_t>((line.room / layout::FaceMeasure::kUnitsToAPixel) - indent, 0);
    pen = margin_ + (line.left / layout::FaceMeasure::kUnitsToAPixel) + (head_.style.direction != 0 ? 0 : indent);
  }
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
  baseline_ = top_ + static_cast<std::int32_t>(top) + setting_.Baseline(head_, beside ? lineHeight_ : line.height);
  if (first && line.room == 0 && (head_.style.has & epub::kBlockMarker) != 0) {
    PlaceMarkers();
  }
  if (head_.kind == std::to_underlying(epub::SegmentBlockKind::kRule)) {
    PlaceRule(line, top);
  }
  placer_.Begin(*this, pen, spread, line.spaces);
  lineOpen_ = true;
}

void PageDrawer::PlaceMarkers() noexcept {
  std::array<layout::ListMarker, layout::kMostMarkers> markers;
  const std::size_t count = setting_.Markers(head_, ownStyle_, markers);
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
  if (!setting_.Rule(head_, line.height, line.left, line.room, rule)) {
    return;
  }
  if (!PlaceInk(margin_ + rule.left, top_ + static_cast<std::int32_t>(top) + rule.top, rule.width, rule.thickness)) {
    ++left_.rules;
  }
}

bool PageDrawer::PlaceInk(std::int32_t left, std::int32_t top, std::uint32_t width, std::uint8_t thickness) noexcept {
  if (width == 0 || thickness == 0) {
    return true;
  }
  // The page's strip: solid ink, as wide as a picture can be, and as thick as
  // the thickest line requested so far. A thinner or shorter piece of it is
  // solid ink as well: its first bytes, read as a picture of that size.
  if (thickness > inkThickness_) {
    const std::size_t bytes = draw::PictureBytes(UINT8_MAX, thickness);
    if (ownAt_ + bytes > own_.size()) {
      return false;
    }
    std::fill_n(own_.data() + ownAt_, bytes, std::uint8_t{0xFF});
    inkAt_ = ownAt_;
    inkThickness_ = thickness;
    ownAt_ += static_cast<std::uint32_t>(bytes);
  }
  // The drawer places it along the line as many times as the line needs, and
  // the last piece where the line ends, over the piece before.
  const auto piece = static_cast<std::uint8_t>(std::min<std::uint32_t>(width, UINT8_MAX));
  for (std::uint32_t done = 0; done < width; done += piece) {
    const std::uint32_t at = std::min<std::uint32_t>(done, width - piece);
    panel_->PlaceOwn(inkAt_, piece, thickness, left + static_cast<std::int32_t>(at), top);
  }
  return true;
}

void PageDrawer::CloseLine(const ChapterLine& line) noexcept {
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
  if (line.to <= line.from || thickness == 0) {
    return;
  }
  if (!PlaceInk(line.from, baseline_ - line.rise - top, static_cast<std::uint32_t>(line.to - line.from),
                static_cast<std::uint8_t>(std::min<std::uint16_t>(thickness, UINT8_MAX)))) {
    ++left_.lines;
  }
}

void PageDrawer::OnGlyph(const draw::Glyph& glyph, std::int32_t pen, std::int32_t rise) noexcept {
  panel_->Place(glyph, pen, baseline_ - rise);
}

void PageDrawer::PlacePicture(const epub::SegmentItem& item) noexcept {
  // It is one character of the block, as the pager counted it.
  const std::uint32_t at = characters_++;
  if (lineAt_ >= lines_.size() || lines_[lineAt_].block != block_ || lines_[lineAt_].begin > at) {
    return;  // Its line is above the page.
  }
  const ChapterLine& line = lines_[lineAt_];
  if (!lineOpen_) {
    OpenLine(line);
  }
  // As high as its line, which the pager made as high as the picture, and
  // as wide as that makes it.
  epub::SegmentPicture sized;
  bool found = false;
  const bool known = item.picture != epub::kSegmentNoPicture &&
                     reader_->ReadPicture(item.picture, sized, found) == epub::SegmentStatus::kOk && found &&
                     sized.sized && sized.width != 0 && sized.height != 0;
  const bool first = line.Is(layout::kLineFirst);
  std::int32_t available = std::max<std::int32_t>(first ? place_.firstWidth : place_.restWidth, 1);
  std::int32_t left = margin_ + (first ? place_.firstLeft : place_.restLeft);
  if (line.room != 0) {
    // In a row of a table laid out side by side: within its cell's columns.
    const std::int32_t indent = first ? std::max<std::int32_t>(place_.restWidth - place_.firstWidth, 0) : 0;
    available = std::max<std::int32_t>((line.room / layout::FaceMeasure::kUnitsToAPixel) - indent, 1);
    left = margin_ + (line.left / layout::FaceMeasure::kUnitsToAPixel) + (head_.style.direction != 0 ? 0 : indent);
  }
  std::uint32_t height = line.height;
  std::uint32_t width = 0;
  if (known) {
    width = static_cast<std::uint32_t>(((std::uint64_t{sized.width} * height) + (sized.height / 2U)) / sized.height);
    if (line.room != 0 && width > static_cast<std::uint32_t>(available)) {
      // Wider than its cell: as wide as the cell, with its height reduced in
      // proportion, at the top of its line.
      width = static_cast<std::uint32_t>(available);
      height = std::max<std::uint32_t>(
          static_cast<std::uint32_t>(((std::uint64_t{sized.height} * width) + (sized.width / 2U)) / sized.width), 1);
    }
    width = std::clamp<std::uint32_t>(width, 1, static_cast<std::uint32_t>(available));
  }
  if (!known || height == 0 || height > 65535) {
    ++left_.pictures;
  } else {
    // Aligned across as the block's lines are. In a justified block, the drawer
    // places it where the lines start.
    const auto over = static_cast<std::int32_t>(static_cast<std::uint32_t>(available) - width);
    std::int32_t x = left;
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
