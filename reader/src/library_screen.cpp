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
#include "reader/book_input.h"
#include "reader/book_menu.h"
#include "reader/book_shelf.h"
#include "reader/glyph_panel.h"
#include "reader/log_line.h"
#include "reader/menu.h"
#include "reader/row_spots.h"
#include "reader/sleep_drawer.h"

namespace bn::reader {

LibraryScreen::LibraryScreen(Desk& desk, BookShelf& shelf, core::Storage& storage, core::Clock& clock,
                             core::TraceStream& stream) noexcept
    : desk_(desk), shelf_(shelf), clock_(clock), stream_(stream), index_(storage, shelf.Workspace()) {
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
  menu_.ForgetDrawn();
  menu_.UseFrame({.touch = touch, .hints = hints, .mark = !touch, .back = open});
  input_.ClearQueue();
  rowsCount_ = 0;
  reading_ = false;
  if (cardWarning_) {
    index_.Release();
  }
  chosen_ = false;
  margin_ = margin;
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
  rowsCount_ = 0;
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
    menu_.TheMenu().Open(0);
  } else {
    menu_.TheMenu().MarkAt(menu_.TheMenu().Mark());
  }
  ShowMark();
}

void LibraryScreen::ShowMark() noexcept {
  const Menu::Page page = menu_.TheMenu().PageIn(desk_.drawer.ListRoom(desk_.panel, margin_, menu_.Frame()));
  if (list_.Holds(page.first, page.count)) {
    if (page.first == rowsFirst_ && page.count == rowsCount_) {
      drawDue_ = true;
    } else {
      BeginRows(page);
    }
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
    menu_.TheMenu().MarkAt(0);
    BeginListing({.from = From::kStart, .after = kRows});
  }
}

void LibraryScreen::BeginRows(const Menu::Page& page) noexcept {
  rowsFirst_ = page.first;
  rowsCount_ = page.count;
  list_.UseRows(0, {});
  index_.BeginRead(list_.Names(page.first, page.count));
  reading_ = true;
}

void LibraryScreen::RowsRead() noexcept {
  reading_ = false;
  list_.UseRows(rowsFirst_, index_.Rows());
  drawDue_ = true;
}

void LibraryScreen::SaveOpenBook() noexcept {
  const std::uint64_t began = clock_.NowUs();
  const core::StorageStatus status = index_.Save();
  LogLine line;
  line.Text("library: the open book's row ");
  if (status == core::StorageStatus::kOk) {
    line.Text("is saved, in ").Number((clock_.NowUs() - began) / 1000).Text(" ms");
  } else {
    line.Text("could not be saved (").Text(core::StorageStatusName(status)).Text(")");
  }
  stream_.SendText(line.View());
}

MenuItem LibraryList::MenuItemAt(std::uint16_t, std::size_t index) const {
  return {.kind = MenuItem::Kind::kOption, .current = current_ == index, .second = true};
}

MenuText LibraryList::MenuTextAt(std::uint16_t, std::size_t index) const {
  const BookRow row = index >= rowsFirst_ && index - rowsFirst_ < rows_.size() ? rows_[index - rowsFirst_] : BookRow{};
  MenuText text;
  text.label = std::string(row.title.empty() ? BookMenu::BookLabel(NameAt(index)) : row.title);
  text.second = std::string(row.author);
  text.secondItalic = true;
  if (row.isNew) {
    text.value = "New";
  } else if (row.share && row.share->exact && row.share->percent >= 100) {
    text.value = "Finished";
  } else if (row.share) {
    text.value = (row.share->exact ? "" : "~") + std::to_string(row.share->percent) + "%";
  }
  return text;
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
    menu_.ForgetDrawn();
    DrawEmpty();
    desk_.panel.Show(GlyphPanel::Change::kTurn);
    showing_ = true;
    return;
  }
  menu_.Draw(desk_.drawer, desk_.panel, margin_);
  desk_.panel.Show(GlyphPanel::Change::kTurn);
  showing_ = true;
  LogLine line;
  line.Text("library: ")
      .Count(list_.MenuCount(0), " book", " books")
      .Text(", the mark on ")
      .Number(menu_.TheMenu().Mark() + 1);
  stream_.SendText(line.View());
}

