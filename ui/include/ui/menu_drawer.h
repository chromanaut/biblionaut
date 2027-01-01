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

// A paragraph below the rows of a page of controls that shows what they choose,
// laid out as a page of a book has it (ScreenText::PlaceParagraph()).
struct TextSample {
  std::string_view text = "";
  ScreenText::PageSetter page = {};
  // The sample follows the reading margin while the controls stay in place.
  std::optional<std::uint16_t> margin = std::nullopt;
};

// Draws the pages of a screen's own, each placed in a glyph panel
// (ui/glyph_panel.h): the list that a menu (ui/menu.h) shows, a page of
// controls (ui/controls.h), and a note, such as why part of a book is
// missing.
//
// The drawer stacks a page's parts (ui/page_parts.h), whose sizes and gaps
// are those of the page's look (ui/page_look.h). The text is in the image's
// sans, at a size that follows from the page's width, whatever the reader reads
// in.
//
// A list and a page of controls are a title bar with rows below it:
//
//   - A page that is one of several screens has their names in tabs above that
//     (Frame::tabs), with the one shown in white on black, and with an outline in
//     it while the reader's mark is on the tabs. Such a page may do without the
//     title bar (Frame::title).
//   - The title bar has the title in bold, a detail at its right where the list
//     has one, and a line under it across the page. A list can ask for a title of
//     several lines instead (MenuSource::MenuWrapsTitle()), down to the middle of
//     the page at most, with no detail and no Back.
//   - A heading over a list's row (MenuItem::heading) begins a group of rows. It
//     has its text in bold, a detail at its right, and a line under it, and is
//     white on black where the list asks for that
//     (MenuSource::MenuInvertsHeadings()). A page that begins in the middle of a
//     group can repeat its heading (Menu::Page::heading).
//   - A row (PageRow) runs across the page, with a light line under it. It has its
//     label at the left, a second line under the label where it has one, a value
//     at the right, a mark after that where it opens a list or a page, and a
//     slider's track below them where it has a slider. The marked row has an
//     outline, and an option in force is bold. A nested row is indented by half a
//     line for each level, up to kMostIndent. A label, a second line, a value or a
//     title too long for its room is cut short at a character and ends with an
//     ellipsis.
//   - For a finger (Frame::ForFinger()), a row that can be chosen is at least
//     PageLook::touchRow high. A row that only shows a figure (MenuItem::figure)
//     stays lower.
//   - A list longer than the page has room for is shown a page at a time
//     (Menu::PageIn()), with a foot under its rows that says which page it is.
//   - For a finger, the title bar has Back at its right, in place of the detail,
//     and the foot has Previous and Next. What a finger acts on in a bar or a
//     heading is underlined.
//   - On a device with a row of buttons below the page (Frame::hints), a strip at
//     the page's foot says what each button does, over the button.
//   - A page of controls may have a sample of text below its rows (TextSample), laid
//     out as a book's page is in the size, the typeface and the alignment that the
//     reader chose, in as many lines as fit.
//
// Draw() and DrawRows() return where they drew each part (Spots, PartSpots), so
// that the screen can tell what a finger landed on. The drawer leaves out a row
// that does not fit on the page.
//
// A list of prose (MenuSource::MenuProse()) has the lines of a long text for
// its rows: each a line high, in the room that BreakProse() broke the text for,
// with no line between two of them, no mark, and nothing for a finger to land
// on. Its title bar, foot and hints are those of any list.
//
// A note has its title in bold, with a line under it, and its text below them.
// The drawer breaks each into lines at its spaces, with as many words on a line
// as fit, and as many lines as the page has room for. A note in place of a list
// can have the list's tabs, and something for the reader to do about it.
//
// For a screen that the device shows while it sleeps, the drawer also places a
// caption at the foot of an empty page, under which the screen places a picture,
// and a band across the foot of the page the panel holds. Each centers its lines.
//
// For a book's page, the drawer also places a line above the page's text and a
// line below it, in the smallest interface size or, where the image has no
// interface face, the reader's typeface at its smallest size
// (DrawPageChrome()). It cuts a text too long for its room short, and ends it
// with an ellipsis.
//
// The drawer draws a page at once, in one call: a page has only as many rows as
// it has room for, and each is a few short strings.
class MenuDrawer final {
 public:
  // The texts of a page's chrome: the line above a book's page and the line
  // below it. Each part may be empty.
  struct PageChromeTexts {
    std::string_view head;      // Centered above the page's text.
    std::string_view page;      // At the bottom left.
    std::string_view chapter;   // Centered below the text.
    std::string_view battery;   // At the top right.
    std::string_view progress;  // At the bottom right.
  };
  // The most levels that the drawer indents an item of a list by.
  static constexpr std::size_t kMostIndent = PageRow::kMostIndent;
  // The most bytes of a part of PageChromeTexts, or of an item's label, that the
  // drawer reads; it cuts a longer one short.
  static constexpr std::size_t kMostLineBytes = ScreenText::kMostShortenedBytes;
  // The room for a part or a label that a caller reads out of a book: one byte
  // more than the drawer reads, so that a text that the room cuts short is
  // still longer than kMostLineBytes, and the drawer ends it with an ellipsis.
  static constexpr std::size_t kLinePartRoom = kMostLineBytes + 1;

