#pragma once

#include <cstdint>

#include "ui/glyph_panel.h"
#include "ui/screen_text.h"

namespace bn::ui {

// The look of the reader's own pages: the styles of their text, and every size
// and gap of their parts (ui/page_parts.h), in pixels. A change to a size here
// changes it on every page. docs/page-parts.md (The look) explains more.
//
// Each measure follows from the height of a line of the page's text or of its
// title, and those heights follow from the width of the page. A page therefore
// has the same proportions on every panel.
struct PageLook {
  // The sizes of a page's text and of its title, in thousandths of the page's
  // width.
  static constexpr std::int32_t kTextSize = 46;
  static constexpr std::int32_t kTitleSize = 54;
  // The ink of a line between two rows, and between two hints. Every other line
  // between parts is black.
  static constexpr std::uint8_t kRowLineInk = 1;
  static constexpr std::uint8_t kHintLineInk = 2;
  // The ink of the part of a row's bar that is not black.
  static constexpr std::uint8_t kBarRestInk = 1;
  // The ink of the line around a row's picture.
  static constexpr std::uint8_t kFrameInk = 1;
  // The ratio of the width to the height of the space for a row's picture. Most
  // book covers have this ratio. The space is as high as the row's content.
  static constexpr std::int32_t kPictureWide = 2;
  static constexpr std::int32_t kPictureHigh = 3;

  // The styles of the title, of a row's text, and of bold text, such as a
  // chosen option.
  struct Styles {
    ScreenText::Style title;
    ScreenText::Style plain;
    ScreenText::Style bold;
    std::uint16_t textSize = 0;  // The size of `plain` and `bold`, in pixels.
  };

  // For a page of `panel`, in the faces that `screenText` chooses.
  PageLook(const GlyphPanel& panel, ScreenText& screenText, std::uint16_t margin) noexcept;
  // For a page of `width` by `height` pixels with text in `styles`.
  PageLook(const Styles& styles, std::int32_t width, std::int32_t height, std::uint16_t margin) noexcept;

  Styles styles;
  std::int32_t width;
  std::int32_t height;
  // The height of a line of the page's text, and of its title.
  std::int32_t text;
  std::int32_t title;

  // The horizontal space for the page's text: `margin` from each side, or two
  // thirds of a line's height if that is more.
  ScreenText::Room across;
  // The thickness of a line between two parts, and of a more prominent line:
  // below a title, above the hints, and around the marked row.
  std::int32_t thin;
  std::int32_t thick;
  // The space at the bottom of the page, below a note's text or a sample.
  std::int32_t footSpace;

  // The tabs: the space above and below their names, and the least space from a
  // name to either side of its tab.
  std::int32_t tabPad;
  std::int32_t besideTab;

  // The space above a title bar's text, and from the text to the line below it.
  // Then the same two for a heading.
  std::int32_t aboveTitle;
  std::int32_t belowTitle;
  std::int32_t aboveHeading;
  std::int32_t belowHeading;
  // The detail at the right of a title, such as Back: the least space between
  // the title and the detail, and from the detail's baseline to its underline.
  std::int32_t besideDetail;
  std::int32_t belowDetail;

  // A row: the space above and below its content, and the least height of a row
  // that a finger chooses, with the line below it. Then the least space between
  // the label and the value or the switch, and the space from the value to the
  // mark of a row that opens something. Last, the indentation for each level of
  // nesting.
  std::int32_t rowPad;
  std::int32_t touchRow;
  std::int32_t besideValue;
  std::int32_t besideOpens;
  std::int32_t indent;
  // A row's switch: its width, its height, and the gap between its edge and its
  // knob.
  std::int32_t switchWidth;
  std::int32_t switchHeight;
  std::int32_t aroundKnob;
  // The space above the bar below a row's text, and the height of the bar.
  std::int32_t aboveBar;
  std::int32_t barHeight;
  // The space from the picture at a row's start to its text.
  std::int32_t besidePicture;

  // A slider: the space above the knob, the knob's height and half its width,
  // and the thickness of the track before the knob.
  std::int32_t aboveKnob;
  std::int32_t knobHeight;
  std::int32_t knobHalf;
  std::int32_t filled;
  // The boxes of the minus and the plus beside a slider, and the space from
  // each to the track. Then half the length and half the thickness of the
  // strokes of the signs in them, and the shortest track for which a slider has
  // the boxes.
  std::int32_t stepWidth;
  std::int32_t stepHeight;
  std::int32_t besideStep;
  std::int32_t signArm;
  std::int32_t signHalf;
  std::int32_t leastTrack;

  // The foot of a long list: the space above and below its text, on a device
  // with buttons and for a finger. Then the least space between two texts in
  // the foot.
  std::int32_t footPad;
  std::int32_t touchFootPad;
  std::int32_t besideFootText;

  // The space above and below a hint.
  std::int32_t hintPad;
  // The space above a note's text, a sample, and the text of a band.
  std::int32_t aboveNoteText;
  std::int32_t aboveSample;
  std::int32_t aboveBandText;
};

}  // namespace bn::ui
