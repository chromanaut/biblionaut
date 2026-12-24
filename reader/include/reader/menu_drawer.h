#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "reader/actions.h"
#include "reader/controls.h"
#include "reader/glyph_panel.h"
#include "reader/menu.h"
#include "reader/row_spots.h"
#include "reader/screen_text.h"

namespace bn::reader {

// A paragraph below the rows of a page of controls that shows what they choose,
// laid out as a page of a book has it (ScreenText::PlaceParagraph()).
struct TextSample {
  std::string_view text = "";
  ScreenText::PageSetter page = {};
  // The sample follows the reading margin while the controls stay in place.
  std::optional<std::uint16_t> margin = std::nullopt;
};

// Draws the pages of a screen's own, each placed in a glyph panel
// (reader/glyph_panel.h): the list that a menu (reader/menu.h) shows, a page of
// controls (reader/controls.h), and a note, such as why part of a book is
// missing.
//
// The drawer decides what goes where on the page, and places it with the text
// of a screen (reader/screen_text.h) and the panel's rectangles of ink
// (GlyphPanel::PlaceInk()). The text is in the image's sans, at a size that
// follows from the page's width, whatever the reader reads in.
//
// A list and a page of controls are a title bar with rows below it:
//
//   - The title bar has the title in bold, and a line under it across the page.
//   - A row (Row) runs across the page, with a light line under it. It has its
//     label at the left, a second line under the label where it has one, a value
//     at the right, and a slider's track below them where it has a slider. The
//     marked row has an outline, and an option in force is bold. A nested row is
//     indented by half a line for each level, up to kMostIndent. A label, a
//     second line or a title too long for its room is cut short at a character
//     and ends with an ellipsis.
//   - A list longer than the page has room for is shown a page at a time
//     (Menu::PageIn()), with a foot under its rows that says which page it is.
//   - For a finger (Frame::touch), the title bar has Back at its right, and the
//     foot has Previous and Next.
//   - On a device with a row of buttons below the page (Frame::hints), a strip at
//     the page's foot says what each button does, over the button.
//   - A page of controls may have a sample of text below its rows (TextSample), laid
//     out as a book's page is in the size, the typeface and the alignment that the
//     reader chose, in as many lines as fit.
//
// Draw() and DrawRows() return where they drew each part (Spots, RowSpots), so
// that the screen can tell what a finger landed on. The drawer leaves out a row
// that does not fit on the page.
//
// A note has its title in bold, with a line under it, and its text below them.
// The drawer breaks each into lines at its spaces, with as many words on a line
// as fit, and as many lines as the page has room for.
//
// For a screen that the device shows while it sleeps, the drawer also places a
// caption at the foot of an empty page, under which the screen places a picture,
// and a band across the foot of the page the panel holds. Each centers its lines.
//
// For a book's page, the drawer also places a line above the page's text and a
// line below it, in the image's smallest size and the reader's typeface
// (PageLines). It cuts a text too long for its room short, and ends it with an
// ellipsis.
//
// The drawer draws a page at once, in one call: a page has only as many rows as
// it has room for, and each is a few short strings.
class MenuDrawer final {
 public:
  // The text of the lines above and below a book's page. Each part may be
  // empty.
  struct PageLines {
    std::string_view head;      // Centered above the page's text.
    std::string_view page;      // At the bottom left.
    std::string_view chapter;   // Centered below the text.
    std::string_view battery;   // At the top right.
    std::string_view progress;  // At the bottom right.
  };
  // The most levels that the drawer indents an item of a list by.
  static constexpr std::size_t kMostIndent = 5;
  // The most bytes of a part of PageLines, or of an item's label, that the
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
    // With a finger: Back at the right of the title bar, and Previous and Next
    // in the foot of a long list, which is higher.
    bool touch = false;
    // With a row of four buttons below the page (Services::buttonRow):
    // a strip at the foot of the page that says what each does.
    bool hints = false;
    // Whether the marked row has its outline. A page used with a finger needs
    // no mark until a button is pressed.
    bool mark = true;
    // A list at startup has no previous screen to return to.
    bool back = true;
  };

  // A row of a page: its label, with a second line under it where it has one;
  // its value at the right; how many levels it is nested under other rows; and
  // a control, whose track is below the label where it is a slider. A row in
  // force is bold.
  struct Row {
    std::string_view label;
    std::string_view second = "";
    std::string_view value = "";
    std::size_t indent = 0;
    bool bold = false;
    std::optional<Control> control = std::nullopt;
    // The row is as high as one with a second line, even where `second` is
    // empty. The label is then in the middle of it.
    bool twoLines = false;
    bool secondItalic = false;
  };

  // Where Draw() drew the parts of a list; the list, and how deep the menu was;
  // the item in the first row, and the first items of the pages before and
  // after; and the room that the page has for rows (Menu::UseRoom()).
  struct Spots {
    RowSpots parts;
    std::uint16_t list = 0;
    std::size_t depth = 0;
    std::size_t first = 0;
    std::size_t before = 0;
    std::size_t after = 0;
    MenuRoom room;

    // What a tap at `x` across and `y` down landed on. The tap names the list
    // drawn (MenuTap).
    MenuTap At(std::int32_t x, std::int32_t y) const noexcept;

