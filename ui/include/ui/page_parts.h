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

// The parts of the reader's own pages: tabs, a title bar, headings, rows,
// switches, sliders, the foot of a long list, and the hints above a row of
// buttons.
// docs/page-parts.md explains them.
//
// For each part, a struct of places calculates the position of every piece from
// the page's look (ui/page_look.h) and the position of the part. The height of
// the part, its drawing, and its touch area all come from that struct. A page
// can therefore get the height of a part without drawing it.

namespace bn::ui {

// The tabs across the top of a page, which name the screens between which the
// reader can switch. PageParts draws the first PartSpots::kMostTabs of them.
struct PageTabs {
  std::span<const std::string_view> names;
  std::size_t shown = 0;
  // Whether the mark (docs/menus.md) is on the tab shown, and not on a row.
  bool marked = false;
};

// A text beside the title of a title bar or a heading, such as Back or the order
// of a list. If a tap on it does something, `part` and `which` name its touch
// area, and PageParts underlines the text.
struct PageDetail {
  std::string_view text = "";
  PartSpots::Part part = PartSpots::Part::kNothing;
  std::size_t which = 0;
};

// The title of a title bar or a heading. PageParts shortens it if it does not
// fit beside the other texts.
struct PageTitle {
  std::string_view text;
  // At the right of the title.
  PageDetail detail = {};
  // The text at the left of the title. PageParts then centers the title on the
  // page if it fits there, and otherwise starts it after this text.
  PageDetail before = {};
  // Whether a title that is too long wraps onto more lines. MenuDrawer then
  // draws it with PlaceTitleLines(), without the texts beside it.
  bool wraps = false;
};

// A row of a page. The label can have a second and a third line below it, and a
// value or a switch at its right. A picture comes before the text, a bar below
// it, and a slider below everything else.
struct PageRow {
  // The most levels of indentation. PageParts draws a deeper row at this level.
  static constexpr std::size_t kMostIndent = 5;

  std::string_view label;
  std::string_view second = "";
  std::string_view third = "";
  std::string_view value = "";
  // Whether the row opens a list or a page. A mark then follows the value.
  bool opens = false;
  // Whether the row's switch is on. Without a value, the row has no switch. If
  // `opens` and `touch` are also true, the switch has its own touch area, and a
  // line separates it from the rest of the row.
  std::optional<bool> switchOn = std::nullopt;
  std::size_t indent = 0;  // How many levels the row is nested under other rows.
  bool bold = false;       // Whether the label is bold, as for the chosen option.
  std::optional<Control> control = std::nullopt;
  // The row is high enough for this many lines of text, even if it has fewer.
  // Its lines are then in the middle of that space.
  std::int32_t lines = 1;
  bool secondItalic = false;  // Whether the lines below the label are italic.
  // Whether the row has space for a bar, and the percentage of the bar that is
  // black. Without a percentage, the space stays blank.
  bool bar = false;
  std::optional<std::uint8_t> percent = std::nullopt;
  // The picture before the text, which does not make the row higher.
  std::optional<RowPicture> picture = std::nullopt;
  // Whether a finger chooses the row, which is then at least PageLook::touchRow
  // high, or twice as high if `tall` is set.
  bool touch = false;
  bool tall = false;

  // Returns the row's control if it is a slider, or null.
  const Control* Slider() const noexcept {
    return control && control->kind == Control::Kind::kSlider ? &*control : nullptr;
  }
  // How many lines of text the row has, and how many fit in its height.
  std::int32_t TextLines() const noexcept { return 1 + (second.empty() ? 0 : 1) + (third.empty() ? 0 : 1); }
  std::int32_t RoomLines() const noexcept { return lines > TextLines() ? lines : TextLines(); }
};

// The foot of a list of several pages. `number` is the page shown, from 0. If
// `touch` is true, the foot also has Previous and Next, if there are such
// pages. Otherwise it has `hold` at its right, if the text fits beside the
// number. `hold` tells the reader what holding a button does, and can be empty.
struct PageFoot {
  std::size_t number = 0;
  std::size_t pages = 1;
  bool touch = false;
  std::string_view hold = "";

