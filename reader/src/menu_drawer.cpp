#include "reader/menu_drawer.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "epub/segment.h"

namespace bn::reader {

MenuDrawer::MenuDrawer(layout::FaceSetting& setting, layout::FaceMeasure& measure) noexcept
    : setting_(setting), placer_(measure) {}

MenuDrawer::Look MenuDrawer::Begin(GlyphPanel& panel, std::span<std::uint8_t> own, std::uint16_t margin) noexcept {
  panel.Clear();
  Look look = Measure(panel, margin);

  // The strip of solid ink, as thick as the square before the marked item.
  look.box = static_cast<std::uint8_t>(std::clamp<std::int32_t>(look.lineHeight / 3, 2, UINT8_MAX));
  const std::size_t inkBytes = draw::PictureBytes(UINT8_MAX, look.box);
  inkThickness_ = 0;
  if (inkBytes <= own.size()) {
    std::fill_n(own.data(), inkBytes, std::uint8_t{0xFF});
    inkThickness_ = look.box;
  }
  return look;
}

MenuDrawer::Look MenuDrawer::Measure(GlyphPanel& panel, std::uint16_t margin) noexcept {
  panel_ = &panel;
  Look look;
  // Lays out the text as an unstyled paragraph, with the title and the
  // option in force in bold.
  const epub::SegmentBlock head;
  layout::BlockMeasures measures;
  setting_.MeasureBlock(head, measures);
  layout::RunMeasures plain;
  setting_.MeasureRun(head, epub::RunStyle{}, plain);
  epub::RunStyle boldRun;
  boldRun.bits = epub::kTextBold;
  layout::RunMeasures bold;
  setting_.MeasureRun(head, boldRun, bold);
  look.plain = plain.style;
  look.bold = bold.style;
  look.lineHeight = std::max<std::int32_t>(measures.lineHeight, 1);
  look.pitch = look.lineHeight + (look.lineHeight / 2);
  look.below = setting_.Baseline(head, measures.lineHeight);
  look.edge = margin;
  look.width = panel.PageWidth();
  look.height = panel.PageHeight();
  clipRight_ = look.width - look.edge;
  return look;
}

void MenuDrawer::PlaceRule(const Look& look, std::int32_t top) noexcept {
  const auto thickness = static_cast<std::uint8_t>(std::clamp<std::int32_t>(look.lineHeight / 16, 1, 4));
  PlaceInk(look.edge, top + look.lineHeight + (look.lineHeight / 4),
           static_cast<std::uint32_t>(std::max<std::int32_t>(look.width - (2 * look.edge), 1)), thickness);
}

void MenuDrawer::Draw(const Menu& menu, GlyphPanel& panel, std::span<std::uint8_t> own, std::uint16_t margin) noexcept {
  const Look look = Begin(panel, own, margin);
  const MenuSource& source = menu.Source();

  // The title, and a line under it.
  const std::uint16_t list = menu.List();
  PlaceText(source.MenuTitle(list), look.edge, look.edge + look.below, look.bold);
  PlaceRule(look, look.edge);

  // As many of the list's items as there is room for: the window of items
  // that holds the mark.
  const std::int32_t firstTop = look.edge + (2 * look.pitch);
  const auto rows =
      static_cast<std::size_t>(std::max<std::int32_t>((look.height - look.edge - firstTop) / look.pitch, 1));
  const std::size_t count = source.MenuCount(list);
  const std::size_t first = menu.FirstShown(rows);
  for (std::size_t index = first; index < count && index < first + rows; ++index) {
    const std::int32_t top = firstTop + (static_cast<std::int32_t>(index - first) * look.pitch);
    if (index == menu.Mark()) {
      PlaceInk(look.edge, top + ((look.lineHeight - look.box) / 2), look.box, look.box);
    }
    const MenuItem item = source.MenuItemAt(list, index);
    const bool inForce = item.kind == MenuItem::Kind::kOption && item.current;
    PlaceText(source.MenuLabel(list, index), look.edge + look.lineHeight, top + look.below,
              inForce ? look.bold : look.plain);
  }
}

void MenuDrawer::DrawNote(std::string_view title, std::string_view text, GlyphPanel& panel, std::span<std::uint8_t> own,
                          std::uint16_t margin) noexcept {
  const Look look = Begin(panel, own, margin);
  // The lowest a line's top may be, for the whole line to be on the page.
  const std::int32_t lowest = look.height - look.edge - look.lineHeight;
  const std::int32_t titleLines =
      PlaceWrapped(title, look.edge, look.edge + look.below, look.lineHeight, lowest + look.below, look.bold);
  // The text stands as far below the title's last line as a menu's first
  // item does below its title.
  const std::int32_t lastTop = look.edge + (std::max<std::int32_t>(titleLines - 1, 0) * look.lineHeight);
  if (titleLines > 0) {
    PlaceRule(look, lastTop);
  }
  const std::int32_t top = titleLines > 0 ? lastTop + (2 * look.pitch) : look.edge;
  static_cast<void>(PlaceWrapped(text, look.edge, top + look.below, look.lineHeight, lowest + look.below, look.plain));
}

std::int32_t MenuDrawer::DrawCaption(std::string_view text, GlyphPanel& panel, std::span<std::uint8_t> own,
                                     std::uint16_t margin) noexcept {
  const Look look = Begin(panel, own, margin);
  const std::int32_t lines = CountLines(text, look.edge, look.plain);
  const std::int32_t top = look.height - look.edge - (lines * look.lineHeight);
  PlaceCentered(look, text, top, look.plain);
  return top;
}

void MenuDrawer::DrawBand(std::string_view text, GlyphPanel& panel, std::uint16_t margin) noexcept {
  const Look look = Measure(panel, margin);
  const std::int32_t lines = CountLines(text, look.edge, look.bold);
  const std::int32_t top = look.height - look.edge - (lines * look.lineHeight);
  panel.LeaveOutFrom(top - (look.lineHeight / 2));
  PlaceCentered(look, text, top, look.bold);
}

std::size_t MenuDrawer::LineEnd(std::string_view text, std::size_t at, std::int32_t pen, std::uint16_t style) noexcept {
  // The first word, whatever its width, and then each word after it that
  // still fits.
  std::size_t end = text.find(' ', at);
  end = end == std::string_view::npos ? text.size() : end;
  while (end < text.size()) {
    std::size_t next = text.find(' ', end + 1);
    next = next == std::string_view::npos ? text.size() : next;
    if (Reach(text.substr(at, next - at), pen, style) > clipRight_) {
      break;
    }
    end = next;
  }
  return end;
}

std::int32_t MenuDrawer::CountLines(std::string_view text, std::int32_t pen, std::uint16_t style) noexcept {
  std::int32_t lines = 0;
  std::size_t at = 0;
  for (;;) {
    while (at < text.size() && text[at] == ' ') {
      ++at;
    }
    if (at >= text.size()) {
      return lines;
    }
    at = LineEnd(text, at, pen, style);
    ++lines;
  }
}

void MenuDrawer::PlaceCentered(const Look& look, std::string_view text, std::int32_t top,
                               std::uint16_t style) noexcept {
  std::size_t at = 0;
  for (std::int32_t line = 0;; ++line) {
    while (at < text.size() && text[at] == ' ') {
      ++at;
    }
    if (at >= text.size()) {
      return;
    }
    const std::size_t end = LineEnd(text, at, look.edge, style);
    const std::string_view piece = text.substr(at, end - at);
    const std::int32_t width = Reach(piece, 0, style);
    const std::int32_t pen = std::max<std::int32_t>((look.width - width) / 2, look.edge);
    PlaceText(piece, pen, top + (line * look.lineHeight) + look.below, style);
    at = end;
  }
}

std::int32_t MenuDrawer::PlaceWrapped(std::string_view text, std::int32_t pen, std::int32_t baseline, std::int32_t step,
                                      std::int32_t bottom, std::uint16_t style) noexcept {
  std::int32_t lines = 0;
  std::size_t at = 0;
  while (baseline <= bottom) {
    while (at < text.size() && text[at] == ' ') {
      ++at;
    }
    if (at >= text.size()) {
      break;
    }
    const std::size_t end = LineEnd(text, at, pen, style);
    PlaceText(text.substr(at, end - at), pen, baseline, style);
    ++lines;
    at = end;
    baseline += step;
  }
  return lines;
}

std::int32_t MenuDrawer::Reach(std::string_view text, std::int32_t pen, std::uint16_t style) noexcept {
  measuring_ = true;
  reach_ = pen;
  placer_.Begin(*this, pen, 0, 0);
  placer_.Add(text, style);
  placer_.End(false);
  measuring_ = false;
  return reach_;
}

void MenuDrawer::PlaceText(std::string_view text, std::int32_t pen, std::int32_t baseline,
                           std::uint16_t style) noexcept {
  baseline_ = baseline;
  placer_.Begin(*this, pen, 0, 0);
  placer_.Add(text, style);
  placer_.End(false);
}

void MenuDrawer::PlaceInk(std::int32_t left, std::int32_t top, std::uint32_t width, std::uint8_t thickness) noexcept {
  if (width == 0 || thickness == 0 || thickness > inkThickness_) {
    return;
  }
  // A shorter or thinner piece of the strip is just as much ink: the panel
  // reads the strip's first bytes as a picture of that size. The drawer
  // places the piece along the line as many times as it takes, the last
  // piece ending where the line ends and overlapping the one before.
  const auto piece = static_cast<std::uint8_t>(std::min<std::uint32_t>(width, UINT8_MAX));
  for (std::uint32_t done = 0; done < width; done += piece) {
    const std::uint32_t at = std::min<std::uint32_t>(done, width - piece);
    panel_->PlaceOwn(0, piece, thickness, left + static_cast<std::int32_t>(at), top);
  }
}

void MenuDrawer::OnGlyph(const draw::Glyph& glyph, std::int32_t pen, std::int32_t rise) noexcept {
  const std::int32_t right = pen + glyph.left + glyph.width;
  if (measuring_) {
    reach_ = std::max(reach_, right);
    return;
  }
  if (right > clipRight_) {
    return;
  }
  panel_->Place(glyph, pen, baseline_ - rise);
}

void MenuDrawer::OnStep(const layout::GlyphSink::Step& /*step*/) noexcept {}

}  // namespace bn::reader