  // `setting` lays out text as the screen reads it, in the faces that
  // `measure` measures; both must outlast the drawer.
  MenuDrawer(layout::FaceSetting& setting, layout::FaceMeasure& measure) noexcept;

  // How a page is used, which decides what it has besides its rows.
  struct Frame {
    // With a row of four buttons below the page (Services::buttonRow):
    // a strip at the foot of the page that says what each does.
    bool hints = false;
    // Whether the marked row has its outline. A page used with a finger needs
    // no mark until a button is pressed.
    bool mark = true;
    // A list at startup has no previous screen to return to.
    bool back = true;
    // The screens that the page is one of, if any. The last two buttons then go
    // from tab to tab, except on a list of several pages whose tabs do not have
    // the mark: there they turn its pages.
    PageTabs tabs = {};
    // Whether the page has a title bar, and with it Back. A page with tabs may
    // do without one.
    bool title = true;

    // Whether the page has what a finger needs: Back at the right of the title
    // bar, Previous and Next in the foot of a long list, and higher rows. Every
    // device without a row of buttons below the page has a touch screen, and no
    // button that chooses a row.
    bool ForFinger() const noexcept { return !hints; }
  };

  using Row = PageRow;

  // Where Draw() drew the parts of a list; the list, and how deep the menu was;
  // the item in the first row, and the first items of the pages before and
  // after; and the room that the page has for rows (Menu::UseRoom()).
  struct Spots {
    PartSpots parts;
    std::uint16_t list = 0;
    std::size_t depth = 0;
    std::size_t first = 0;
    std::size_t before = 0;
    std::size_t after = 0;
    MenuRoom room;
    // Whether a swipe from the left edge goes back. Back itself is only on a page
    // with a title bar.
    bool back = false;

    // What a tap at `x` across and `y` down landed on. The tap names the list
    // drawn (MenuTap).
    MenuTap At(std::int32_t x, std::int32_t y) const noexcept;

    // Track edge swipes even in the startup library. It has no Back
    // button, but a swipe there must not open a book.
    MenuGestures Gestures() const noexcept {
      return {.list = parts.count != 0, .paged = first != 0 || after != 0, .leftEdge = parts.count != 0};
    }
    MenuTap ForSwipe(Swipe swipe) const noexcept;
  };

