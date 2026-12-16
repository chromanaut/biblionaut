#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "draw/font.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "layout/line_placer.h"
#include "reader/controls.h"
#include "reader/glyph_panel.h"
#include "reader/menu.h"

namespace bn::reader {

// Draws the list that a menu (reader/menu.h) shows as a separate page,
// placed in a glyph panel (reader/glyph_panel.h), for any screen that has a
// menu. It also draws a screen's own note, such as why part of a book is
// missing, as a page that looks the same.
//
// The drawer lays out the text as an unstyled paragraph, at the size and in
// the serif or the sans that the reader chose, whatever typeface the open
// book's body is in. It puts the list's title in bold at the top, with a
// line under it, and then as many of the list's items as there is room
// for, a line and a half apart and indented by one line height: the window
// of items that holds the mark (Menu::FirstShown()). It puts a square of
// ink before the marked item, and draws an option in force in bold. It
// cuts off a label too long for the page where the label's next glyph
// would cross the right margin. Below the items of a list that has a
// sample (MenuSource::MenuSample()), it draws a line, and below that the
// sample, broken into lines as a note's text is (below): as far below the
// line as the first item is below the title's, and as many of its lines as
// the page has room for. A list too long for the page has no room for it.
//
// A note has its title in bold at the top, with a line under it, and its
// text below them. The drawer breaks each into lines at its spaces, with as
// many words on a line as fit between the margins, and as many lines as
// the page has room for. It cuts off a word too long for a line by itself
// where the word's next glyph would cross the right margin.
//
// The line and the square are pieces of one strip of solid ink, 255 pixels
// wide and as thick as the square, a few hundred bytes. The drawer makes
// the strip in the bytes the screen provides for the page's own pictures,
// from which the panel places the pieces (GlyphPanel::UseOwnPictures()). If
// there is no room for the strip there, the drawer draws neither the line
// nor the square.
//
// For a touch screen, the drawer also puts the word Back in bold at the
// right of the title bar, and cuts off the title before it. On a list
// longer than the page has room for, it gives up the last row to a foot:
// Previous at its left where a window of items comes before the one shown,
// Next at its right where one comes after it, and between them which window
// is shown ("2 of 5"), where that fits between them. Draw() returns where it
// drew each part (Spots), so the screen can tell what a tap landed on
// (Spots::At()), as the book viewer does once a touch has come.
//
// A page of controls (reader/controls.h) has its title bar as a list does,
// and then a row for each slider, three rows of a list tall: the slider's
// label at its left and its value at its right, on a line, and its track
// below them. The track is a thin line across the page, thick from its
// start to the knob, a block of ink a line tall that stands where the value
// lies along the track. A square of ink stands before the marked slider's
// label where the page has more than one. DrawControls() returns where it
// drew each row and its track (ControlSpots), so the screen can tell which
// slider a finger is on and what value lies under it.
//
// For a screen that the device shows while it sleeps, the drawer also
// places a caption at the foot of an empty page, under which the screen
// places a picture, and a band across the foot of the page the panel holds.
// Each centers its lines between the margins.
//
// For a book's page, the drawer also places a line above the page's text and
// a line below it, in the image's smallest size (PageLines). It cuts a text
// too long for its room short, and ends it with an ellipsis.
//
// The drawer draws a list or a note at once, in one call: a list has only
// as many rows as the page has room for, and each row is one of the
// screen's labels.
class MenuDrawer final : private layout::GlyphSink {
 public:
  // The text of the lines above and below a book's page. Each part may be
  // empty.
  struct PageLines {
    std::string_view head;     // Centered above the page's text.
    std::string_view page;     // At the left below it,
    std::string_view chapter;  // centered,
    std::string_view battery;  // and at the right.
  };
  // The most bytes of a part of PageLines that the drawer reads; it cuts a
  // longer part short.
  static constexpr std::size_t kMostLineBytes = 160;
  // The room for a part that a caller reads out of a book: one byte more than
  // the drawer reads, so that a part that the room cuts short is still longer
  // than kMostLineBytes, and the drawer ends it with an ellipsis.
  static constexpr std::size_t kLinePartRoom = kMostLineBytes + 1;

  // `setting` lays out text as the screen reads it, in the faces that
  // `measure` measures; both must outlast the drawer.
  MenuDrawer(layout::FaceSetting& setting, layout::FaceMeasure& measure) noexcept;

