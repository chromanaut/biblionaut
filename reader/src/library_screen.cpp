#include "reader/library_screen.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/input.h"
#include "core/storage.h"
#include "draw/font.h"
#include "layout/reading_choices.h"
#include "reader/actions.h"
#include "reader/book_menu.h"
#include "reader/book_shelf.h"
#include "reader/glyph_panel.h"
#include "reader/log_line.h"
#include "reader/menu.h"
#include "reader/row_spots.h"
#include "reader/sleep_drawer.h"

namespace bn::reader {

LibraryScreen::LibraryScreen(Desk& desk, BookShelf& shelf, core::Clock& clock, core::TraceStream& stream) noexcept
    : desk_(desk), shelf_(shelf), clock_(clock), stream_(stream) {
  name_.reserve(core::Storage::kMaxPath);
}

void LibraryScreen::ShowCardWarning(std::uint16_t margin) noexcept {
  cardWarning_ = true;
  Enter(false, margin, false, false);
}

void LibraryScreen::Enter(bool open, std::uint16_t margin, bool touch, bool hints) noexcept {
  showing_ = false;
  listing_ = false;
  entering_ = false;
  list_.Clear();
  spots_ = {};
  finger_.Cancel();
  chosen_ = false;
  margin_ = margin;
  frame_ = {.touch = touch, .hints = hints, .mark = !touch, .back = open};
  count_ = 0;
  listings_ = 0;
  drawDue_ = false;
  done_ = false;
  empty_ = false;
  down_ = false;
  sleep_ = SleepStage::kAwake;
  // A foreground import can have lent the panel's buffers to the importer.
  if (cardWarning_ && !desk_.panel.TakeMemoryBack()) {
    stream_.SendText("library: cannot allocate memory for the card warning");
    sleep_ = SleepStage::kAsleep;
    return;
  }
  layout::ReadingChoices choices;
  choices.kind = draw::FaceRole::kSerif;
  choices.pageWidth = static_cast<std::uint16_t>(std::max<std::int32_t>(desk_.panel.PageWidth() - 2 * margin, 1));
  choices.pageHeight = static_cast<std::uint16_t>(std::max<std::int32_t>(desk_.panel.PageHeight() - 2 * margin, 1));
  choices.pageMargin = margin;
  if (!desk_.setting.Choose(choices)) {
    choices.kind = draw::FaceRole::kSans;
    if (!desk_.setting.Choose(choices)) {
      stream_.SendText("library: no regular serif or sans face");
      sleep_ = SleepStage::kAsleep;
      return;
    }
  }
  if (cardWarning_) {
    drawDue_ = true;
    return;
  }
  // The books of the page that holds the open book, whichever of its rows
  // the book is in, or of the first page.
  using From = BookShelf::Window::From;
  constexpr std::size_t kRows = RowSpots::kMostRows;
  entering_ = true;
  if (open && !shelf_.Name().empty()) {
    BeginListing({.from = From::kName, .name = shelf_.Name(), .before = kRows - 1, .after = kRows});
  } else {
    BeginListing({.from = From::kStart, .after = kRows});
  }
}

void LibraryScreen::BeginListing(const BookShelf::Window& window) noexcept {
  list_.Forget();
  shelf_.BeginList(window);
  listing_ = true;
  listingSince_ = clock_.NowUs();
  ++listings_;
}

void LibraryScreen::Listed(core::StorageStatus status) noexcept {
  listing_ = false;
  status_ = status;
  const bool entering = entering_;
  entering_ = false;
  if (status != core::StorageStatus::kOk) {
    list_.Clear();
    drawDue_ = true;
    return;
  }
  const std::vector<std::string>& names = shelf_.Listed();
  list_.Set(shelf_.Books(), shelf_.ListedFirst(), names, shelf_.OpenPlace());
  LogLine line;
  line.Text("library: listed ");
  if (shelf_.Books() == 0) {
    line.Text("0 books");
  } else if (names.empty()) {
    line.Text("none of ").Number(shelf_.Books()).Text(" books");
  } else {
    line.Text("books ").Number(shelf_.ListedFirst() + 1).Text(" to ").Number(shelf_.ListedFirst() + names.size());
    line.Text(" of ").Number(shelf_.Books());
  }
  line.Text(" in ").Number((clock_.NowUs() - listingSince_) / 1000).Text(" ms");
  stream_.SendText(line.View());
  if (shelf_.Books() == 0) {
    drawDue_ = true;
    return;
  }
  if (entering) {
    // A change of case can move the open book outside the old window.
    // Try its new spelling once, even if the folder changes again.
    if (listings_ == 1 && !shelf_.OpenPlace() && !shelf_.OtherSpelling().empty()) {
      constexpr std::size_t kRows = RowSpots::kMostRows;
      entering_ = true;
      BeginListing({.from = BookShelf::Window::From::kName,
                    .name = shelf_.OtherSpelling(),
                    .before = kRows - 1,
                    .after = kRows});
      return;
    }
    menu_.Open(0);
  } else {
    menu_.MarkAt(menu_.Mark());
  }
  ShowMark();
}

void LibraryScreen::ShowMark() noexcept {
  const Menu::Page page = menu_.PageIn(desk_.drawer.ListRoom(desk_.panel, margin_, frame_));
  if (list_.Holds(page.first, page.count)) {
    drawDue_ = true;
    return;
  }
  // Each listing keeps the most rows that a page can have. The pages before
  // and after the one shown begin next to a book whose name the list holds.
  using From = BookShelf::Window::From;
  constexpr std::size_t kRows = RowSpots::kMostRows;
  const std::size_t end = page.first + page.count;
  if (page.first == 0) {
    BeginListing({.from = From::kStart, .after = kRows});
  } else if (end >= list_.MenuCount(0)) {
    BeginListing({.from = From::kEnd, .before = kRows});
  } else if (const std::string_view before = list_.NameAt(page.first - 1); !before.empty()) {
    BeginListing({.from = From::kPastName, .name = before, .after = kRows});
  } else if (const std::string_view after = list_.NameAt(end); !after.empty()) {
    BeginListing({.from = From::kName, .name = after, .before = kRows});
  } else {
    // Only where the books changed while the library listed them.
    menu_.MarkAt(0);
    BeginListing({.from = From::kStart, .after = kRows});
  }
}

MenuItem LibraryList::MenuItemAt(std::uint16_t, std::size_t index) const {
  return {.kind = MenuItem::Kind::kOption, .current = current_ == index};
}

MenuText LibraryList::MenuTextAt(std::uint16_t, std::size_t index) const {
  return {.label = std::string(BookMenu::BookLabel(NameAt(index)))};
}

MenuAfter LibraryList::MenuChoose(std::uint16_t, std::size_t index) {
  chosen_ = index;
  return MenuAfter::kClose;
}

void LibraryScreen::DrawEmpty() noexcept {
  if (cardWarning_) {
    desk_.drawer.DrawNote("Memory card incompatible",
                          "This reader cannot use this card reliably. It has stopped accessing the card to protect "
                          "your books and reading progress. Insert a different, high-quality memory card and restart "
                          "the reader.",
                          desk_.panel, margin_);
    stream_.SendText("library: Memory card incompatible");
    return;
  }
  const bool absent = status_ == core::StorageStatus::kAbsent;
  const bool empty = status_ == core::StorageStatus::kOk || status_ == core::StorageStatus::kNotFound;
  const auto title = absent ? "No memory card" : empty ? "No books" : "Cannot read books folder";
  const auto text = absent  ? "Insert a memory card with EPUB files in its books folder."
                    : empty ? "Copy EPUB files to the books folder on the memory card."
                            : "Check the memory card.";
  desk_.drawer.DrawNote(title, std::string(text) + " Press Confirm or tap to try again.", desk_.panel, margin_);
  LogLine line;
  line.Text("library: ").Text(title).Text(" (").Text(core::StorageStatusName(status_)).Text(")");
  stream_.SendText(line.View());
}

void LibraryScreen::Draw() noexcept {
  if (list_.MenuCount(0) == 0) {
    spots_ = {};
    DrawEmpty();
    desk_.panel.Show(GlyphPanel::Change::kTurn);
    showing_ = true;
    return;
  }
  spots_ = desk_.drawer.Draw(menu_, desk_.panel, margin_, frame_);
  menu_.UseRoom(spots_.room);
  desk_.panel.Show(GlyphPanel::Change::kTurn);
  showing_ = true;
  LogLine line;
  line.Text("library: ").Count(list_.MenuCount(0), " book", " books").Text(", the mark on ").Number(menu_.Mark() + 1);
  stream_.SendText(line.View());
}

void LibraryScreen::OnInput(const core::InputEvent& event) noexcept {
  if (sleep_ != SleepStage::kAwake || done_ || (cardWarning_ && !down_)) {
    return;
  }
  const auto input = finger_.Read(event, down_ ? MenuGestures{} : spots_.Gestures());
  if (!input || count_ == waiting_.size() ||
      (input->event.kind != core::InputEventKind::kTouch && ActionOf(input->event) == Action::kNone)) {
    return;
  }
  waiting_[(first_ + count_) % waiting_.size()] = *input;
  ++count_;
}

void LibraryScreen::Sleep() noexcept {
  if (!done_ && sleep_ == SleepStage::kAwake) {
    count_ = 0;
    sleep_ = SleepStage::kRequested;
  }
}

bool LibraryScreen::Idle() const noexcept {
  return !showing_ && !listing_ && !drawDue_ && sleep_ == SleepStage::kAwake && !done_ && count_ == 0 &&
         !desk_.display.Busy();
}

bool LibraryScreen::WorkWaiting() const noexcept {
  if (Resting() || done_) {
    return false;
  }
  return showing_ ? desk_.panel.WorkWaiting() : listing_ || drawDue_ || count_ != 0 || sleep_ != SleepStage::kAwake;
}

void LibraryScreen::PanelFailed() noexcept {
  stream_.SendText("library: the panel failed, press a button to try again");
  down_ = true;
  finger_.Cancel();
  showing_ = false;
  count_ = 0;
}

void LibraryScreen::Tick() noexcept {
  if (done_ || Resting()) {
    return;
  }
  if (down_) {
    if (sleep_ != SleepStage::kAwake) {
      sleep_ = SleepStage::kAsleep;
    } else if (count_ != 0) {
      count_ = 0;
      if (desk_.panel.StartAgain()) {
        down_ = false;
        Draw();
      }
    }
    return;
  }
  const std::uint64_t now = clock_.NowUs();
  if (showing_) {
    const bool hurry = sleep_ == SleepStage::kRequested || count_ != 0;
    const GlyphPanel::Turn turn = desk_.panel.Tick(now + 20'000, hurry);
    if (turn == GlyphPanel::Turn::kFailed) {
      PanelFailed();
    } else if (turn == GlyphPanel::Turn::kShown) {
      showing_ = false;
    }
    return;
  }
  // The library lists the books while the panel refreshes.
  if (listing_ && sleep_ != SleepStage::kAwake) {
    shelf_.CancelList();
    listing_ = false;
    entering_ = false;
  }
  if (listing_) {
    if (const auto status = shelf_.ListTurn()) {
      Listed(*status);
    }
    return;
  }
  if (desk_.panel.Busy(now)) {
    if (desk_.panel.Failed()) {
      PanelFailed();
    }
    return;
  }
  if (sleep_ == SleepStage::kRequested) {
    if (cardWarning_) {
      // Leave the warning visible through sleep, even if sleep was already pending.
      if (drawDue_) {
        drawDue_ = false;
        Draw();
      }
      sleep_ = SleepStage::kBand;
      return;
    }
    desk_.drawer.DrawBand(SleepDrawer::AsleepLine(desk_.wakeOnPress), desk_.panel, margin_);
    desk_.panel.Show(GlyphPanel::Change::kTurn);
    showing_ = true;
    sleep_ = SleepStage::kBand;
    return;
  }
  if (sleep_ == SleepStage::kBand) {
    if (desk_.display.Sleep() || desk_.display.Failed()) {
      sleep_ = SleepStage::kAsleep;
    }
    return;
  }
  if (drawDue_) {
    drawDue_ = false;
    Draw();
    return;
  }
  if (count_ != 0) {
    Take(Pop());
  }
}

MenuInput LibraryScreen::Pop() noexcept {
  const MenuInput input = waiting_[first_];
  first_ = (first_ + 1) % waiting_.size();
  --count_;
  return input;
}

std::optional<core::InputEvent> LibraryScreen::NextInput() noexcept {
  while (count_ != 0) {
    const MenuInput input = Pop();
    if (input.swipe == Swipe::kNone) {
      return input.event;
    }
  }
  return std::nullopt;
}

void LibraryScreen::Take(const MenuInput& input) noexcept {
  const auto& event = input.event;
  const bool touch = event.kind == core::InputEventKind::kTouch;
  const bool changed = frame_.mark == touch;
  frame_.mark = !touch;
  frame_.touch = frame_.touch || touch;
  Menu::Result result = Menu::Result::kNothing;
  if (input.swipe != Swipe::kNone) {
    result = menu_.Tap(spots_.ForSwipe(input.swipe));
  } else if (list_.MenuCount(0) == 0) {
    if (!touch && ActionOf(event) != Action::kSelect) {
      return;
    }
    result = Menu::Result::kClosed;
  } else if (touch) {
    const auto x = std::int32_t{desk_.panel.PageWidth()} * event.across / 1000;
    const auto y = std::int32_t{desk_.panel.PageHeight()} * event.down / 1000;
    result = menu_.Tap(spots_.At(x, y));
  } else if (frame_.back || (ActionOf(event) != Action::kBack && ActionOf(event) != Action::kMenu)) {
    result = menu_.Act(ActionOf(event));
  }
  if (result == Menu::Result::kClosed) {
    last_ = event;
    empty_ = list_.MenuCount(0) == 0;
    // A row chosen is on the page drawn, whose books the list holds.
    if (const std::optional<std::size_t> index = list_.Chosen()) {
      name_ = list_.NameAt(*index);
      chosen_ = true;
    }
    desk_.Release();
    list_.Clear();
    shelf_.ForgetListed();
    done_ = true;
  } else if (changed || result != Menu::Result::kNothing) {
    ShowMark();
    if (drawDue_) {
      drawDue_ = false;
      Draw();
    }
  }
}

}  // namespace bn::reader