  // Clears `panel` and draws the page of the list that `menu` shows into it.
  // The menu must be open. Returns where it drew the list's parts.
  Spots Draw(const Menu& menu, GlyphPanel& panel, std::uint16_t margin, const Frame& frame) noexcept;
  // Breaks a text into the lines that Draw() gives a list of prose
  // (MenuSource::MenuProse()) on the page that `panel` holds, and puts them in
  // `lines` in place of what it held. The text has `paragraphs` paragraphs, and
  // `paragraphAt` returns each. Every line has the same width: the room between
  // the margins that is clear of the page's corners as far down as the lines
  // reach. A screen calls this before Draw(), and again if the page or its frame
  // changes.
  void BreakProse(std::size_t paragraphs, const std::function<std::string_view(std::size_t)>& paragraphAt,
                  GlyphPanel& panel, std::uint16_t margin, const Frame& frame, ProseLines& lines) noexcept;
  // The room that Draw() gives a list's rows on the page that `panel` holds
  // (Spots::room), without drawing anything: so a screen can find which page
  // of a list Draw() would draw (Menu::PageIn()) before it has the rows' text.
  // `invertedHeadings` is what the list has for MenuInvertsHeadings(). Not for a
  // list whose title wraps, whose lines decide the room.
  MenuRoom ListRoom(GlyphPanel& panel, std::uint16_t margin, const Frame& frame,
                    bool invertedHeadings = false) noexcept;
  // The room for a picture in the row that Draw() draws for `item`
  // (MenuText::picture), without drawing anything: so a screen can make the
  // picture first.
  RowPictureSize PictureRoom(const MenuItem& item, GlyphPanel& panel, std::uint16_t margin) noexcept;

  using Hints = ButtonHints;
  // The hints of a page of controls (ui/controls.h). The minus is U+2212.
  static constexpr Hints kControlHints = {"Back", "Next", "\xE2\x88\x92 Less", "More +"};
  // Clears `panel` and draws a page of `rows` under `title`, as many as fit,
  // with the row `mark` marked, and `sample` in the room below them. Returns
  // where it drew the rows.
  PartSpots DrawRows(std::string_view title, std::span<const Row> rows, std::size_t mark, GlyphPanel& panel,
                     std::uint16_t margin, const Frame& frame, const Hints& hints = {},
                     const TextSample& sample = {}) noexcept;

  // Draws a note, `title` and then `text`, into `panel` as Draw() does a
  // list.
  void DrawNote(std::string_view title, std::string_view text, GlyphPanel& panel, std::uint16_t margin) noexcept {
    static_cast<void>(DrawNote({.title = title, .text = text}, panel, margin, {}));
  }
  // A note in place of a screen's list. `action` is what the reader can do about
  // it, such as "Look again": what select does, for the hint over its button;
  // and, for a finger or on a device without a row of buttons, a row below the
  // text to tap.
  struct Note {
    std::string_view title;
    std::string_view text;
    std::string_view action = "";
  };
  // Draws `note`, with the tabs and the hints that `frame` asks for. Returns
  // where the tabs are, and the row of the action, if it has one.
  PartSpots DrawNote(const Note& note, GlyphPanel& panel, std::uint16_t margin, const Frame& frame) noexcept;

  // Clears `panel` and places `text` at the foot of its page, broken into
  // lines at its spaces and each line centered, the last line's bottom
  // `margin` from the page's bottom. Returns the top of its first line.
  std::int32_t DrawCaption(std::string_view text, GlyphPanel& panel, std::uint16_t margin) noexcept;

  // Places `text` in bold in a band across the foot of the page that `panel`
  // holds, its lines placed as DrawCaption() places them. It leaves out of
  // the page the battery's charge that DrawPageChrome() placed
  // (GlyphPanel::LeaveOutPassing()) and whatever reaches the band, which
  // begins half a line above the text (GlyphPanel::LeaveOutFrom()), and keeps
  // the rest of the page as it is.
  void DrawBand(std::string_view text, GlyphPanel& panel, std::uint16_t margin) noexcept;

  // The room that a line above or below a book's page takes from the page's
  // text: the height of a line in PageChromeStyle(), and a third of
  // that between the line and the text. The setting must have chosen the
  // reader's faces.
  std::int32_t PageChromeRoom() noexcept;
  // Places `texts` on the page that `panel` holds, keeping the rest of the
  // page as it is: the head line's top `margin` below the page's top, and the
  // foot line's bottom `margin` above its bottom. Both titles stay
  // centered and leave a line's height beside the corner labels. It marks the
  // battery's charge as passing (GlyphPanel::MarkPassing()).
  void DrawPageChrome(const PageChromeTexts& texts, GlyphPanel& panel, std::uint16_t margin) noexcept;

 private:
  ScreenText text_;
};

}  // namespace bn::ui
