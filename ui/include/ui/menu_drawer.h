#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string_view>

#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "ui/actions.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/page_parts.h"
#include "ui/part_spots.h"
#include "ui/prose_lines.h"
#include "ui/row_picture.h"
#include "ui/screen_text.h"

namespace bn::ui {

// A sample paragraph below the rows of a page of controls.
// ScreenText::PlaceParagraph() lays it out like a page of a book, in the
// typeface, the size, and the alignment that the reader chose.
struct TextSample {
  std::string_view text = "";
  ScreenText::PageSetter page = {};
  // The reading margin. Without it, the sample has the margin of the page.
  std::optional<std::uint16_t> margin = std::nullopt;
};

// Draws the pages that are not pages of a book into a glyph panel
// (ui/glyph_panel.h): a menu's list, a page of controls, a note, and the texts
// of a sleep screen. It also draws the lines above and below a book's page.
// docs/menus.md describes each page.
//
// Draw(), DrawRows(), and DrawNote() return the positions of the parts that a
// finger can act on. Each function draws the whole page in one call, and
// shortens or omits what does not fit.
//
// The drawer only places the page in the panel. To show it, call
// GlyphPanel::Show().
class MenuDrawer final {
 public:
  // The texts of the page chrome: the lines above and below a book's page. Each
  // may be empty.
  struct PageChromeTexts {
    std::string_view head;      // Centered above the page's text.
    std::string_view page;      // At the bottom left.
    std::string_view chapter;   // Centered below the text.
    std::string_view battery;   // At the top right.
    std::string_view progress;  // At the bottom right.
  };
  // The most levels by which the drawer indents an item.
  static constexpr std::size_t kMostIndent = PageRow::kMostIndent;
  // The most bytes that the drawer reads of an item's label or of a text in
  // PageChromeTexts. It shortens a longer text.
  static constexpr std::size_t kMostLineBytes = ScreenText::kMostShortenedBytes;
  // The size of a buffer for a label or a text that a caller reads out of a
  // book. It is one byte more than the drawer reads, so the drawer still
  // recognizes a text that the buffer cuts short, and ends it with an ellipsis.
  static constexpr std::size_t kLinePartRoom = kMostLineBytes + 1;

  // `setting` lays out text in the faces that `measure` measures. Both must
  // outlast the drawer.
  MenuDrawer(layout::FaceSetting& setting, layout::FaceMeasure& measure) noexcept;

  // How the device and the reader use the page, which decides the parts besides
  // the rows.
  struct Frame {
    // Whether the device has a row of four buttons below the page
    // (Services::buttonRow). The page then has hints above the buttons.
    bool hints = false;
    // Whether the marked row has an outline. On a device without a row of
    // buttons, only a page of controls shows one, after a button's press.
    bool mark = true;
    // Whether the list has a previous screen to return to. The library has none
    // if it has no book to return to.
    bool back = true;
    // The tabs over the page, or none. With tabs, the hints over the last two
    // buttons say that the buttons change the tab. The exception is a list with
    // several pages while the mark is on a row.
    PageTabs tabs = {};
    // Whether the page has a title bar, which also contains Back. A page with
    // tabs may omit it.
    bool title = true;

    // Returns whether to draw the page for a finger, with Back, Previous, and
    // Next to tap, and with higher rows. Every device without a row of buttons
    // below the page has a touch screen.
    bool ForFinger() const noexcept { return !hints; }
  };

  using Row = PageRow;

  // The result of Draw(). `list` is the number of the list, and `depth` is the
  // depth of the menu. `first`, `before`, and `after` are the first items of
  // this page, the previous page, and the next page. `room` is the room for
  // rows (Menu::UseRoom()).
  struct Spots {
    PartSpots parts;
    std::uint16_t list = 0;
    std::size_t depth = 0;
    std::size_t first = 0;
    std::size_t before = 0;
    std::size_t after = 0;
    MenuRoom room;
    // Whether a swipe to the right from the left edge goes back. The swipe
    // works even on a page without a title bar, which has no Back.
    bool back = false;

    // Returns the tap at the pixel `x`, `y`.
    MenuTap At(std::int32_t x, std::int32_t y) const noexcept;