  bool HasEarlier() const noexcept { return touch && number > 0; }
  bool HasLater() const noexcept { return touch && number + 1 < pages; }
};

// The name of what each of the four buttons below the page does, from the left.
using ButtonHints = std::array<std::string_view, 4>;

// The vertical positions of the tabs' pieces. The tabs are at the top of the
// page.
struct TabPlaces {
  explicit TabPlaces(const PageLook& look) noexcept;

  std::int32_t textTop = 0;
  std::int32_t lineTop = 0;  // The line under the tabs.
  std::int32_t bottom = 0;
};

// The vertical positions of the pieces of a title bar or a heading whose top is
// `top`. The detail is on the title's baseline.
struct TitlePlaces {
  // `lines` is the number of lines of the title.
  static TitlePlaces OfBar(const PageLook& look, std::int32_t top, std::int32_t lines = 1) noexcept;
  // `inverted` is whether the heading is white on black. It then has the same
  // space above its text as below it.
  static TitlePlaces OfHeading(const PageLook& look, std::int32_t top, bool inverted) noexcept;

  std::int32_t Height() const noexcept { return bottom - top; }

  std::int32_t top = 0;
  std::int32_t textTop = 0;
  std::int32_t detailTop = 0;
  std::int32_t lineTop = 0;  // The line below the title.
  std::int32_t bottom = 0;
};

// The vertical positions of the pieces of a row whose top is `top`.
struct RowPlaces {
  RowPlaces(const PageLook& look, const PageRow& row, std::int32_t top) noexcept;

  std::int32_t Height() const noexcept { return bottom - top; }

  std::int32_t top = 0;
  std::int32_t bottom = 0;
  std::int32_t lineTop = 0;  // The line under the row.
  // The area of the row's text, picture, bar, and knob. PlaceRow() keeps them
  // clear of the panel's rounded corners.
  std::int32_t contentHeight = 0;
  std::int32_t contentTop = 0;
  std::int32_t labelTop = 0;
  std::int32_t secondTop = 0;
  std::int32_t thirdTop = 0;
  std::int32_t valueTop = 0;
  std::int32_t barTop = 0;
  std::int32_t knobTop = 0;  // The top of the slider's knob.
};

// The black part of a row's bar, and the rest. `across` is the space for the
// bar, and `top` is its top.
struct BarPlaces {
  BarPlaces(const PageLook& look, std::uint8_t percent, ScreenText::Room across, std::int32_t top) noexcept;

  GlyphPanel::Area filled;
  GlyphPanel::Area rest;
};

// The positions of the track and the knob of a row's switch. The right edge of the
// track is at `right`. The track is centered on the line of text whose top is
// `textTop`.
struct SwitchPlaces {
  SwitchPlaces(const PageLook& look, bool on, std::int32_t right, std::int32_t textTop) noexcept;

  GlyphPanel::Area track;
  GlyphPanel::Area knob;  // At the right end of the track if the switch is on, or at the left end if it is off.
  // The left edge of the switch's touch area, if it has its own. The area extends
  // to the right edge of the page.
  std::int32_t touchLeft;
};

// The position of the picture at the start of a row, and of the text beside it.
// The space for the picture has its top left corner at `left`, `top`.
struct PicturePlaces {
  PicturePlaces(const PageLook& look, const PageRow& row, std::int32_t left, std::int32_t top) noexcept;

  // Returns the size of the space for a picture, which depends only on the
  // height of the row's content. A screen can therefore make a picture of the
  // right size before it draws the row.
  static RowPictureSize RoomIn(const PageLook& look, const PageRow& row) noexcept;

  GlyphPanel::Area room;
  // The picture, in the middle of `room`. The same as `room` if the picture is
  // not ready.
  GlyphPanel::Area picture;
  std::int32_t textLeft;
};

// The positions of a slider's pieces. `across` is the space for the slider, and
// `knobTop` is the top of its knob.
struct SliderPlaces {
  // If `steps` is true, the slider has a minus and a plus beside its track,
  // unless the track would then be shorter than PageLook::leastTrack.
  SliderPlaces(const PageLook& look, const Control& control, ScreenText::Room across, std::int32_t knobTop,
               bool steps) noexcept;