    // Track edge swipes even in the startup library. It has no Back
    // button, but a swipe there must not open a book.
    MenuGestures Gestures() const noexcept { return {.paged = first != 0 || after != 0, .leftEdge = parts.count != 0}; }
    MenuTap ForSwipe(Swipe swipe) const noexcept;
  };

  // Clears `panel` and draws the page of the list that `menu` shows into it.
  // The menu must be open. Returns where it drew the list's parts.
  Spots Draw(const Menu& menu, GlyphPanel& panel, std::uint16_t margin, const Frame& frame) noexcept;
  // The room that Draw() gives a list's rows on the page that `panel` holds
  // (Spots::room), without drawing anything: so a screen can find which page
  // of a list Draw() would draw (Menu::PageIn()) before it has the rows' text.
  MenuRoom ListRoom(GlyphPanel& panel, std::uint16_t margin, const Frame& frame) noexcept;

  // What each of the four buttons below a page does there, from the left.
  using Hints = std::array<std::string_view, 4>;
  // The hints of a page of controls (reader/controls.h). The minus is U+2212.
  static constexpr Hints kControlHints = {"Back", "Next", "\xE2\x88\x92 Less", "More +"};
  // Clears `panel` and draws a page of `rows` under `title`, as many as fit,
  // with the row `mark` marked, and `sample` in the room below them. Returns
  // where it drew the rows.
  RowSpots DrawRows(std::string_view title, std::span<const Row> rows, std::size_t mark, GlyphPanel& panel,
                    std::uint16_t margin, const Frame& frame, const Hints& hints = {},
                    const TextSample& sample = {}) noexcept;

  // Draws a note, `title` and then `text`, into `panel` as Draw() does a
  // list.
  void DrawNote(std::string_view title, std::string_view text, GlyphPanel& panel, std::uint16_t margin) noexcept;

  // Clears `panel` and places `text` at the foot of its page, broken into
  // lines at its spaces and each line centered, the last line's bottom
  // `margin` from the page's bottom. Returns the top of its first line.
  std::int32_t DrawCaption(std::string_view text, GlyphPanel& panel, std::uint16_t margin) noexcept;

  // Places `text` in bold in a band across the foot of the page that `panel`
  // holds, its lines placed as DrawCaption() places them. It leaves out of
  // the page the battery's charge that DrawPageLines() placed
  // (GlyphPanel::LeaveOutPassing()) and whatever reaches the band, which
  // begins half a line above the text (GlyphPanel::LeaveOutFrom()), and keeps
  // the rest of the page as it is.
  void DrawBand(std::string_view text, GlyphPanel& panel, std::uint16_t margin) noexcept;

  // The room that a line above or below a book's page takes from the page's
  // text: the height of a line in the image's smallest size, and a third of
  // that between the line and the text. The setting must have chosen the
  // reader's faces.
  std::int32_t PageLineRoom() noexcept;
  // Places `lines` on the page that `panel` holds, keeping the rest of the
  // page as it is: the head line's top `margin` below the page's top, and the
  // foot line's bottom `margin` above its bottom. Both titles stay
  // centered and leave a line's height beside the corner labels. It marks the
  // battery's charge as passing (GlyphPanel::MarkPassing()).
  void DrawPageLines(const PageLines& lines, GlyphPanel& panel, std::uint16_t margin) noexcept;

 private:
  // What a page is drawn with: its text's styles, and the measures that follow
  // from them and from the page.
  struct Look {
    ScreenText::Style title;
    ScreenText::Style plain;
    ScreenText::Style bold;
    std::uint16_t textSize = 0;  // The size of the last two.
    std::int32_t width = 0;
    std::int32_t height = 0;
    ScreenText::Room line;   // Where a row's text goes.
    std::int32_t pad = 0;    // Above and below a row's text.
    std::int32_t thin = 1;   // A line between two rows,
    std::int32_t thick = 1;  // and one under a title, and the mark's outline.
  };

  // Returns how to draw on the page that `panel` holds, and places nothing.
  Look Measure(GlyphPanel& panel, std::uint16_t margin) noexcept;
  // Each of these places a part of a page, and returns where it ends: the title
  // bar, with Back for a finger, at the top of the page, below its last line;
  // and a row whose top is `top`, below it. The last two are at the foot of the
  // page, above `bottom`, and return where they begin.
  std::int32_t PlaceTitleBar(GlyphPanel& panel, const Look& look, std::string_view title, bool back) noexcept;
  std::int32_t PlaceRow(GlyphPanel& panel, const Look& look, const Row& row, std::int32_t top, bool marked,
                        RowSpots& spots, bool sliderButtons = false) noexcept;
  std::int32_t PlaceFoot(GlyphPanel& panel, const Look& look, const Menu::Page& page, std::int32_t bottom, bool touch,
                         RowSpots& spots) noexcept;
  std::int32_t PlaceHints(GlyphPanel& panel, const Look& look, const Hints& hints) noexcept;
  // The room that a list's rows have on a page.
  static MenuRoom RoomIn(const Look& look, const Frame& frame) noexcept;
  // How high each of them is.
  static std::int32_t TitleBarHeight(const Look& look) noexcept;
  static std::int32_t RowHeight(const Look& look, const Row& row) noexcept;
  static std::int32_t FootHeight(const Look& look, bool touch) noexcept;
  static std::int32_t HintsHeight(const Look& look) noexcept;

  ScreenText text_;
};

}  // namespace bn::reader
