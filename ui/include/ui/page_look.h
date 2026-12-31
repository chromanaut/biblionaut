#pragma once

#include <cstdint>

#include "ui/glyph_panel.h"
#include "ui/screen_text.h"

namespace bn::ui {

// How the reader's own pages look: the styles of their text, and every size and
// gap of their parts (ui/page_parts.h), each with a name. This is the one
// place that states them, so a change to a size here changes it in every list,
// page of controls and note.
//
// Each measure follows from the height of a line of the page's text or of its
// title, and those follow from the page's width. So a page looks the same on
// every panel, whatever the density of its pixels.
struct PageLook {
  // The sizes of a page's text and of its title, in thousandths of the page's
  // width: 22 and 26 pixels on an X4's page. The devices' panels are about as
  // wide as each other, so the text is about the same size on each.
  static constexpr std::int32_t kTextSize = 46;
  static constexpr std::int32_t kTitleSize = 54;
  // The level of ink of a line between two rows, and between two hints. Every
  // other line is black.
  static constexpr std::uint8_t kRowLineInk = 1;
  static constexpr std::uint8_t kHintLineInk = 2;
  // And of the rest of a row's bar, whose first part is black.
  static constexpr std::uint8_t kBarRestInk = 1;
  // And of the line around a row's picture, or around its room until it is ready.
  static constexpr std::uint8_t kFrameInk = 1;
  // A row's room for a picture is as tall as the row's content. These are its
  // width and its height in parts, the proportions of most books' covers.
  static constexpr std::int32_t kPictureWide = 2;
  static constexpr std::int32_t kPictureHigh = 3;

  // The styles of a page's text: how the title, a row's text and an option in
  // force look.
  struct Styles {
    ScreenText::Style title;
    ScreenText::Style plain;
    ScreenText::Style bold;
    std::uint16_t textSize = 0;  // The size of the last two, in pixels.
  };

  // The look of the page that `panel` holds, in the faces that `screenText` has.
  PageLook(const GlyphPanel& panel, ScreenText& screenText, std::uint16_t margin) noexcept;
  // The look of a page `width` by `height` whose text is in `styles`.
  PageLook(const Styles& styles, std::int32_t width, std::int32_t height, std::uint16_t margin) noexcept;

  Styles styles;
  std::int32_t width;
  std::int32_t height;
  // The height of a line of the page's text, and of its title.
  std::int32_t text;
  std::int32_t title;

  // Where the page's text goes across it: `margin` from each side, or two
  // thirds of a line where that is more.
  ScreenText::Room across;
  // A line between two parts, and one that stands out: under a title, above
  // the hints, and around the marked row.
  std::int32_t thin;
  std::int32_t thick;
  // The space at the page's foot below a note's text or a sample.
  std::int32_t footSpace;

  // The tabs: the space above and below their names, and the least space from a
  // name to either side of its tab.
  std::int32_t tabPad;
  std::int32_t besideTab;

  // The title bar: the space above the title, and from the title to the line
  // under the bar. The same two of a heading.
  std::int32_t aboveTitle;
  std::int32_t belowTitle;
  std::int32_t aboveHeading;
  std::int32_t belowHeading;
  // The detail at the right of either, such as Back: the least space from the
  // title to it, and how far the line under it is below its baseline.
  std::int32_t besideDetail;
  std::int32_t belowDetail;

  // A row: the space above and below its text; the least height of one that a
  // finger chooses, with the line under it; the least space from its label to its
  // value, and from its value to the mark of a row that opens something; and what
  // each level of nesting indents it by.
  std::int32_t rowPad;
  std::int32_t touchRow;
  std::int32_t besideValue;
  std::int32_t besideOpens;
  std::int32_t indent;
  // The bar under a row's text: the space from the text to it, and its height.
  std::int32_t aboveBar;
  std::int32_t barHeight;
  // The space from the picture at a row's start to its text.
  std::int32_t besidePicture;

  // A slider: the space from the row's text to the knob, the knob's height and
  // half its width, and how thick the track is before the knob.
  std::int32_t aboveKnob;
  std::int32_t knobHeight;
  std::int32_t knobHalf;
  std::int32_t filled;
  // The boxes of its minus and its plus, the space from each to the track, how
  // far the sign in it reaches from the box's middle, and half the sign's
  // stroke; and the shortest track that has them beside it.
  std::int32_t stepWidth;
  std::int32_t stepHeight;
  std::int32_t besideStep;
  std::int32_t signArm;
  std::int32_t signHalf;
  std::int32_t leastTrack;

  // The foot of a long list: the space above and below its text, for buttons
  // and for a finger, and the least space between two of its texts.
  std::int32_t footPad;
  std::int32_t touchFootPad;
  std::int32_t besideFootText;

  // The space above and below a hint.
  std::int32_t hintPad;
  // The space from the line under a note's title to its text, from the last
  // row to a sample, and from the top of a band to its text.
  std::int32_t aboveNoteText;
  std::int32_t aboveSample;
  std::int32_t aboveBandText;
};

}  // namespace bn::ui
