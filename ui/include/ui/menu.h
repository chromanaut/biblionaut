#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "ui/actions.h"
#include "ui/row_picture.h"

// A menu: nested lists of what a screen offers, navigated with the actions
// (ui/actions.h). It is the same for every screen and knows nothing
// about drawing. The menu requests a list's contents from its screen
// (MenuSource) whenever it needs them, so the screen can build a list
// when the menu requests it (the sizes a fonts image has, the books on the
// card, the links of the page shown). The drawer (ui/menu_drawer.h) draws
// the page of the list that holds the mark (ShownPage()).
//
//   next, previous      moves the mark to the next or previous item,
//                       wrapping around the list
//   next, previous chapter  turns to the next or previous page of a list too
//                       long for one page, with the mark on its first item,
//                       wrapping around the list
//   select              acts on the marked item: opens a list, or chooses an
//                       option or an action
//   back                goes up to the list it was opened from; from the top
//                       list, closes the menu
//   menu                closes the menu, from any list
//
// A list of prose (MenuSource::MenuProse()) is a long text, such as a license,
// whose items are its lines. It has no mark, so next and previous turn its
// pages as next chapter and previous chapter do.
//
// Tap() acts on a tap on what MenuDrawer drew for a touch screen
// (MenuDrawer::Spots::At()): a tap on an item marks the item and acts on it
// as select does, a tap on the back mark in the title bar acts as back
// does, and a tap on Previous or Next at the foot of a long list moves the
// mark to the first item of the page before or after the one shown. A tap on a
// tab or on a heading's detail is the screen's to act on, and does nothing to
// the menu. A
// device with buttons and a touch screen has both. The book viewer
// passes Tap() each touch in its menu on the T5, PaperS3 and Metalio
// (reader/book_viewer.h).
//
// An opened list puts its mark on the option in force, if it has one, and
// otherwise on its first item. Choosing is up to the screen, which decides
// whether the menu stays on the list, goes up a list, or closes. Lists nest
// at most kMostDepth deep: the menu does not open a list deeper than that.

namespace bn::ui {

// What the menu does once an option or an action is chosen.
enum class MenuAfter : std::uint8_t {
  kStay,   // It stays on the list.
  kUp,     // It goes up to the list this one was opened from.
  kClose,  // It closes.
};

// An item of a list.
struct MenuItem {
  enum class Kind : std::uint8_t {
    kList,    // Opens another list,
    kOption,  // is one of the list's options,
    kAction,  // does something,
    kText,    // or is plain text, which ignores select and taps.
  };
  Kind kind = Kind::kAction;
  std::uint16_t list = 0;  // kList: the list it opens.
  bool current = false;    // kOption: it is the one in force.
  bool second = false;     // Its row has a second line (MenuText::second),
  bool third = false;      // a third one, under the second (MenuText::third),
  bool bar = false;        // and a bar under its text (MenuText::percent).
  bool heading = false;    // Its row has a heading over it (MenuSource::MenuHeadingAt()).
  // Its row shows a figure, such as a statistic, and select or a tap does the same
  // on every row like it. So the row stays as low as its text on a touch screen,
  // where the rows that a finger chooses between are higher (MenuRoom::least).
  bool figure = false;
};

// The text that an item's row shows.
struct MenuText {
  std::string label;
  std::string second = "";  // A line under the label, where MenuItem::second is set.
  std::string third = "";   // And one under that, where MenuItem::third is set.
  std::string value = "";   // At the right of the row.
  bool opens = false;       // The row opens a list or a page, and has a mark at its right end that says so.
  // How many levels the item is nested under the items before it, in a list
  // that shows a tree, such as a table of contents.
  std::size_t indent = 0;
  // Draws the label in bold, as a title over the row's other lines. An option in
  // force is bold either way.
  bool labelBold = false;
  // The lines under the label are in italics, as a book's author is.
  bool secondItalic = false;
  // How much of the row's bar is black, where MenuItem::bar is set. It has no bar
  // where that is not known, and is as high as with one.
  std::optional<std::uint8_t> percent = std::nullopt;
  // A picture before the row's text, which does not make the row higher.
  std::optional<RowPicture> picture = std::nullopt;
};

// The heading over an item's row, which begins a group of the list's items.
struct MenuHeading {
  std::string text;
  std::string detail = "";  // At the heading's right, such as how the group is sorted.
  // A finger acts on the detail (MenuTap::Kind::kDetail).
  bool acts = false;
};

// The room that a list's rows have on a page, and how high they are, as the
// drawer measures them (MenuDrawer). A menu divides a list into pages by it.
struct MenuRoom {
  std::int32_t whole = 0;    // For the rows of a list that fits on one page,
  std::int32_t footed = 0;   // and of one that does not, whose page has a foot.
  std::int32_t row = 1;      // A row with one line,
  std::int32_t second = 0;   // how much higher a second line or a third makes it,
  std::int32_t bar = 0;      // and how much higher a bar does.
  std::int32_t least = 0;    // The least height of a row that a finger chooses: every row but a figure's.
  std::int32_t heading = 0;  // The heading over a row.
  std::size_t most = 1;      // The most rows on a page.
  // A list of prose: how high a line is, and the space above and below the
  // lines together, which comes off the room.
  std::int32_t line = 1;
  std::int32_t proseSpace = 0;

