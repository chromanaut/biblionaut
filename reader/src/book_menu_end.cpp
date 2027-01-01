#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "core/utf8.h"
#include "reader/book_menu.h"
#include "ui/actions.h"
#include "ui/menu.h"
#include "ui/menu_drawer.h"
#include "ui/screen_input.h"

// The page at the end of a book: a list of the menu that the book viewer opens
// where a press forward finds nothing after the page shown.

namespace bn::reader {

namespace {

// Its rows.
enum EndRow : std::uint8_t { kBooksRow, kReturnRow };

}  // namespace

void BookMenu::OpenEnd(std::string_view book, bool fromLastPage) noexcept {
  endBook_ = book;
  endFromLastPage_ = fromLastPage;
  chosenFootnote_.reset();
  menu_.Open(kEnd);
}

ui::MenuGestures BookMenu::Gestures() const noexcept {
  return AtEnd() ? ui::MenuGestures{.leftEdge = true} : menu_.Gestures();
}

std::string BookMenu::EndTitle() const {
  if (endBook_.empty()) {
    return "End of the book";
  }
  // As many bytes of the book's title as the line above a page shows at most.
  std::string title("End of ");
  title.append(endBook_, 0, core::WholeCharacterBytes(endBook_, ui::MenuDrawer::kMostLineBytes));
  if (endBook_.size() > ui::MenuDrawer::kMostLineBytes) {
    title.erase(title.find_last_not_of(' ') + 1);
    title += "\xE2\x80\xA6";
  }
  return title;
}

ui::MenuText BookMenu::EndTextAt(std::size_t index) const {
  if (index == kBooksRow) {
    return {.label = "Books", .opens = true};
  }
  return {.label = endFromLastPage_ ? "Back to the last page" : "Back to where you were"};
}

ui::MenuAfter BookMenu::EndChoose(std::size_t index) {
  if (index == kBooksRow) {
    owner_.MenuBooks();
  }
  return ui::MenuAfter::kClose;
}

BookMenu::Took BookMenu::TakeAtEnd(const ui::ScreenPress& press) noexcept {
  ui::ScreenPress taken = press;
  if (press.touch) {
    const ui::MenuTap tap = menu_.Lists().TapOf(press);
    // Off the rows, a tap where a page of the book turns back returns to the page
    // shown before, as a swipe back does anywhere.
    const bool back = press.swipe == ui::Swipe::kRight ||
                      (press.swipe == ui::Swipe::kNone && tap.kind == ui::MenuTap::Kind::kNothing &&
                       ui::PageTouchAction(press.across) == ui::Action::kPrevious);
    ui::LogTouch(stream_, "book", press, "at the end of the book", TapName(back ? ui::MenuTap::Kind::kBack : tap.kind),
                 tap.kind == ui::MenuTap::Kind::kItem ? tap.index + 1 : 0);
    if (back) {
      Close();
      return Took::kClosed;
    }
  } else if (press.action == ui::Action::kPrevious || press.action == ui::Action::kPreviousChapter) {
    taken.action = ui::Action::kBack;
  } else if (press.action == ui::Action::kNextChapter) {
    taken.action = ui::Action::kNext;
  }
  return TookOf(menu_.Take(taken));
}

}  // namespace bn::reader
