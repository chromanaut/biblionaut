#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "ui/actions.h"
#include "ui/row_picture.h"

// A menu is a set of nested lists that the reader navigates with actions
// (ui/actions.h) and taps. Menu keeps the open list and the marked item. It
// requests the contents of a list from the screen (MenuSource) whenever it
// needs them. MenuDrawer (ui/menu_drawer.h) draws the list.
//
// docs/menus.md describes the effect of each action and each tap.

namespace bn::ui {

// The list that the menu shows after the reader chooses an option or an action.
enum class MenuAfter : std::uint8_t {
  kStay,   // The same list.
  kUp,     // The list that opened this list.
  kClose,  // None: the menu closes.
};

// The properties of an item of a list.
struct MenuItem {
  enum class Kind : std::uint8_t {
    kList,    // Opens another list.
    kOption,  // One of the list's options.
    kAction,  // Does something.
    kText,    // Plain text. Select and taps ignore it.
  };
  Kind kind = Kind::kAction;
  std::uint16_t list = 0;  // kList: the number of the list that it opens.
  bool current = false;    // kOption: whether this is the current option.
  bool second = false;     // The row has room for a second line (MenuText::second).
  bool third = false;      // The row has room for a third line (MenuText::third).
  bool bar = false;        // The row has room for a bar under its text (MenuText::percent).
  bool heading = false;    // A heading is over the row (MenuSource::MenuHeadingAt()).
  // The row only shows a figure, such as a statistic. On a touch screen, it
  // stays lower than a row that the reader can choose (MenuRoom::least). A tap
  // has the same effect on every such row, so the reader need not hit one
  // exactly.
  bool figure = false;
  // On a touch screen, the row is at least as high as two rows that the reader
  // can choose. At the top of a list, it covers the places of the first two rows
  // of the previous list, so a second tap there cannot reach the row below it.
  bool tall = false;
};

// The text of an item's row.
struct MenuText {
  std::string label;
  std::string second = "";  // A line under the label, if MenuItem::second is set.
  std::string third = "";   // A line under the second, if MenuItem::third is set.
  std::string value = "";   // At the right of the row.
  bool opens = false;       // The row ends with an arrow, which shows that it opens a list or a page.
  // The state of the switch at the right end of the row. Without a value, the row
  // has no switch. If `opens` is also true, a tap on the switch calls
  // MenuSource::MenuToggle() instead of opening the list or the page.
  std::optional<bool> switchOn = std::nullopt;
  // How many levels the item is nested, in a list that shows a tree, such as a
  // table of contents.
  std::size_t indent = 0;
  // Draws the label in bold, as a title over the row's other lines. The label
  // of the current option is always bold.
  bool labelBold = false;
  // Draws the second and the third line in italics, such as a book's author.
  bool secondItalic = false;
  // The black part of the row's bar, if MenuItem::bar is set. Without a value,
  // the row leaves the room for the bar empty.
  std::optional<std::uint8_t> percent = std::nullopt;
  // A picture before the row's text. It does not change the row's height.
  std::optional<RowPicture> picture = std::nullopt;
};

// A heading, which begins a group of a list's items.
struct MenuHeading {
  std::string text;
  std::string detail = "";  // At the right, such as the order of the group.
  // Whether a tap on the detail has an effect (MenuTap::Kind::kDetail).
  bool acts = false;
};

// The room for a list's rows on a page, and the heights of the rows, in pixels.
// MenuDrawer measures them, and Menu divides a list into pages with them.
struct MenuRoom {
  std::int32_t whole = 0;    // The room on the page of a list that fits on one page.
  std::int32_t footed = 0;   // The room on a page with a foot, in a list with several pages.
  std::int32_t row = 1;      // The height of a row with one line.
  std::int32_t second = 0;   // The additional height of a second line, and of a third.
  std::int32_t bar = 0;      // The additional height of a bar.
  std::int32_t least = 0;    // The least height of a row, except a row that only shows a figure.
  std::int32_t heading = 0;  // The height of a heading.
  std::size_t most = 1;      // The most rows on a page.
  // For a list of prose: the height of a line, and the sum of the spaces above
  // and below the lines.
  std::int32_t line = 1;
  std::int32_t proseSpace = 0;