  // How high the row of `item` is, without a heading over it.
  std::int32_t RowHeight(const MenuItem& item) const noexcept;
};

// What a tap on a list that MenuDrawer drew landed on
// (MenuDrawer::Spots::At()), and which list that was: the list's number and
// how deep the menu was. A default tap lands on nothing.
struct MenuTap {
  enum class Kind : std::uint8_t {
    kNothing,  // Nothing that acts on a tap.
    kItem,     // The item `index`.
    kBack,     // The back mark in the title bar.
    kEarlier,  // Previous, at the foot of a long list: `index` is the first item of the page before the one shown.
    kLater,    // Next, at the foot: `index` is the first item of the page after it.
    kTab,      // The tab `index`, at the top of the page.
    kDetail,   // The detail of the heading over the item `index`.
  };
  Kind kind = Kind::kNothing;
  std::size_t index = 0;
  std::uint16_t list = 0;
  std::size_t depth = 0;
};

// The screen a menu is for: what its lists hold, and what choosing does. A
// list is a number that the screen assigns.
class MenuSource {
 public:
  virtual std::string MenuTitle(std::uint16_t list) const = 0;
  // Whether the title takes several lines where it is too long for one. The title
  // bar then has nothing at its right, so one of the list's items says how to go
  // back.
  virtual bool MenuWrapsTitle(std::uint16_t /*list*/) const { return false; }
  // What the title bar has at its right where it does not have Back.
  virtual std::string MenuDetail(std::uint16_t /*list*/) const { return {}; }
  virtual std::size_t MenuCount(std::uint16_t list) const = 0;
  // The initial mark, by default the first current option or the first row.
  virtual std::size_t MenuMark(std::uint16_t list) const;
  // A list of single-line rows with no headings and no figures can be divided
  // into pages without visiting its items.
  virtual bool MenuSingleLine(std::uint16_t /*list*/) const { return false; }
  // So can such a list whose rows all have room for a second line.
  virtual bool MenuAllSecond(std::uint16_t /*list*/) const { return false; }
  // What an item is, and the text of a row the drawer shows.
  virtual MenuItem MenuItemAt(std::uint16_t list, std::size_t index) const = 0;
  virtual MenuText MenuTextAt(std::uint16_t list, std::size_t index) const = 0;
  // The heading over the row of an item that has one (MenuItem::heading).
  virtual MenuHeading MenuHeadingAt(std::uint16_t /*list*/, std::size_t /*index*/) const { return {}; }
  // Whether a page that begins in the middle of a group repeats the group's
  // heading over its first row.
  virtual bool MenuRepeatsHeadings(std::uint16_t /*list*/) const { return false; }
  // Whether the list's headings are white on black. Over rows with bold labels
  // (MenuText::labelBold), a plain heading looks like one more label.
  virtual bool MenuInvertsHeadings(std::uint16_t /*list*/) const { return false; }
  // Whether the list is prose: each item is a line of a text, and its label is
  // all that the row shows. The lines are close together, with no line between
  // them and no mark, and a page holds as many as fit.
  virtual bool MenuProse(std::uint16_t /*list*/) const { return false; }
  // What Back does on the list, for the hint over its button.
  virtual std::string_view MenuLeave(std::uint16_t /*list*/) const { return "Back"; }
  // What select does to the list's items, for the hint over its button.
  virtual std::string_view MenuVerb(std::uint16_t /*list*/) const { return "Choose"; }
  // Acts on a chosen option or action.
  virtual MenuAfter MenuChoose(std::uint16_t list, std::size_t index) = 0;