  // The boxes of the minus and the plus, if `hasSteps` is true.
  bool hasSteps = false;
  GlyphPanel::Area minus;
  GlyphPanel::Area plus;
  GlyphPanel::Area track;
  GlyphPanel::Area filled;  // From the track's start to the knob's middle.
  GlyphPanel::Area knob;
  // The middle of the knob at the value 0, and at the control's largest value.
  std::int32_t from = 0;
  std::int32_t to = 0;
  // The distance from `from` and from `to` at which the touch area of a button
  // begins, halfway between the track and the button. 0 without buttons.
  std::int32_t stepReach = 0;
};

// The vertical positions of the pieces of a foot that ends at `bottom`.
struct FootPlaces {
  FootPlaces(const PageLook& look, std::int32_t bottom, bool touch) noexcept;

  std::int32_t top = 0;  // The line above the foot.
  std::int32_t textTop = 0;
};

// The vertical positions of the hints' pieces. The hints are at the bottom of
// the page.
struct HintPlaces {
  explicit HintPlaces(const PageLook& look) noexcept;

  std::int32_t top = 0;  // The line above the hints.
  std::int32_t textTop = 0;
};

// Draws parts on the page in `panel`. Each function with a `spots` argument
// adds the touch areas of its part to it. Clear the panel before the first
// part.
class PageParts final {
 public:
  PageParts(GlyphPanel& panel, ScreenText& text, std::uint16_t margin) noexcept
      : panel_(panel), text_(text), look_(panel, text, margin) {}

  const PageLook& Look() const noexcept { return look_; }

  // Draws the tabs at the top of the page. Returns their bottom.
  std::int32_t PlaceTabs(const PageTabs& tabs, PartSpots& spots) noexcept;
  // Draws a title bar whose top is `top`. Returns its bottom.
  std::int32_t PlaceTitleBar(const PageTitle& title, std::int32_t top, PartSpots& spots) noexcept;
  // Draws a heading whose top is `top`, in white on black if `inverted` is
  // true. Returns its bottom.
  std::int32_t PlaceHeading(const PageTitle& title, bool inverted, std::int32_t top, PartSpots& spots) noexcept;
  // Draws a title bar whose top is `top`, and wraps a long title onto more
  // lines. Leaves out the lines that do not fit above `bottom`. Returns the
  // bottom of the title bar.
  std::int32_t PlaceTitleLines(std::string_view title, std::int32_t top, std::int32_t bottom) noexcept;
  // Draws a row whose top is `top`, with an outline if `marked` is true, and
  // with a minus and a plus beside its slider if `steps` is true. Returns its
  // bottom. The page must have fewer than PartSpots::kMostRows rows before the
  // call.
  std::int32_t PlaceRow(const PageRow& row, std::int32_t top, bool marked, bool steps, PartSpots& spots) noexcept;
  // Draws a foot that ends at `bottom`. Returns its top.
  std::int32_t PlaceFoot(const PageFoot& foot, std::int32_t bottom, PartSpots& spots) noexcept;
  // Draws the hints at the bottom of the page. Returns their top.
  std::int32_t PlaceHints(const ButtonHints& hints) noexcept;

 private:
  // Draws a title in `style`, with the texts beside it.
  void PlaceTitle(const PageTitle& title, const ScreenText::Style& style, const TitlePlaces& places,
                  PartSpots& spots) noexcept;
  // If a tap on `detail` does something, adds `touched` as its touch area, and
  // underlines its text, which is at `word`.
  void PlaceTouch(const PageDetail& detail, ScreenText::Room word, ScreenText::Room touched, const TitlePlaces& places,
                  PartSpots& spots) noexcept;
  // Draws `text` in the middle of `column`, clear of the panel's rounded
  // corners.
  void PlaceInColumn(std::string_view text, const ScreenText::Style& style, ScreenText::Room column,
                     std::int32_t top) noexcept;
  // Draws a switch. An `on` switch has a black track and a white knob. An off
  // switch has an outlined track and a black knob.
  void PlaceSwitch(const SwitchPlaces& places, bool on) noexcept;
  void PlaceSlider(const SliderPlaces& slider) noexcept;

  GlyphPanel& panel_;
  ScreenText& text_;
  PageLook look_;
};

}  // namespace bn::ui
