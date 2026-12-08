#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "reader/actions.h"

// A menu: nested lists of what a screen offers, navigated with the actions
// (reader/actions.h). It is the same for every screen and knows nothing
// about drawing. The menu asks the screen it is for (MenuSource) for a
// list's contents whenever it needs them, so the screen can build a list
// when the menu asks for it (the sizes a fonts image has, the books on the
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

// The screen a menu is for: what its lists hold, and what choosing does. A
// list is a number that the screen assigns.
class MenuSource {
 public:
  virtual std::string MenuTitle(std::uint16_t list) const = 0;
  virtual std::size_t MenuCount(std::uint16_t list) const = 0;
  // The text the menu shows for an item, and what the item is.
  virtual std::string MenuLabel(std::uint16_t list, std::size_t index) const = 0;
  virtual MenuItem MenuItemAt(std::uint16_t list, std::size_t index) const = 0;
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

  MenuSource& source_;
  std::array<Level, kMostDepth> levels_{};
  std::size_t depth_ = 0;
};

}  // namespace bn::reader