  // Where Draw() drew the parts of a list, in the page's pixels. Each row is
  // a line and a half tall and runs across the whole page: it begins half
  // the space between two rows' text above its text, and ends as far below
  // it. The title bar runs from the top of the page to the top of the first
  // row. The foot of a long list runs from half that space above its text
  // to the bottom of the page.
  struct Spots {
    // The list drawn, and how deep the menu was, which At() puts in each tap.
    std::uint16_t list = 0;
    std::size_t depth = 0;
    // The page's width.
    std::int32_t width = 0;
    // The top of the first row, how tall each row is, which item the first
    // row shows, and how many rows there are.
    std::int32_t rowsTop = 0;
    std::int32_t pitch = 1;
    std::size_t first = 0;
    std::size_t shown = 0;
    // Whether Back is in the title bar.
    bool back = false;
    // The top of the foot, where it has Previous, which shows the window
    // that begins at `earlierFirst`, or Next, which shows the one that begins
    // at `laterFirst`.
    std::int32_t footTop = 0;
    bool earlier = false;
    std::size_t earlierFirst = 0;
    bool later = false;
    std::size_t laterFirst = 0;

    // What a tap at `x` across and `y` down landed on: the right half of the
    // title bar where it has Back, a row, or the left or the right half of
    // the foot where it has Previous or Next there. The tap names the list
    // drawn (MenuTap).
    MenuTap At(std::int32_t x, std::int32_t y) const noexcept;
  };

  // Clears `panel` and draws the list that `menu` shows into it, `margin` in
  // from each edge of its page. Makes the strip of ink in `own`, which must
  // stay unchanged until the panel has shown the page or discarded it. With
  // `touch`, draws Back and the foot of a long list. The menu must be open.
  // Returns where it drew the list's parts.
  Spots Draw(const Menu& menu, GlyphPanel& panel, std::span<std::uint8_t> own, std::uint16_t margin,
             bool touch = false) noexcept;

  // A slider of a page of controls, as the page shows it: its label, its
  // value as the page writes it, and the slider.
  struct ControlRow {
    std::string_view label;
    std::string_view text;
    Slider slider;
  };
  // Clears `panel` and draws a page of controls, `title` and then a row for
  // each of `rows` that fits on the page, at most ControlSpots::kMostSliders,
  // as Draw() does a list: `mark` is the marked row, and with `touch` the
  // title bar has Back. Returns where it drew each row and its track.
  ControlSpots DrawControls(std::string_view title, std::span<const ControlRow> rows, std::size_t mark,
                            GlyphPanel& panel, std::span<std::uint8_t> own, std::uint16_t margin,
                            bool touch = false) noexcept;

  // Draws a note, `title` and then `text`, into `panel` as Draw() does a
  // list.
  void DrawNote(std::string_view title, std::string_view text, GlyphPanel& panel, std::span<std::uint8_t> own,
                std::uint16_t margin) noexcept;

  // Clears `panel` and places `text` at the foot of its page, broken into
  // lines at its spaces and each line centered, the last line's bottom
  // `margin` from the page's bottom. Returns the top of its first line.
  std::int32_t DrawCaption(std::string_view text, GlyphPanel& panel, std::span<std::uint8_t> own,
                           std::uint16_t margin) noexcept;

  // Places `text` in bold in a band across the foot of the page that `panel`
  // holds, its lines placed as DrawCaption() places them. It leaves out of
  // the page whatever reaches the band, which begins half a line above the
  // text (GlyphPanel::LeaveOutFrom()), and keeps the rest of the page as it
  // is. It writes nothing into the page's own pictures, which the page above
  // the band may still use, so it draws no line.
  void DrawBand(std::string_view text, GlyphPanel& panel, std::uint16_t margin) noexcept;

  // The room that a line above or below a book's page takes from the page's
  // text: the height of a line in the image's smallest size, and a third of
  // that between the line and the text. The setting must have chosen the
  // reader's faces.
  std::int32_t PageLineRoom() noexcept;
  // Places `lines` on the page that `panel` holds, keeping the rest of the
  // page as it is: the head line's top `margin` below the page's top, and the
  // foot line's bottom `margin` above its bottom. In the foot, the chapter's
  // title is centered on the page, and cut short where it would come within
  // a line's height of the page or the battery.
  void DrawPageLines(const PageLines& lines, GlyphPanel& panel, std::uint16_t margin) noexcept;