    // leftEdge does not depend on `back`. If the list has no previous screen,
    // MenuFinger still recognizes the swipe, and ForSwipe() ignores it.
    MenuGestures Gestures() const noexcept {
      return {.list = parts.count != 0, .paged = first != 0 || after != 0, .leftEdge = parts.count != 0};
    }
    MenuTap ForSwipe(Swipe swipe) const noexcept;
  };

  // Clears `panel`, and draws the page of `menu`'s open list that contains the
  // mark. The menu must be open.
  Spots Draw(const Menu& menu, GlyphPanel& panel, std::uint16_t margin, const Frame& frame) noexcept;
  // Breaks a text into lines for a list of prose (MenuSource::MenuProse()), and
  // replaces the contents of `lines` with them. `paragraphAt` returns each of
  // the `paragraphs` paragraphs. Call this before Draw(), and again if the page
  // or its frame changes.
  void BreakProse(std::size_t paragraphs, const std::function<std::string_view(std::size_t)>& paragraphAt,
                  GlyphPanel& panel, std::uint16_t margin, const Frame& frame, ProseLines& lines) noexcept;
  // Returns the room that Draw() would give a list's rows (Spots::room),
  // without drawing. A screen can then find the page (Menu::PageIn()) before it
  // reads the texts of the rows. `invertedHeadings` is the result of
  // MenuInvertsHeadings(). Do not use this for a list with a title of several
  // lines, because the title reduces the room.
  MenuRoom ListRoom(GlyphPanel& panel, std::uint16_t margin, const Frame& frame,
                    bool invertedHeadings = false) noexcept;
  // Returns the room for a picture in the row of `item` (MenuText::picture),
  // without drawing, so that a screen can make the picture first.
  RowPictureSize PictureRoom(const MenuItem& item, GlyphPanel& panel, std::uint16_t margin) noexcept;

  using Hints = ButtonHints;
  // The hints for a page of controls (ui/controls.h). The minus is U+2212.
  static constexpr Hints kControlHints = {"Back", "Next", "\xE2\x88\x92 Less", "More +"};
  // Clears `panel`, and draws a page of controls with as many of `rows` as fit.
  // `mark` is the index of the marked row.
  PartSpots DrawRows(std::string_view title, std::span<const Row> rows, std::size_t mark, GlyphPanel& panel,
                     std::uint16_t margin, const Frame& frame, const Hints& hints = {},
                     const TextSample& sample = {}) noexcept;

  // Clears `panel`, and draws a note with no tabs, hints, or action.
  void DrawNote(std::string_view title, std::string_view text, GlyphPanel& panel, std::uint16_t margin) noexcept {
    static_cast<void>(DrawNote({.title = title, .text = text}, panel, margin, {}));
  }
  // A note in place of a screen's list. `action` is what the reader can do
  // about the note, such as "Look again". It is the hint for the select button,
  // or, on a page for a finger, a row below the text.
  struct Note {
    std::string_view title;
    std::string_view text;
    std::string_view action = "";
  };
  // Clears `panel`, and draws `note` with the tabs and the hints of `frame`.
  // Returns the positions of the tabs and of the action's row.
  PartSpots DrawNote(const Note& note, GlyphPanel& panel, std::uint16_t margin, const Frame& frame) noexcept;

  // Clears `panel`, and places `text` in centered lines at the foot of the
  // page, `margin` from the bottom. Returns the top of the first line.
  std::int32_t DrawCaption(std::string_view text, GlyphPanel& panel, std::uint16_t margin) noexcept;

  // Places `text` in bold, in centered lines, at the foot of the page that
  // `panel` holds. It removes the battery level
  // (GlyphPanel::LeaveOutPassing()), and everything that reaches the band
  // behind the text (GlyphPanel::LeaveOutFrom()).
  void DrawBand(std::string_view text, GlyphPanel& panel, std::uint16_t margin) noexcept;

  // Returns the height of a line of the page chrome, with the gap between it
  // and the book's text. Call FaceSetting::Choose() first.
  std::int32_t PageChromeRoom() noexcept;
  // Adds `texts` to the page that `panel` holds, `margin` from the top and the
  // bottom. Marks the battery level as passing (GlyphPanel::MarkPassing()), so
  // that DrawBand() can remove it.
  void DrawPageChrome(const PageChromeTexts& texts, GlyphPanel& panel, std::uint16_t margin) noexcept;

 private:
  ScreenText text_;
};

}  // namespace bn::ui
