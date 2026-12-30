#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "ui/controls.h"
#include "ui/glyph_panel.h"
#include "ui/page_look.h"
#include "ui/part_spots.h"
#include "ui/row_picture.h"
#include "ui/screen_text.h"

// The parts that the reader's own pages are made of: tabs, a title bar, a
// heading, a row, a slider, the foot of a long list, and the hints over a row
// of buttons. MenuDrawer (ui/menu_drawer.h) stacks them into a page.
//
// Each part works out where its pieces go once, in a struct of places, from the
// page's look (ui/page_look.h) and from where the part itself goes. The
// part's height, what it draws and what a finger lands on all come from those
// places, so that they cannot disagree. A page asks the places for a part's
// height before it draws the part, or without drawing it.
//
// PageParts draws the parts, with the shapes (ui/shapes.h) and the text of
// a screen (ui/screen_text.h). A part that a finger acts on adds its areas
// to the page's (ui/part_spots.h) as it is drawn.

namespace bn::ui {

// The screens that a page is one of, as tabs across its top, with the one that
// is shown in white on black. A page has at most PartSpots::kMostTabs, and
// leaves out any more. The names outlast the page's drawing.
struct PageTabs {
  std::span<const std::string_view> names;
  std::size_t shown = 0;
  // The reader's mark is on the tab shown, and not on a row.
  bool marked = false;
};

// What a title bar or a heading has at its right, such as Back or how a list is
// sorted. Where a finger acts on it, it is underlined, and the page's areas have
// it as `part` and `which`.
struct PageDetail {
  std::string_view text = "";
  PartSpots::Part part = PartSpots::Part::kNothing;
  std::size_t which = 0;
};

// A title, for a title bar or for a heading. One too long for the room before
// its detail is cut short.
struct PageTitle {
  std::string_view text;
  PageDetail detail = {};
  // In a title bar: the title takes several lines instead, and has no detail.
  bool wraps = false;
};

// A row of a page: its label, with a second and a third line under it where it
// has them; its value at the right, and after that a mark where it opens a list or a
// page; how many levels it is nested under other rows; a bar under its text; a
// picture before its text; and a control, whose track is below all of that where it
// is a slider. A row in force has its label in bold.
struct PageRow {
  // The most levels that a row is indented by.
  static constexpr std::size_t kMostIndent = 5;

  std::string_view label;
  std::string_view second = "";
  std::string_view third = "";
  std::string_view value = "";
  bool opens = false;
  std::size_t indent = 0;
  bool bold = false;
  std::optional<Control> control = std::nullopt;
  // How many lines of text the row is as high as, even where it has fewer. Its
  // lines are then in the middle of that room.
  std::int32_t lines = 1;
  // The lines under the label are in italics.
  bool secondItalic = false;
  // The row has room for a bar, of which `percent` is black, as much as has been
  // read of a book. It has none where that is not known.
  bool bar = false;
  std::optional<std::uint8_t> percent = std::nullopt;
  // The row's picture, in the middle of the room for one (PicturePlaces). It does
  // not make the row higher.
  std::optional<RowPicture> picture = std::nullopt;
  // A finger chooses the row, which is then at least PageLook::touchRow high, with
  // what it shows in the middle.
  bool touch = false;

  // The row's control where that is a slider, or null.
  const Control* Slider() const noexcept {
    return control && control->kind == Control::Kind::kSlider ? &*control : nullptr;
  }
  // How many lines of text it has, and how many it has room for.
  std::int32_t TextLines() const noexcept { return 1 + (second.empty() ? 0 : 1) + (third.empty() ? 0 : 1); }
  std::int32_t RoomLines() const noexcept { return lines > TextLines() ? lines : TextLines(); }
};

// The foot of a list of several pages: which page it is under, from 0, and of
// how many. For a finger, it has Previous where a page comes before that one,
// and Next where one comes after it.
struct PageFoot {
  std::size_t number = 0;
  std::size_t pages = 1;
  bool touch = false;

  bool HasEarlier() const noexcept { return touch && number > 0; }
  bool HasLater() const noexcept { return touch && number + 1 < pages; }
};

// What each of the four buttons below a page does there, from the left.
using ButtonHints = std::array<std::string_view, 4>;

// Where the pieces of the tabs go down the page, at whose top they are.
struct TabPlaces {
  explicit TabPlaces(const PageLook& look) noexcept;

  std::int32_t textTop = 0;
  std::int32_t lineTop = 0;  // The line under the tabs.
  std::int32_t bottom = 0;
};

// Where the pieces of a title go down the page: of a title bar, or of a
// heading, whose top is `top`. The detail is on the title's baseline.
struct TitlePlaces {
  // A note's title takes `lines` lines.
  static TitlePlaces OfBar(const PageLook& look, std::int32_t top, std::int32_t lines = 1) noexcept;
  // A heading that is white on black (`inverted`) has the same space above its
  // text as below it.
  static TitlePlaces OfHeading(const PageLook& look, std::int32_t top, bool inverted) noexcept;

  std::int32_t Height() const noexcept { return bottom - top; }

  std::int32_t top = 0;
  std::int32_t textTop = 0;
  std::int32_t detailTop = 0;
  std::int32_t lineTop = 0;  // The line under it.
  std::int32_t bottom = 0;
};

// Where the pieces of a row whose top is `top` go down the page.
struct RowPlaces {
  RowPlaces(const PageLook& look, const PageRow& row, std::int32_t top) noexcept;

  std::int32_t Height() const noexcept { return bottom - top; }