 private:
  // What a page of either kind is drawn with: its text's styles, its
  // measures, and its edges.
  struct Look {
    std::uint16_t plain = 0;
    std::uint16_t bold = 0;
    std::int32_t lineHeight = 1;
    std::int32_t pitch = 1;  // A line and a half.
    std::int32_t below = 0;  // From the top of a line to its baseline.
    std::int32_t edge = 0;
    std::int32_t width = 0;
    std::int32_t height = 0;
    std::uint8_t box = 0;  // The square's side, and the strip's thickness.
  };

  // Clears `panel`, makes the strip of ink in `own` if there is room, and
  // returns how to draw a page.
  Look Begin(GlyphPanel& panel, std::span<std::uint8_t> own, std::uint16_t margin) noexcept;
  // Returns how to draw on the page that `panel` holds, and changes
  // nothing.
  Look Measure(GlyphPanel& panel, std::uint16_t margin) noexcept;
  // The same for text in the image's smallest size, with no panel.
  Look MeasureSmall() noexcept;
  // As much of `text` in `style` as reaches no further than `width` from a
  // pen at 0: all of it if it fits, and otherwise its longest start that
  // fits with an ellipsis after it, without the spaces at the start's end
  // (in cut_). Empty where not even the ellipsis fits.
  std::string_view Fit(std::string_view text, std::int32_t width, std::uint16_t style) noexcept;
  // Places what Fit() keeps of `text`, its baseline at `baseline`, centered
  // on the panel and between `left` and `right`: in the widest room around
  // the panel's middle that reaches neither.
  void PlaceMiddle(std::string_view text, std::int32_t left, std::int32_t right, std::int32_t baseline,
                   std::uint16_t style) noexcept;
  // Where the line of `text` that begins at `at` ends: its first word,
  // whatever its width, and each word after it that still fits between a
  // pen at `pen` and the right margin.
  std::size_t LineEnd(std::string_view text, std::size_t at, std::int32_t pen, std::uint16_t style) noexcept;
  // How many lines LineEnd() breaks `text` into, from a pen at `pen`.
  std::int32_t CountLines(std::string_view text, std::int32_t pen, std::uint16_t style) noexcept;
  // Places the lines of `text`, each centered between the page's edges, the
  // first line's top at `top`.
  void PlaceCentered(const Look& look, std::string_view text, std::int32_t top, std::uint16_t style) noexcept;
  // Places a line under a title whose last line's top is `top`.
  void PlaceRule(const Look& look, std::int32_t top) noexcept;
  // Places a title in bold in the title bar, after Back at the bar's right
  // with `touch`, and a line under it. Returns whether it placed Back.
  bool PlaceTitleBar(const Look& look, std::string_view title, bool touch) noexcept;
  // Places `text` in `style`, its first glyph's pen at `pen` and its
  // baseline at `baseline`: as much of it as fits before the right margin.
  void PlaceText(std::string_view text, std::int32_t pen, std::int32_t baseline, std::uint16_t style) noexcept;
  // Places `text` in `style` broken into lines at its spaces, each line's
  // first glyph's pen at `pen`, the first line's baseline at `baseline` and
  // each `step` below the one before, none whose baseline is below
  // `bottom`. Returns how many lines it placed.
  std::int32_t PlaceWrapped(std::string_view text, std::int32_t pen, std::int32_t baseline, std::int32_t step,
                            std::int32_t bottom, std::uint16_t style) noexcept;
  // How far right the glyphs of `text` in `style` would reach, from a pen
  // at `pen`.
  std::int32_t Reach(std::string_view text, std::int32_t pen, std::uint16_t style) noexcept;
  // Places ink `width` pixels long and `thickness` thick, its left end at
  // `left` and its top at `top`, in as many pieces of the strip as it takes.
  void PlaceInk(std::int32_t left, std::int32_t top, std::uint32_t width, std::uint8_t thickness) noexcept;
  void OnGlyph(const draw::Glyph& glyph, std::int32_t pen, std::int32_t rise) noexcept override;
  void OnStep(const layout::GlyphSink::Step& step) noexcept override;

  layout::FaceSetting& setting_;
  layout::LinePlacer placer_;
  GlyphPanel* panel_ = nullptr;
  std::int32_t baseline_ = 0;      // Of the text being placed,
  std::int32_t clipRight_ = 0;     // and the edge no glyph of it passes.
  bool measuring_ = false;         // Its glyphs are only measured, not placed,
  std::int32_t reach_ = 0;         // and this is as far right as they reach.
  std::uint8_t inkThickness_ = 0;  // The strip's thickness, at the start of the own bytes: 0 for none.
  // A part of PageLines cut short, with its ellipsis.
  std::array<char, kMostLineBytes + 3> cut_{};
};

}  // namespace bn::reader