  // Returns the height of the row of `item`, without a heading.
  std::int32_t RowHeight(const MenuItem& item) const noexcept;
};

// A tap on a list that MenuDrawer drew: the part under the finger, the number
// of the list, and the depth of the menu when the drawer drew it.
// MenuDrawer::Spots::At() returns it.
struct MenuTap {
  enum class Kind : std::uint8_t {
    kNothing,      // No part that reacts to a tap.
    kItem,         // Item `index`.
    kBack,         // Back, in the title bar.
    kEarlier,      // Previous, in the foot. `index` is the first item of the previous page.
    kLater,        // Next, in the foot. `index` is the first item of the next page.
    kTab,          // Tab `index`.
    kDetail,       // The detail of the heading over item `index`.
    kTitleDetail,  // The detail of the title bar.
    kSwitch,       // The switch of item `index`.
  };
  Kind kind = Kind::kNothing;
  std::size_t index = 0;
  std::uint16_t list = 0;
  std::size_t depth = 0;
};

// The screen that owns a menu. It supplies the contents of the lists, and acts
// on the item that the reader chooses. The screen assigns each list a number.
class MenuSource {
 public:
  virtual std::string MenuTitle(std::uint16_t list) const = 0;
  // Returns whether a long title takes several lines. The title bar then has no
  // Back, so one of the list's items must go back.
  virtual bool MenuWrapsTitle(std::uint16_t /*list*/) const { return false; }
  // Returns the detail at the right of the title bar. MenuDetailActs() returns
  // whether a tap on it does something (MenuChooseDetail()).
  virtual std::string MenuDetail(std::uint16_t /*list*/) const { return {}; }
  virtual bool MenuDetailActs(std::uint16_t /*list*/) const { return false; }
  virtual std::size_t MenuCount(std::uint16_t list) const = 0;
  // Returns the item to mark when the list opens: by default the current
  // option, or the first item.
  virtual std::size_t MenuMark(std::uint16_t list) const;
  // Returns whether every row has one line, and the list has no headings and no
  // items with MenuItem::figure or MenuItem::bar set. The menu can then find a
  // page without visiting the items.
  virtual bool MenuSingleLine(std::uint16_t /*list*/) const { return false; }
  // Returns whether every row has room for exactly two lines, and the list has
  // no headings and no items with MenuItem::figure or MenuItem::bar set. The
  // menu then finds a page in the same way.
  virtual bool MenuAllSecond(std::uint16_t /*list*/) const { return false; }
  // Returns the properties of an item, and the text of its row.
  virtual MenuItem MenuItemAt(std::uint16_t list, std::size_t index) const = 0;
  virtual MenuText MenuTextAt(std::uint16_t list, std::size_t index) const = 0;
  // Returns the heading over an item for which MenuItem::heading is set.
  virtual MenuHeading MenuHeadingAt(std::uint16_t /*list*/, std::size_t /*index*/) const { return {}; }
  // Returns whether each page that continues a group repeats the group's
  // heading over its first row.
  virtual bool MenuRepeatsHeadings(std::uint16_t /*list*/) const { return false; }
  // Returns whether the headings are white on black. A plain heading over rows
  // with bold labels (MenuText::labelBold) would look like one more label.
  virtual bool MenuInvertsHeadings(std::uint16_t /*list*/) const { return false; }
  // Returns whether the list is prose: each item is one line of a long text,
  // and its row shows only the label. The list has no mark.
  virtual bool MenuProse(std::uint16_t /*list*/) const { return false; }
  // Returns what Back does, for the hint over the Back button.
  virtual std::string_view MenuLeave(std::uint16_t /*list*/) const { return "Back"; }
  // Returns what select does, for the hint over the select button.
  virtual std::string_view MenuVerb(std::uint16_t /*list*/) const { return "Choose"; }
  // Acts on an option or an action that the reader chose.
  virtual MenuAfter MenuChoose(std::uint16_t list, std::size_t index) = 0;
  // Acts on a tap on the title bar's detail.
  virtual MenuAfter MenuChooseDetail(std::uint16_t /*list*/) { return MenuAfter::kStay; }
  // Toggles the setting of an item after a tap on its switch. The menu calls this
  // only if the item's MenuText sets both `switchOn` and `opens`.
  virtual MenuAfter MenuToggle(std::uint16_t /*list*/, std::size_t /*index*/) { return MenuAfter::kStay; }