  std::int32_t top = 0;
  std::int32_t bottom = 0;
  std::int32_t lineTop = 0;  // The line under the row.
  // The band that holds all of what follows, which the page's corners must leave
  // clear.
  std::int32_t contentHeight = 0;
  std::int32_t contentTop = 0;
  std::int32_t labelTop = 0;
  std::int32_t secondTop = 0;
  std::int32_t thirdTop = 0;
  std::int32_t valueTop = 0;
  std::int32_t barTop = 0;
  std::int32_t knobTop = 0;  // A slider's knob, the highest piece of the slider.
};

// Where the pieces of a row's bar go, in the room `across` the page and with its
// top at `top`: the part that is black, and the rest.
struct BarPlaces {
  BarPlaces(const PageLook& look, std::uint8_t percent, ScreenText::Room across, std::int32_t top) noexcept;

  GlyphPanel::Area filled;
  GlyphPanel::Area rest;
};

// Where the picture at the start of a row goes, in the room for one whose top
// left corner is at `left` and `top`, and where the row's text then begins.
struct PicturePlaces {
  PicturePlaces(const PageLook& look, const PageRow& row, std::int32_t left, std::int32_t top) noexcept;

  // How large the room is, which does not depend on the row's text or on whether
  // it has a picture: so a picture can be made for the row before it is drawn.
  static RowPictureSize RoomIn(const PageLook& look, const PageRow& row) noexcept;

  GlyphPanel::Area room;
  // The picture, in the middle of the room, or all of the room until it is ready.
  GlyphPanel::Area picture;
  std::int32_t textLeft;
};

// Where the pieces of a slider go, in the room `across` the page and with its
// knob's top at `knobTop`.
struct SliderPlaces {
  // With `steps`, the slider has a minus and a plus beside its track, unless
  // that would leave too short a track.
  SliderPlaces(const PageLook& look, const Control& control, ScreenText::Room across, std::int32_t knobTop,
               bool steps) noexcept;

  // The boxes of the minus and the plus, where the slider has them.
  bool hasSteps = false;
  GlyphPanel::Area minus;
  GlyphPanel::Area plus;
  GlyphPanel::Area track;
  GlyphPanel::Area filled;  // From the track's start to the knob's middle.
  GlyphPanel::Area knob;
  // The knob's middle at the value 0, and at the control's most.
  std::int32_t from = 0;
  std::int32_t to = 0;
  // How far beyond those two a finger is on a button: from halfway between the
  // track and the button on. 0 with no buttons.
  std::int32_t stepReach = 0;
};

// Where the pieces of a foot that ends at `bottom` go down the page.
struct FootPlaces {
  FootPlaces(const PageLook& look, std::int32_t bottom, bool touch) noexcept;

  std::int32_t top = 0;  // The line above the foot.
  std::int32_t textTop = 0;
};

// Where the pieces of the hints go down the page, at whose foot they are.
struct HintPlaces {
  explicit HintPlaces(const PageLook& look) noexcept;

  std::int32_t top = 0;  // The line above the hints.
  std::int32_t textTop = 0;
};

// Draws the parts of the page that a panel holds, which it does not clear.
class PageParts final {
 public:
  PageParts(GlyphPanel& panel, ScreenText& text, std::uint16_t margin) noexcept
      : panel_(panel), text_(text), look_(panel, text, margin) {}

  const PageLook& Look() const noexcept { return look_; }

  // Places the tabs at the top of the page. Returns where they end.
  std::int32_t PlaceTabs(const PageTabs& tabs, PartSpots& spots) noexcept;
  // Places a title bar whose top is `top`. Returns where it ends.
  std::int32_t PlaceTitleBar(const PageTitle& title, std::int32_t top, PartSpots& spots) noexcept;
  // Places a heading, whose top is `top`, over the rows under it, white on black
  // if `inverted` is set. Returns where it ends.
  std::int32_t PlaceHeading(const PageTitle& title, bool inverted, std::int32_t top, PartSpots& spots) noexcept;
  // Places a title whose top is `top`, of as many lines as it needs above
  // `bottom`, with the line under it. Returns where that line ends.
  std::int32_t PlaceTitleLines(std::string_view title, std::int32_t top, std::int32_t bottom) noexcept;
  // Places a row whose top is `top`, with an outline if it is `marked`, and
  // with a minus and a plus beside its slider if `steps` is set. Returns where
  // it ends. The page has fewer than PartSpots::kMostRows rows so far.
  std::int32_t PlaceRow(const PageRow& row, std::int32_t top, bool marked, bool steps, PartSpots& spots) noexcept;
  // Places a foot that ends at `bottom`. Returns where it begins.
  std::int32_t PlaceFoot(const PageFoot& foot, std::int32_t bottom, PartSpots& spots) noexcept;
  // Places the hints at the page's foot. Returns where they begin.
  std::int32_t PlaceHints(const ButtonHints& hints) noexcept;

 private:
  // Places a title in `style`, with its detail.
  void PlaceTitle(const PageTitle& title, const ScreenText::Style& style, const TitlePlaces& places,
                  PartSpots& spots) noexcept;
  // Places `text` in the middle of `column`, clear of the page's corners.
  void PlaceInColumn(std::string_view text, const ScreenText::Style& style, ScreenText::Room column,
                     std::int32_t top) noexcept;
  void PlaceSlider(const SliderPlaces& slider) noexcept;

  GlyphPanel& panel_;
  ScreenText& text_;
  PageLook look_;
};

}  // namespace bn::ui
