#include "ui/screen_text.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "core/utf8.h"
#include "draw/font.h"
#include "epub/css.h"
#include "epub/segment.h"
#include "layout/book_shaper.h"

namespace bn::ui {

namespace {

// Returns the position of the first character from `at` on that is not a space.
std::size_t SkipSpaces(std::string_view text, std::size_t at) noexcept {
  while (at < text.size() && text[at] == ' ') {
    ++at;
  }
  return at;
}

}  // namespace

ScreenText::Room ScreenText::Room::InBand(const GlyphPanel& panel, std::int32_t top,
                                          std::int32_t height) const noexcept {
  const std::int32_t inset = panel.SafeHorizontalInset(top, height);
  return {.left = std::max(left, inset), .right = std::min(right, panel.PageWidth() - inset)};
}

ScreenText::Room ScreenText::Room::Middle(std::int32_t pageWidth) const noexcept {
  const std::int32_t middle = pageWidth / 2;
  const std::int32_t half = std::max<std::int32_t>(std::min(middle - left, right - middle), 0);
  return {.left = middle - half, .right = middle + half};
}

ScreenText::ScreenText(layout::FaceSetting& setting, layout::FaceMeasure& measure) noexcept
    : setting_(setting), measure_(measure), placer_(measure) {}

ScreenText::Style ScreenText::StyleAt(std::uint16_t size, Weight weight, Slant slant) noexcept {
  std::uint8_t style = 0;
  if (weight == Weight::kBold) {
    style |= draw::kBold;
  }
  if (slant == Slant::kItalic) {
    style |= draw::kItalic;
  }
  const auto family =
      setting_.Catalog().NearestSize({kInterface, 0}, 1) != 0 ? kInterface : draw::FamilyId{draw::FaceRole::kSans};
  const layout::FaceSetting::FaceLine line = setting_.LineIn(family, style, size);
  return {.number = line.style, .lineHeight = line.lineHeight, .baseline = line.baseline};
}

ScreenText::Style ScreenText::PageChromeStyle() noexcept {
  if (const auto size = setting_.Catalog().NearestSize({kInterface, 0}, 1); size != 0) {
    return StyleAt(size, Weight::kRegular);
  }
  const std::span<const std::uint16_t> sizes = setting_.Steps();
  return ReadingStyleAt(sizes.empty() ? setting_.Size() : sizes.front());
}

ScreenText::Style ScreenText::ReadingStyleAt(std::uint16_t size) noexcept {
  // A paragraph without styles. Its size is in thousandths of the reader's
  // size.
  epub::SegmentBlock head;
  if (const std::uint32_t reading = setting_.Size(); reading != 0) {
    head.style.size = static_cast<std::uint16_t>(
        std::min<std::uint32_t>(((std::uint32_t{size} * 1000) + (reading / 2)) / reading, UINT16_MAX));
  }
  layout::BlockMeasures measures;
  setting_.MeasureBlock(head, measures);
  // Describe the font as unknown, because the setting then always uses the
  // typeface that the reader chose. If the text named no font, the setting
  // would use the other typeface in a book whose body is in a sans.
  epub::RunStyle run;
  run.familyClass = std::to_underlying(epub::CssFamilyClass::kOther);
  layout::RunMeasures of;
  setting_.MeasureRun(head, run, of);
  return {.number = of.style,
          .lineHeight = std::max<std::int32_t>(measures.lineHeight, 1),
          .baseline = setting_.Baseline(head, measures.lineHeight)};
}

void ScreenText::Label(std::string_view text, const Style& style, std::int32_t pen) noexcept {
  auto* shaper = measure_.Shaper();
  const auto parts = shaper ? shaper->InterfaceLine(text) : std::span<const layout::BookShaper::Fragment>{};
  const auto place = [&](std::string_view run) {
    placer_.Begin(*this, pen, 0, 0);
    placer_.Add(run, style.number);
    pen = placer_.End(false);
  };
  // The line placer chooses the face of a run by its first character. Split the
  // run where the interface face starts or stops having the characters, so that
  // the other stretches get a reading face (FaceMeasure::ForText()).
  const auto plain = [&](std::string_view run) {
    const auto face = measure_.FaceOf(style.number);
    if (!measure_.RunFaces() || face.Role() != draw::FaceRole::kUi || measure_.FallbackOf(style.number).Valid()) {
      place(run);
      return;
    }
    std::size_t begin = 0;
    bool missing = false;
    for (std::size_t at = 0; at < run.size();) {
      const auto ch = core::CharacterAt(run, at);
      draw::Glyph glyph;
      const bool other = ch.codePoint >= 128 && !face.Find(ch.codePoint, glyph);
      if (other != missing) {
        if (at != begin) {
          place(run.substr(begin, at - begin));
        }
        begin = at;
        missing = other;
      }
      at += ch.bytes;
    }
    place(run.substr(begin));
  };
  if (parts.empty()) {
    plain(text);
    return;
  }
  // Shape only the words that need it, and keep the interface face for the
  // rest. The parts are in visual order, both for measuring and for drawing.
  const auto size = measure_.FaceOf(style.number).Size();
  for (const auto& part : parts) {
    if (part.style != 0) {
      const auto word = shaper->Shape(part.text, 0, {kInterface}, size, panel_ != nullptr);
      if (word.ready && (!panel_ || !word.ink.empty())) {
        for (const auto& placed : word.ink) {
          OnGlyph(placed.glyph, pen + placed.x, placed.y);
        }
        pen += word.pixels;
        reach_ = std::max(reach_, pen);
        continue;
      }
    }
    plain(part.text);
  }
}

std::int32_t ScreenText::Width(std::string_view text, const Style& style) noexcept {
  panel_ = nullptr;
  reach_ = 0;
  Label(text, style, 0);
  return reach_;
}

ScreenText::Room ScreenText::Place(GlyphPanel& panel, std::string_view text, const Style& style, Room room,
                                   std::int32_t top, Align align) noexcept {
  std::int32_t pen = room.left;
  if (align != Align::kLeft) {
    const std::int32_t over = std::max<std::int32_t>(room.right - room.left - Width(text, style), 0);
    pen += align == Align::kRight ? over : over / 2;
  }
  panel_ = &panel;
  baseline_ = top + style.baseline;
  right_ = room.right;
  reach_ = pen;
  Label(text, style, pen);
  panel_ = nullptr;
  return {.left = pen, .right = reach_};
}

ScreenText::Room ScreenText::PlaceShortened(GlyphPanel& panel, std::string_view text, const Style& style, Room room,
                                            std::int32_t top, Align align) noexcept {
  return Place(panel, Shortened(text, style, room.right - room.left), style, room, top, align);
}

std::int32_t ScreenText::PlaceLines(GlyphPanel& panel, std::string_view text, const Style& style, Room room,
                                    std::int32_t top, std::int32_t bottom, Align align) noexcept {
  std::int32_t lines = 0;
  std::size_t at = SkipSpaces(text, 0);
  while (at < text.size() && top + style.lineHeight <= bottom) {
    const Room line = room.InBand(panel, top, style.lineHeight);
    const std::size_t end = LineEnd(text, at, style, line.right - line.left);
    static_cast<void>(Place(panel, text.substr(at, end - at), style, line, top, align));
    ++lines;
    top += style.lineHeight;
    at = SkipSpaces(text, end);
  }
  return lines;
}

void ScreenText::PlaceParagraph(GlyphPanel& panel, std::string_view text, const PageSetter& page, Room room,
                                std::int32_t top, std::int32_t bottom) noexcept {
  epub::SegmentBlock block;
  block.kind = std::to_underlying(epub::SegmentBlockKind::kParagraph);
  layout::BlockMeasures measures;
  setting_.MeasureBlock(block, measures);
  Style style;
  if (setting_.BodySizes().Valid() && setting_.MeasureParagraph(block, text, style.number, measures)) {
    style.lineHeight = measures.lineHeight;
    style.baseline = setting_.Baseline(block, measures.lineHeight, style.number);
  } else {
    style = ReadingStyle();
  }
  // The setter uses one width for all lines, so find the narrowest place among
  // them. Leave out the space below the last complete line.
  const std::int32_t lines = (bottom - top) / style.lineHeight;
  if (lines <= 0) {
    return;
  }
  const Room preview = room.InBand(panel, top, lines * style.lineHeight);
  const std::int32_t width =
      std::max<std::int32_t>(preview.right - preview.left, 0) * layout::FaceMeasure::kUnitsToAPixel;
  const layout::ParagraphSettings settings{
      .widths = {.first = {}, .rest = static_cast<std::uint16_t>(std::min<std::int32_t>(width, UINT16_MAX))},
      .hyphenPenalty = measures.hyphenPenalty,
      .hyphenCosts = measures.hyphenCosts};
  if (page.setter == nullptr || page.setter->Begin(settings, measure_, *this) != layout::ParagraphStatus::kOk) {
    PlaceLines(panel, text, style, room, top, bottom);
    return;
  }
  paragraph_ = text;
  paragraphStyle_ = style;
  paragraphRoom_ = preview;
  paragraphTop_ = top;
  paragraphBottom_ = bottom;
  paragraphJustified_ = setting_.PlaceOf(block).align == layout::LineAlign::kJustified;
  panel_ = &panel;
  // The setter fits a line by the advances of its glyphs, so the bitmap of the
  // last glyph may extend past the room, as it may on a book's page. Do not
  // leave that glyph out.
  right_ = panel.PageWidth();
  // Let the font source measure the letters of the sample together.
  setting_.Prefetch(text, style.number);
  page.setter->UseHyphenator(page.hyphenator);
  for (std::string_view rest = text; !rest.empty();) {
    rest.remove_prefix(page.setter->AddText(rest, style.number));
  }
  while (!page.setter->Finish()) {
  }
  panel_ = nullptr;
}

void ScreenText::OnLine(const layout::TextLine& line) noexcept {
  if (paragraphTop_ + paragraphStyle_.lineHeight > paragraphBottom_) {
    return;
  }
  // Justify as the page drawer does: the leftover space goes between the words,
  // except on the last line of the paragraph.
  const auto width = static_cast<std::int32_t>(line.width / layout::FaceMeasure::kUnitsToAPixel);
  const std::int32_t over = std::max<std::int32_t>(paragraphRoom_.right - paragraphRoom_.left - width, 0);
  const bool spread = paragraphJustified_ && !line.last && !line.overfull && line.spaces > 0;
  baseline_ = paragraphTop_ + paragraphStyle_.baseline;
  placer_.Begin(*this, paragraphRoom_.left, spread ? static_cast<std::uint32_t>(over) : 0, line.spaces);
  placer_.Add(paragraph_.substr(line.begin, line.end - line.begin), paragraphStyle_.number);
  placer_.End(line.hyphen);
  paragraphTop_ += paragraphStyle_.lineHeight;
}

std::int32_t ScreenText::CountLines(std::string_view text, const Style& style, Room room) noexcept {
  std::int32_t lines = 0;
  for (std::size_t at = SkipSpaces(text, 0); at < text.size(); ++lines) {
    at = SkipSpaces(text, LineEnd(text, at, style, room.right - room.left));
  }
  return lines;
}

std::size_t ScreenText::LineEnd(std::string_view text, std::size_t at, const Style& style,
                                std::int32_t width) noexcept {
  std::size_t end = std::min(text.find(' ', at), text.size());
  while (end < text.size()) {
    const std::size_t next = std::min(text.find(' ', end + 1), text.size());
    if (Width(text.substr(at, next - at), style) > width) {
      break;
    }
    end = next;
  }
  return end;
}

std::string_view ScreenText::Shortened(std::string_view text, const Style& style, std::int32_t width) noexcept {
  constexpr std::string_view kEllipsis = "\xE2\x80\xA6";
  if (width <= 0) {
    return {};
  }
  if (text.size() <= kMostShortenedBytes && Width(text, style) <= width) {
    return text;
  }
  // `starts` has where each character begins in the first kMostShortenedBytes,
  // and `end` is where the last complete character among them ends.
  std::array<std::uint8_t, kMostShortenedBytes> starts{};
  std::size_t count = 0;
  for (std::size_t at = 0; at < text.size() && at < kMostShortenedBytes; ++at) {
    if ((static_cast<std::uint8_t>(text[at]) & 0xC0U) != 0x80U) {
      starts[count++] = static_cast<std::uint8_t>(at);
    }
  }
  std::size_t end = text.size();
  if (end > kMostShortenedBytes) {
    // Drop the last character, which may end past kMostShortenedBytes.
    end = count > 0 ? starts[--count] : 0;
  }
  // Returns the first `chars` characters without trailing spaces, and the
  // ellipsis.
  const auto cut = [&](std::size_t chars) {
    std::size_t bytes = chars < count ? starts[chars] : end;
    while (bytes > 0 && text[bytes - 1] == ' ') {
      --bytes;
    }
    std::ranges::copy(text.substr(0, bytes), cut_.data());
    std::ranges::copy(kEllipsis, cut_.data() + bytes);
    return std::string_view(cut_.data(), bytes + kEllipsis.size());
  };
  // A binary search for the most characters that fit with the ellipsis, because
  // the width grows with the number of characters.
  std::size_t low = 0;
  std::size_t high = count;
  if (Width(cut(0), style) > width) {
    return {};
  }
  while (low < high) {
    const std::size_t middle = low + ((high - low + 1) / 2);
    if (Width(cut(middle), style) <= width) {
      low = middle;
    } else {
      high = middle - 1;
    }
  }
  return cut(low);
}

void ScreenText::OnGlyph(const draw::Glyph& glyph, std::int32_t pen, std::int32_t rise) noexcept {
  const std::int32_t right = pen + glyph.left + glyph.width;
  reach_ = std::max(reach_, right);
  if (panel_ != nullptr && right <= right_) {
    panel_->Place(glyph, pen, baseline_ - rise);
  }
}

void ScreenText::OnStep(const layout::GlyphSink::Step& /*step*/) noexcept {}

}  // namespace bn::ui
