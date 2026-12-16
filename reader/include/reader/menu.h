#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "reader/actions.h"

// A menu: nested lists of what a screen offers, navigated with the actions
// (reader/actions.h). It is the same for every screen and knows nothing
// about drawing. The menu requests a list's contents from its screen
// (MenuSource) whenever it needs them, so the screen can build a list
// when the menu requests it (the sizes a fonts image has, the books on the
// card, the links of the page shown). The screen draws what List(), Mark()
// and FirstShown() return.
//
//   next, previous      moves the mark to the next or previous item,
//                       wrapping around the list
//   select, next chapter  acts on the marked item: opens a list, or chooses
//                       an option or an action
//   back, previous chapter  goes up to the list it was opened from; from
//                       the top list, closes the menu
//   menu                closes the menu, from any list
//
// Tap() acts on a tap on what MenuDrawer drew for a touch screen
// (MenuDrawer::Spots::At()): a tap on an item marks the item and acts on it
// as select does, a tap on the back mark in the title bar acts as back
// does, and a tap on Previous or Next at the foot of a long list moves the
// mark to the first item of the window before or after the one shown. A
// device with buttons and a touch screen has both. The book viewer
// passes Tap() each touch in its menu on the T5 and the PaperS3, whose
// touch panels report where a finger lands (reader/book_viewer.h).
//
// An opened list puts its mark on the option in force, if it has one, and
// otherwise on its first item. Choosing is up to the screen, which decides
// whether the menu stays on the list, goes up a list, or closes. Lists nest
// at most kMostDepth deep: the menu does not open a list deeper than that.

namespace bn::reader {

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
    kAction,  // or does something.
  };
  Kind kind = Kind::kAction;
  std::uint16_t list = 0;  // kList: the list it opens.
  bool current = false;    // kOption: it is the one in force.
};

// What a tap on a list that MenuDrawer drew landed on
// (MenuDrawer::Spots::At()), and which list that was: the list's number and
// how deep the menu was. A default tap lands on nothing.
struct MenuTap {
  enum class Kind : std::uint8_t {
    kNothing,  // Nothing that acts on a tap.
    kItem,     // The item `index`.
    kBack,     // The back mark in the title bar.
    kEarlier,  // Previous, at the foot of a long list: `index` is the first item of the window before the one shown.
    kLater,    // Next, at the foot: `index` is the first item of the window after it.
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
  virtual std::size_t MenuCount(std::uint16_t list) const = 0;
  // The text the menu shows for an item, and what the item is.
  virtual std::string MenuLabel(std::uint16_t list, std::size_t index) const = 0;
  virtual MenuItem MenuItemAt(std::uint16_t list, std::size_t index) const = 0;
  // How many levels an item is nested under the items before it, in a list
  // that shows a tree, such as a table of contents: its text is indented by
  // that much. A list where nothing is nested leaves this out.
  virtual std::size_t MenuIndent(std::uint16_t /*list*/, std::size_t /*index*/) const { return 0; }
  // A paragraph that the drawer places below the list's items, such as a
  // sample of text in the size that the list chooses, or nothing. The text
  // stays valid while the menu is drawn.
  virtual std::string_view MenuSample(std::uint16_t /*list*/) const { return {}; }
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
  // panel still showed. So does a tap on an item or a window that the list
  // no longer has. A tap on an item that opens a list, where the menu is
  // already kMostDepth deep, moves the mark to it and opens nothing.
  Result Tap(MenuTap tap) noexcept;

  // The list shown, how deep it is (1 at the top), and which of its items
  // is marked. Call only while the menu is open.
  std::uint16_t List() const noexcept { return levels_[depth_ - 1].list; }
  std::size_t Depth() const noexcept { return depth_; }
  std::size_t Mark() const noexcept { return levels_[depth_ - 1].mark; }
  // The first of the list's items to show where `rows` of them fit: the
  // start of the window of `rows` items that holds the mark. The window
  // moves a whole window at a time.
  std::size_t FirstShown(std::size_t rows) const noexcept;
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
};

}  // namespace bn::reader
