#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "reader/actions.h"

// A menu: lists, one inside another, of what a screen offers, gone through
// with the actions (reader/actions.h). It is the same for every screen and
// knows nothing of drawing: what a list holds is asked of the screen it is
// for (MenuSource) whenever it is wanted, so a list can be made as it is
// asked for (the sizes a fonts image has, the books on the card, the links
// of the page shown), and the screen draws what List(), Mark() and
// FirstShown() say is to be shown.
//
//   next, previous      the mark to the item after, or before, round the list
//   select, next chapter  the item marked: a list is opened, an option or an
//                       action chosen
//   back, previous chapter  up to the list it was opened from; from the top
//                       the menu is closed
//   menu                the menu closed, from any list
//
// A list opened has its mark on the option that is in force, if it has one,
// and on its first item if not. Choosing is the screen's, which says
// whether the menu stays where it is, goes up a list, or is closed. Lists
// go kMostDepth deep: one asked for deeper is not opened.

namespace bn::reader {

// What the menu does once an option or an action is chosen.
enum class MenuAfter : std::uint8_t {
  kStay,   // It stays on the list.
  kUp,     // It goes up to the list this one was opened from.
  kClose,  // It is closed.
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

// Whoever a menu is for: what its lists hold, and what choosing does. A
// list is a number of the screen's own.
class MenuSource {
 public:
  virtual std::string MenuTitle(std::uint16_t list) const = 0;
  virtual std::size_t MenuCount(std::uint16_t list) const = 0;
  // The text an item is shown with, and what it is.
  virtual std::string MenuLabel(std::uint16_t list, std::size_t index) const = 0;
  virtual MenuItem MenuItemAt(std::uint16_t list, std::size_t index) const = 0;
  // An option or an action chosen.
  virtual MenuAfter MenuChoose(std::uint16_t list, std::size_t index) = 0;

 protected:
  ~MenuSource() = default;  // Never destroyed through the interface.
};

class Menu {
 public:
  static constexpr std::size_t kMostDepth = 6;

  // What an action came to.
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
  // is marked. Only while the menu is open.
  std::uint16_t List() const noexcept { return levels_[depth_ - 1].list; }
  std::size_t Depth() const noexcept { return depth_; }
  std::size_t Mark() const noexcept { return levels_[depth_ - 1].mark; }
  // The first of the list's items to show where `rows` of them fit: the
  // window of so many that holds the mark, a whole window at a time.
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
  // Goes up a list, and closes the menu from the top. True if it is closed.
  bool Up() noexcept;
  // The mark held within the list, which may have changed since.
  void Hold() noexcept;

  MenuSource& source_;
  std::array<Level, kMostDepth> levels_{};
  std::size_t depth_ = 0;
};

}  // namespace bn::reader