 protected:
  ~MenuSource() = default;  // Never destroyed through the interface.
};

class Menu {
 public:
  static constexpr std::size_t kMostDepth = 6;
  // The number of pages that the reader skips by holding Right or Left, including
  // the page that the press turned. A hold has no effect in a list of this many
  // pages or fewer.
  static constexpr std::size_t kSkipPages = 10;

  // The effect of an action or a tap.
  enum class Result : std::uint8_t {
    kNothing,  // Nothing changed.
    kMoved,    // The mark moved.
    kEntered,  // The menu opened a list.
    kLeft,     // The menu went up a list.
    kChosen,   // The reader chose an option or an action, and the menu is still open.
    kClosed,   // The menu closed.
  };

  // `source` must outlast the menu.
  explicit Menu(MenuSource& source) noexcept : source_(source) {}

  // Opens the menu at the list `top`.
  void Open(std::uint16_t top) noexcept;
  void Close() noexcept { depth_ = 0; }
  bool IsOpen() const noexcept { return depth_ != 0; }

  Result Act(Action action) noexcept;
  // Acts on a tap. Ignores a tap on a list that is not open, because the panel
  // may still show the previous list. Also ignores an index past the end of the
  // list. At the depth kMostDepth, a tap on an item that opens a list
  // only marks the item.
  Result Tap(MenuTap tap) noexcept;

  // The number of the open list, its depth (1 for the top list), and the index
  // of the marked item. The menu must be open to call List() and Mark().
  std::uint16_t List() const noexcept { return levels_[depth_ - 1].list; }
  std::size_t Depth() const noexcept { return depth_; }
  std::size_t Mark() const noexcept { return levels_[depth_ - 1].mark; }
  // Cancels the skip for a button that is still down. Call this for a press that
  // the menu does not receive.
  void EndTurn() noexcept { turned_.reset(); }
  // Marks item `index` of the open list, or the last item if the list is
  // shorter. Does nothing while the menu is closed.
  void MarkAt(std::size_t index) noexcept;
  // Sets the room for rows on a page, as MenuDrawer measured it. Before the
  // first call, every list has one page.
  void UseRoom(const MenuRoom& room) noexcept { room_ = room; }
  // The page of the list that contains the mark.
  //
  // `first` is its first item, and `count` is the number of its items. `number`
  // is the page's number, from 0, of `pages`. `before` and `after` are the
  // first items of the previous and the next page, wrapping around the list.
  // `heading` is the item whose heading the page repeats over its first row
  // (MenuSource::MenuRepeatsHeadings()).
  struct Page {
    std::size_t first = 0;
    std::size_t count = 0;
    std::size_t number = 0;
    std::size_t pages = 1;
    std::size_t before = 0;
    std::size_t after = 0;
    std::optional<std::size_t> heading = std::nullopt;

    // Returns whether a held button skips pages in this list.
    bool Skips() const noexcept { return pages > kSkipPages; }
  };
  Page ShownPage() const noexcept { return PageIn(room_); }
  Page PageIn(const MenuRoom& room) const noexcept;
  const MenuSource& Source() const noexcept { return source_; }

 private:
  struct Level {
    std::uint16_t list = 0;
    std::size_t mark = 0;
  };

  // The page turn of the last action: the mark before it, and the action that
  // the same button produces if the reader holds it.
  struct Turn {
    std::size_t from = 0;
    Action hold = Action::kNone;
  };

  // Opens `list` one level below the open list.
  void Enter(std::uint16_t list) noexcept;
  // Goes up a list, or closes the menu from the top list. Returns whether the
  // menu closed.
  bool Up() noexcept;
  // Moves the mark to the last item if the list has become shorter than the
  // mark's position.
  void Hold() noexcept;
  // Acts on the marked item.
  Result ActOnMark() noexcept;
  // Does what the source asks for after a choice.
  Result Follow(MenuAfter after) noexcept;
  // Marks the first item of the page that is kSkipPages after or before the page
  // of item `from`. Stops at the last or the first page of the list.
  Result Skip(std::size_t from, bool ahead) noexcept;

  MenuSource& source_;
  std::array<Level, kMostDepth> levels_{};
  std::size_t depth_ = 0;
  std::optional<Turn> turned_;
  MenuRoom room_{.whole = INT32_MAX, .footed = INT32_MAX, .most = SIZE_MAX};
};

}  // namespace bn::ui