 protected:
  ~MenuSource() = default;  // Never destroyed through the interface.
};

class Menu {
 public:
  static constexpr std::size_t kMostDepth = 6;

  // What an action did.
  enum class Result : std::uint8_t {
    kNothing,  // Nothing changed.
    kMoved,    // The mark moved.
    kEntered,  // A list was opened.
    kLeft,     // The menu went up a list.
    kChosen,   // An option or an action was chosen, and the menu is still open.
    kClosed,   // The menu was closed.
  };

  // `source` outlasts the menu.
  explicit Menu(MenuSource& source) noexcept : source_(source) {}

  // Opens the menu at the list `top`.
  void Open(std::uint16_t top) noexcept;
  void Close() noexcept { depth_ = 0; }
  bool IsOpen() const noexcept { return depth_ != 0; }

  Result Act(Action action) noexcept;
  // Acts on a tap on what `tap` names (above). A tap on a list other than
  // the one shown does nothing: the screen may not yet have drawn the list
  // that a press or an earlier tap opened, and the person tapped what the
  // panel still showed. So does a tap on an item or a page that the list
  // no longer has. A tap on an item that opens a list, where the menu is
  // already kMostDepth deep, moves the mark to it and opens nothing.
  Result Tap(MenuTap tap) noexcept;

  // The list shown, how deep it is (1 at the top), and which of its items
  // is marked. Call only while the menu is open.
  std::uint16_t List() const noexcept { return levels_[depth_ - 1].list; }
  std::size_t Depth() const noexcept { return depth_; }
  std::size_t Mark() const noexcept { return levels_[depth_ - 1].mark; }
  // Moves the mark to the item `index` of the list shown, or to its last item
  // where it has no such item. Does nothing while the menu is closed.
  void MarkAt(std::size_t index) noexcept;
  // The room that rows have on a page, which the drawer measures each time it
  // draws the menu. Until then, every list is one page.
  void UseRoom(const MenuRoom& room) noexcept { room_ = room; }
  // The page of the list that holds the mark: its first item and how many it
  // has; which page it is, from 0, and of how many; and the first items of the
  // pages before and after it, wrapping around the list. A page holds as many
  // of the items after its first as fit in the room. `heading` is the item
  // whose heading the page repeats over its first row
  // (MenuSource::MenuRepeatsHeadings()), where the room has space for both.
  struct Page {
    std::size_t first = 0;
    std::size_t count = 0;
    std::size_t number = 0;
    std::size_t pages = 1;
    std::size_t before = 0;
    std::size_t after = 0;
    std::optional<std::size_t> heading = std::nullopt;
  };
  Page ShownPage() const noexcept { return PageIn(room_); }
  Page PageIn(const MenuRoom& room) const noexcept;
  // What its lists hold.
  const MenuSource& Source() const noexcept { return source_; }

 private:
  struct Level {
    std::uint16_t list = 0;
    std::size_t mark = 0;
  };

  // Opens `list` below the one shown.
  void Enter(std::uint16_t list) noexcept;
  // Goes up a list, or closes the menu from the top list. True if the menu
  // closed.
  bool Up() noexcept;
  // Keeps the mark within the list, which may have changed since.
  void Hold() noexcept;
  // Acts on the marked item, as select does.
  Result ActOnMark() noexcept;

  MenuSource& source_;
  std::array<Level, kMostDepth> levels_{};
  std::size_t depth_ = 0;
  MenuRoom room_{.whole = INT32_MAX, .footed = INT32_MAX, .most = SIZE_MAX};
};

}  // namespace bn::ui