void LibraryScreen::OnInput(const core::InputEvent& event) noexcept {
  if (sleep_ != SleepStage::kAwake || done_ || (cardWarning_ && !down_)) {
    return;
  }
  const auto input = input_.FollowMenu(event, down_ ? MenuGestures{} : menu_.Gestures());
  if (!input) {
    return;
  }
  if (const auto press = input_.Read(input->event, false, input->swipe)) {
    // A full queue keeps its oldest presses.
    static_cast<void>(input_.Push(*press));
  }
}

void LibraryScreen::Sleep() noexcept {
  if (!done_ && sleep_ == SleepStage::kAwake) {
    input_.ClearQueue();
    sleep_ = SleepStage::kRequested;
  }
}

bool LibraryScreen::Idle() const noexcept {
  return !showing_ && !listing_ && !reading_ && !index_.SaveDue() && !drawDue_ && sleep_ == SleepStage::kAwake &&
         !done_ && input_.Empty() && !desk_.display.Busy();
}

bool LibraryScreen::WorkWaiting() const noexcept {
  if (Resting() || done_) {
    return false;
  }
  return showing_
             ? desk_.panel.WorkWaiting()
             : listing_ || reading_ || index_.SaveDue() || drawDue_ || !input_.Empty() || sleep_ != SleepStage::kAwake;
}

void LibraryScreen::PanelFailed() noexcept {
  stream_.SendText("library: the panel failed, press a button to try again");
  down_ = true;
  showing_ = false;
  input_.ClearQueue();
}

void LibraryScreen::Tick() noexcept {
  if (done_ || Resting()) {
    return;
  }
  if (down_) {
    if (sleep_ != SleepStage::kAwake) {
      sleep_ = SleepStage::kAsleep;
    } else if (!input_.Empty()) {
      input_.ClearQueue();
      if (desk_.panel.StartAgain()) {
        down_ = false;
        Draw();
      }
    }
    return;
  }
  const std::uint64_t now = clock_.NowUs();
  if (showing_) {
    const bool hurry = sleep_ == SleepStage::kRequested || !input_.Empty();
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
    // The open book's row must still find its place in the index.
    if (index_.OpenUnsaved()) {
      index_.BeginRead({});
      reading_ = true;
    }
  }
  if (listing_) {
    if (const auto status = shelf_.ListTurn()) {
      Listed(*status);
    }
    return;
  }
  // It also reads what the rows show, and saves the open book's row once the
  // page is on its way to the panel. A sleep request waits for both: without
  // them the index would keep the book's older progress.
  if (reading_) {
    if (!index_.ReadStep()) {
      RowsRead();
    }
    return;
  }
  if (index_.SaveDue() && (!drawDue_ || sleep_ != SleepStage::kAwake)) {
    SaveOpenBook();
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
  if (!input_.Empty()) {
    Take(input_.Pop());
  }
}

void LibraryScreen::Take(const BookPress& press) noexcept {
  // A touch that does nothing else still has the list drawn without the mark.
  const bool markGone = press.touch && menu_.NoteTouch();
  Menu::Result result = Menu::Result::kNothing;
  if (list_.MenuCount(0) == 0 && press.swipe == Swipe::kNone) {
    // The note that there are no books, which Confirm or a tap ends.
    if (!press.touch && press.action != Action::kSelect) {
      return;
    }
    result = Menu::Result::kClosed;
  } else {
    result = menu_.Take(press);
  }
  if (result == Menu::Result::kClosed) {
    last_ = EventOf(press);
    empty_ = list_.MenuCount(0) == 0;
    // A row chosen is on the page drawn, whose books the list holds.
    if (const std::optional<std::size_t> index = list_.Chosen()) {
      name_ = list_.NameAt(*index);
      chosen_ = true;
    }
    desk_.Release();
    list_.Clear();
    index_.Release();
    shelf_.ForgetListed();
    done_ = true;
  } else if (markGone || result != Menu::Result::kNothing) {
    ShowMark();
    if (drawDue_) {
      drawDue_ = false;
      Draw();
    }
  }
}

}  // namespace bn::reader
