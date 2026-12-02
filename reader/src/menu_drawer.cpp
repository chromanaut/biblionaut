#include "reader/menu_drawer.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "epub/segment.h"

namespace bn::reader {

MenuDrawer::MenuDrawer(layout::FaceSetting& setting, layout::FaceMeasure& measure) noexcept
    : setting_(setting), placer_(measure) {}

void MenuDrawer::Draw(const Menu& menu, GlyphPanel& panel, std::span<std::uint8_t> own, std::uint16_t margin) noexcept {
  panel_ = &panel;
  panel.Clear();
  const MenuSource& source = menu.Source();
  // Its text is set as a paragraph that says nothing of how it is set: the
  // title and the option in force bold.
  const epub::SegmentBlock head;
  layout::BlockMeasures measures;
  setting_.MeasureBlock(head, measures);
  layout::RunMeasures plain;
  setting_.MeasureRun(head, epub::RunStyle{}, plain);
  epub::RunStyle boldRun;
  boldRun.bits = epub::kTextBold;
  layout::RunMeasures bold;
  setting_.MeasureRun(head, boldRun, bold);
  const std::int32_t lineHeight = std::max<std::int32_t>(measures.lineHeight, 1);
  const std::int32_t pitch = lineHeight + (lineHeight / 2);
  const std::int32_t below = setting_.Baseline(head, measures.lineHeight);
  const std::int32_t edge = margin;
  const std::int32_t width = panel.PageWidth();
  const std::int32_t height = panel.PageHeight();
  clipRight_ = width - edge;

  // The strip all ink, as thick as the square before the item marked.
  const auto box = static_cast<std::uint8_t>(std::clamp<std::int32_t>(lineHeight / 3, 2, UINT8_MAX));
  const std::size_t inkBytes = draw::PictureBytes(UINT8_MAX, box);
  inkThickness_ = 0;
  if (inkBytes <= own.size()) {
    std::fill_n(own.data(), inkBytes, std::uint8_t{0xFF});
    inkThickness_ = box;
  }

  // The title, and a line under it.
  const std::uint16_t list = menu.List();
  PlaceText(source.MenuTitle(list), edge, edge + below, bold.style);
  const auto ruleThickness = static_cast<std::uint8_t>(std::clamp<std::int32_t>(lineHeight / 16, 1, 4));
  PlaceInk(edge, edge + lineHeight + (lineHeight / 4),
           static_cast<std::uint32_t>(std::max<std::int32_t>(width - (2 * edge), 1)), ruleThickness);

  // As many of the list's items as there is room for, the window of them
  // that holds the mark.
  const std::int32_t firstTop = edge + (2 * pitch);
  const auto rows = static_cast<std::size_t>(std::max<std::int32_t>((height - edge - firstTop) / pitch, 1));
  const std::size_t count = source.MenuCount(list);
  const std::size_t first = menu.FirstShown(rows);
  for (std::size_t index = first; index < count && index < first + rows; ++index) {
    const std::int32_t top = firstTop + (static_cast<std::int32_t>(index - first) * pitch);
    if (index == menu.Mark()) {
      PlaceInk(edge, top + ((lineHeight - box) / 2), box, box);
    }
    const MenuItem item = source.MenuItemAt(list, index);
    const bool inForce = item.kind == MenuItem::Kind::kOption && item.current;
    PlaceText(source.MenuLabel(list, index), edge + lineHeight, top + below, inForce ? bold.style : plain.style);
  }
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
  // A shorter or thinner piece of the strip is as much ink, its first bytes
  // read as a picture of that size; placed again along the line as many
  // times as it takes, the last where the line ends, over the one before.
  const auto piece = static_cast<std::uint8_t>(std::min<std::uint32_t>(width, UINT8_MAX));
  for (std::uint32_t done = 0; done < width; done += piece) {
    const std::uint32_t at = std::min<std::uint32_t>(done, width - piece);
    panel_->PlaceOwn(0, piece, thickness, left + static_cast<std::int32_t>(at), top);
  }
}

void MenuDrawer::OnGlyph(const draw::Glyph& glyph, std::int32_t pen, std::int32_t rise) noexcept {
  if (pen + glyph.left + glyph.width > clipRight_) {
    return;
  }
  panel_->Place(glyph, pen, baseline_ - rise);
}

void MenuDrawer::OnStep(const layout::GlyphSink::Step& /*step*/) noexcept {}

}  // namespace bn::reader
