#include "reader/menu_drawer.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string_view>
#include <utility>

#include "epub/css.h"
#include "epub/segment.h"

namespace bn::reader {
namespace {

// The words a touch screen's menu shows.
constexpr std::string_view kBackLabel = "Back";
constexpr std::string_view kEarlierLabel = "Previous";
constexpr std::string_view kLaterLabel = "Next";

}  // namespace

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
  // option in force in bold. The text is in a face that nothing is known
  // about, which the setting lays out in the serif or the sans as the reader
  // chose. Text that names no face would be in the other of the two in a book
  // whose body is sans (layout::FaceSetting).
  const epub::SegmentBlock head;
  layout::BlockMeasures measures;
  setting_.MeasureBlock(head, measures);
  epub::RunStyle plainRun;
  plainRun.familyClass = std::to_underlying(epub::CssFamilyClass::kOther);
  layout::RunMeasures plain;
  setting_.MeasureRun(head, plainRun, plain);
  epub::RunStyle boldRun = plainRun;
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

MenuDrawer::Spots MenuDrawer::Draw(const Menu& menu, GlyphPanel& panel, std::span<std::uint8_t> own,
                                   std::uint16_t margin, bool touch) noexcept {
  const Look look = Begin(panel, own, margin);
  const MenuSource& source = menu.Source();
  const std::uint16_t list = menu.List();
  Spots spots;
  spots.list = list;
  spots.depth = menu.Depth();
  spots.width = look.width;
  spots.pitch = look.pitch;
  // Half the space between the text of two rows.
  const std::int32_t halfGap = (look.pitch - look.lineHeight) / 2;
  // Where the list's text ends.
  const std::int32_t listBottom = look.height - look.edge;

  spots.back = PlaceTitleBar(look, source.MenuTitle(list), touch);

  // As many of the list's items as there is room for: the window of items
  // that holds the mark. On a touch screen, a list longer than that gives
  // up the last row to the foot.
  const std::int32_t firstTop = look.edge + (2 * look.pitch);
  const auto fit = static_cast<std::size_t>(std::max<std::int32_t>((listBottom - firstTop) / look.pitch, 1));
  const std::size_t count = source.MenuCount(list);
  const bool foot = touch && count > fit && fit > 1;
  const std::size_t rows = foot ? fit - 1 : fit;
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
  spots.rowsTop = firstTop - halfGap;
  spots.first = first;
  spots.shown = first < count ? std::min<std::size_t>(rows, count - first) : 0;

  // The list's sample, below its items under a line, as far below the line
  // as the first item is below the title's: as many of its lines as the page
  // has room for. A list with a foot leaves no room for it.
  const std::string_view sample = source.MenuSample(list);
  if (!sample.empty() && !foot && spots.shown > 0) {
    const std::int32_t lastTop = firstTop + (static_cast<std::int32_t>(spots.shown - 1) * look.pitch);
    const std::int32_t sampleTop = lastTop + (2 * look.pitch);
    // The lowest a line's top may be, for the whole line to be on the page.
    const std::int32_t lowest = listBottom - look.lineHeight;
    if (sampleTop <= lowest) {
      PlaceRule(look, lastTop);
      static_cast<void>(
          PlaceWrapped(sample, look.edge, sampleTop + look.below, look.lineHeight, lowest + look.below, look.plain));
    }
  }

  // The foot: Previous, which window is shown, and Next. Which window is
  // shown goes in the room between the two, a line height from each, and
  // is left out where it does not fit there.
  if (foot) {
    const std::int32_t footText = listBottom - look.lineHeight;
    const std::int32_t baseline = footText + look.below;
    spots.footTop = footText - halfGap;
    std::int32_t roomLeft = look.edge;
    std::int32_t roomRight = look.width - look.edge;
    if (first > 0) {
      spots.earlier = true;
      spots.earlierFirst = first - rows;
      PlaceText(kEarlierLabel, look.edge, baseline, look.plain);
      roomLeft = Reach(kEarlierLabel, look.edge, look.plain) + look.lineHeight;
    }
    if (first + rows < count) {
      spots.later = true;
      spots.laterFirst = first + rows;
      const std::int32_t laterLeft = look.width - look.edge - Reach(kLaterLabel, 0, look.plain);
      PlaceText(kLaterLabel, laterLeft, baseline, look.plain);
      roomRight = laterLeft - look.lineHeight;
    }
    std::array<char, 48> which{};
    std::snprintf(which.data(), which.size(), "%zu of %zu", (first / rows) + 1, (count + rows - 1) / rows);
    const std::string_view text(which.data());
    const std::int32_t middle = look.width / 2;
    const std::int32_t half = std::min<std::int32_t>(middle - roomLeft, roomRight - middle);
    if (Reach(text, 0, look.plain) <= 2 * half) {
      PlaceMiddle(text, roomLeft, roomRight, baseline, look.plain);
    }
  }
  return spots;
}

bool MenuDrawer::PlaceTitleBar(const Look& look, std::string_view title, bool touch) noexcept {
  // The title, after Back at the right of the bar on a touch screen, and a
  // line under it.
  if (touch) {
    const std::int32_t backLeft = look.width - look.edge - Reach(kBackLabel, 0, look.bold);
    PlaceText(kBackLabel, backLeft, look.edge + look.below, look.bold);
    clipRight_ = std::max<std::int32_t>(backLeft - look.lineHeight, look.edge);
  }
  PlaceText(title, look.edge, look.edge + look.below, look.bold);
  clipRight_ = look.width - look.edge;
  PlaceRule(look, look.edge);
  return touch;
}

ControlSpots MenuDrawer::DrawControls(std::string_view title, std::span<const ControlRow> rows, std::size_t mark,
                                      GlyphPanel& panel, std::span<std::uint8_t> own, std::uint16_t margin,
                                      bool touch) noexcept {
  const Look look = Begin(panel, own, margin);
  ControlSpots spots;
  spots.width = look.width;
  spots.back = PlaceTitleBar(look, title, touch);
  // Half the space between the text of two rows of a list.
  const std::int32_t halfGap = (look.pitch - look.lineHeight) / 2;
  const std::int32_t firstTop = look.edge + (2 * look.pitch);
  spots.barBottom = firstTop - halfGap;
  // Each slider takes three rows of a list: its line of text, its track,
  // and the space after them.
  const std::int32_t rowPitch = 3 * look.pitch;
  // The track: a thin line, thick up to the knob, which is twice as wide as
  // the strip is thick and a line tall, centered on the value.
  const auto thin = static_cast<std::uint8_t>(std::max<std::int32_t>(look.box / 3, 1));
  const std::int32_t knobHalf = look.box;
  const std::int32_t from = look.edge + look.lineHeight;
  const std::int32_t to = std::max<std::int32_t>(look.width - look.edge - knobHalf, from + 1);
  for (std::size_t index = 0; index < rows.size() && index < ControlSpots::kMostSliders; ++index) {
    const ControlRow& row = rows[index];
    const std::int32_t top = firstTop + (static_cast<std::int32_t>(index) * rowPitch);
    if (top + look.pitch + look.lineHeight > look.height - look.edge) {
      break;  // The row's track would not be on the page.
    }
    const std::int32_t baseline = top + look.below;
    if (index == mark && rows.size() > 1) {
      PlaceInk(look.edge, top + ((look.lineHeight - look.box) / 2), look.box, look.box);
    }
    // The value at the right, and the label in the room before it.
    const std::int32_t textLeft = look.width - look.edge - Reach(row.text, 0, look.plain);
    PlaceText(row.text, textLeft, baseline, look.plain);
    clipRight_ = std::max<std::int32_t>(textLeft - look.lineHeight, from);
    PlaceText(row.label, from, baseline, look.plain);
    clipRight_ = look.width - look.edge;

    const std::int32_t middle = top + look.pitch + (look.lineHeight / 2);
    const std::int32_t most = std::max<std::int32_t>(row.slider.most, 1);
    const std::int32_t value = std::clamp<std::int32_t>(row.slider.value, 0, most);
    const std::int32_t knob = from + static_cast<std::int32_t>((std::int64_t{to - from} * value) / most);
    PlaceInk(from, middle - (thin / 2), static_cast<std::uint32_t>(to - from), thin);
    if (knob > from) {
      PlaceInk(from, middle - (look.box / 2), static_cast<std::uint32_t>(knob - from), look.box);
    }
    const std::int32_t knobTop = middle - (look.lineHeight / 2);
    for (std::int32_t y = knobTop; y < knobTop + look.lineHeight; y += look.box) {
      // The last piece ends where the knob ends, overlapping the one before.
      const std::int32_t at = std::min<std::int32_t>(y, knobTop + look.lineHeight - look.box);
      PlaceInk(knob - knobHalf, at, static_cast<std::uint32_t>(2 * knobHalf), look.box);
    }
    spots.rows[index] = {.top = top - halfGap, .bottom = top - halfGap + rowPitch, .from = from, .to = to};
    spots.count = index + 1;
  }
  return spots;
}

MenuTap MenuDrawer::Spots::At(std::int32_t x, std::int32_t y) const noexcept {
  MenuTap tap;
  tap.list = list;
  tap.depth = depth;
  const bool right = x >= width / 2;
  if (y < rowsTop) {
    if (back && right) {
      tap.kind = MenuTap::Kind::kBack;
    }
    return tap;
  }
  if ((earlier || later) && y >= footTop) {
    if (!right && earlier) {
      tap.kind = MenuTap::Kind::kEarlier;
      tap.index = earlierFirst;
    } else if (right && later) {
      tap.kind = MenuTap::Kind::kLater;
      tap.index = laterFirst;
    }
    return tap;
  }
  const auto row = static_cast<std::size_t>((y - rowsTop) / pitch);
  if (row < shown) {
    tap.kind = MenuTap::Kind::kItem;
    tap.index = first + row;
  }
  return tap;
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

MenuDrawer::Look MenuDrawer::MeasureSmall() noexcept {
  Look look;
  // An unstyled paragraph whose size, as a share of the reader's, is the
  // smallest step's.
  epub::SegmentBlock head;
  const std::span<const std::uint16_t> steps = setting_.Steps();
  const std::uint32_t size = setting_.Size();
  if (!steps.empty() && size != 0) {
    head.style.size = static_cast<std::uint16_t>(
        std::min<std::uint32_t>(((std::uint32_t{steps.front()} * 1000) + (size / 2)) / size, UINT16_MAX));
  }
  layout::BlockMeasures measures;
  setting_.MeasureBlock(head, measures);
  layout::RunMeasures plain;
  setting_.MeasureRun(head, epub::RunStyle{}, plain);
  look.plain = plain.style;
  look.bold = plain.style;
  look.lineHeight = std::max<std::int32_t>(measures.lineHeight, 1);
  look.pitch = look.lineHeight;
  look.below = setting_.Baseline(head, measures.lineHeight);
  return look;
}

std::int32_t MenuDrawer::PageLineRoom() noexcept {
  const Look look = MeasureSmall();
  return look.lineHeight + (look.lineHeight / 3);
}

void MenuDrawer::DrawPageLines(const PageLines& lines, GlyphPanel& panel, std::uint16_t margin) noexcept {
  panel_ = &panel;
  const Look look = MeasureSmall();
  const std::int32_t width = panel.PageWidth();
  const std::int32_t left = margin;
  const std::int32_t right = width - margin;
  clipRight_ = right;

  // The head: the text centered between the margins.
  if (!lines.head.empty()) {
    PlaceMiddle(lines.head, left, right, margin + look.below, look.plain);
  }

  // The foot: the page at the left, the battery at the right, and the
  // chapter's title centered in the room between them.
  const std::int32_t baseline = panel.PageHeight() - margin - look.lineHeight + look.below;
  std::int32_t chapterLeft = left;
  std::int32_t chapterRight = right;
  if (!lines.page.empty()) {
    PlaceText(lines.page, left, baseline, look.plain);
    chapterLeft = Reach(lines.page, left, look.plain) + look.lineHeight;
  }
  if (!lines.battery.empty()) {
    const std::int32_t pen = right - Reach(lines.battery, 0, look.plain);
    PlaceText(lines.battery, pen, baseline, look.plain);
    chapterRight = pen - look.lineHeight;
  }
  if (!lines.chapter.empty()) {
    PlaceMiddle(lines.chapter, chapterLeft, chapterRight, baseline, look.plain);
  }
}

void MenuDrawer::PlaceMiddle(std::string_view text, std::int32_t left, std::int32_t right, std::int32_t baseline,
                             std::uint16_t style) noexcept {
  const std::int32_t middle = panel_->PageWidth() / 2;
  const std::int32_t half = std::min(middle - left, right - middle);
  if (half <= 0) {
    return;
  }
  const std::string_view fitted = Fit(text, 2 * half, style);
  if (fitted.empty()) {
    return;
  }
  PlaceText(fitted, middle - half + (((2 * half) - Reach(fitted, 0, style)) / 2), baseline, style);
}

std::string_view MenuDrawer::Fit(std::string_view text, std::int32_t width, std::uint16_t style) noexcept {
  constexpr std::string_view kEllipsis = "\xE2\x80\xA6";
  if (width <= 0) {
    return {};
  }
  if (text.size() <= kMostLineBytes && Reach(text, 0, style) <= width) {
    return text;
  }
  // Where each character begins, within the first kMostLineBytes; and where
  // the last whole character there ends. A longer text is cut short whether
  // or not it fits.
  std::array<std::uint8_t, kMostLineBytes> starts{};
  std::size_t count = 0;
  for (std::size_t at = 0; at < text.size() && at < kMostLineBytes; ++at) {
    if ((static_cast<std::uint8_t>(text[at]) & 0xC0U) != 0x80U) {
      starts[count++] = static_cast<std::uint8_t>(at);
    }
  }
  std::size_t end = text.size();
  if (end > kMostLineBytes) {
    // The last character that begins in the first kMostLineBytes may end
    // past them.
    end = count > 0 ? starts[--count] : 0;
  }
  // The start of `chars` characters, without its spaces at the end, and the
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
  // The most characters whose start fits with the ellipsis: the width grows
  // with the characters, so a binary search finds it.
  std::size_t low = 0;
  std::size_t high = count;
  if (Reach(cut(0), 0, style) > width) {
    return {};
  }
  while (low < high) {
    const std::size_t middle = low + ((high - low + 1) / 2);
    if (Reach(cut(middle), 0, style) <= width) {
      low = middle;
    } else {
      high = middle - 1;
    }
  }
  return cut(low);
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
