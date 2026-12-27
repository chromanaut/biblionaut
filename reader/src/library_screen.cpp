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
#include "core/log_line.h"
#include "core/storage.h"
#include "draw/font.h"
#include "layout/reading_choices.h"
#include "reader/book_menu.h"
#include "reader/book_shelf.h"
#include "reader/reading_order.h"
#include "reader/sleep_drawer.h"
#include "ui/actions.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/row_picture.h"
#include "ui/screen_input.h"

namespace bn::reader {
namespace {

// A listing keeps the most rows that a page can have.
constexpr std::size_t kRows = LibraryScreen::kMostListed;

using From = BookShelf::Window::From;

}  // namespace

LibraryScreen::LibraryScreen(ui::Desk& desk, BookShelf& shelf, core::Storage& storage, core::Clock& clock,
                             core::TraceStream& stream) noexcept
    : desk_(desk),
      shelf_(shelf),
      clock_(clock),
      stream_(stream),
      index_(storage, shelf.Workspace()),
      title_(storage, shelf.Workspace()),
      covers_(storage, clock, stream) {
  name_.reserve(core::Storage::kMaxPath);
}

void LibraryScreen::ShowCardWarning(std::uint16_t margin) noexcept {
  cardWarning_ = true;
  Enter(false, margin, false, false);
}

void LibraryScreen::Enter(bool open, std::uint16_t margin, bool touch, bool hints) noexcept {
  showing_ = false;
  orderDue_ = false;
  listing_ = false;
  entering_ = false;
  list_.Clear();
  order_.Begin({});
  menu_.ForgetDrawn();
  menu_.UseFrame({.touch = touch, .hints = hints, .mark = !touch, .back = open});
  input_.ClearQueue();
  rowsCount_ = 0;
  rowsDue_ = false;
  EndExtras();
  titlesToShow_ = false;
  shownCovers_.fill(std::nullopt);
  if (cardWarning_) {
    index_.Release();
    covers_.Forget();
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
  desk_.panel.UseOwnPictures(covers_.Bytes());
  // The shelf's name stays as it is until the library ends.
  order_.Begin(open ? std::string_view(shelf_.Name()) : std::string_view());
  index_.BeginOrder(order_);
  orderDue_ = true;
  listingSince_ = clock_.NowUs();
}

void LibraryScreen::OrderRead() noexcept {
  orderDue_ = false;
  core::LogLine line;
  line.Text("library: found when ")
      .Count(order_.Count(), " book was", " books were")
      .Text(" read in ")
      .Number((clock_.NowUs() - listingSince_) / 1000)
      .Text(" ms");
  stream_.SendText(line.View());
  entering_ = true;
  BeginListing({.from = From::kStart, .after = kRows});
}

void LibraryScreen::BeginListing(const BookShelf::Window& window) noexcept {
  EndExtras();
  list_.Forget();
  rowsCount_ = 0;
  rowsDue_ = false;
  shelf_.BeginList(window, &order_);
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
  const std::vector<ListedBook>& books = shelf_.Listed();
  // Only a listing from the first book on says whether that is the open one.
  const std::size_t first = shelf_.ListedFirst();
  const bool openFirst =
      first != 0 || books.empty() ? list_.OpenFirst() : books.front().read >= ReadingOrder::kOpenInOtherCase;
  list_.Set(shelf_.Books(), first, books, openFirst);
  core::LogLine line;
  line.Text("library: listed ");
  if (shelf_.Books() == 0) {
    line.Text("0 books");
  } else if (books.empty()) {
    line.Text("none of ").Number(shelf_.Books()).Text(" books");
  } else {
    line.Text("books ").Number(first + 1).Text(" to ").Number(first + books.size());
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
  const ui::Menu::Page page = menu_.TheMenu().PageIn(desk_.drawer.ListRoom(desk_.panel, margin_, menu_.Frame()));
  if (list_.Holds(page.first, page.count)) {
    if (page.first == rowsFirst_ && page.count == rowsCount_) {
      drawDue_ = true;
    } else {
      BeginRows(page);
    }
    return;
  }
  // The pages before and after the one shown begin next to a book whose name the
  // list holds.
  const std::size_t end = page.first + page.count;
  if (page.first == 0) {
    BeginListing({.from = From::kStart, .after = kRows});
  } else if (end >= list_.MenuCount(0)) {
    BeginListing({.from = From::kEnd, .before = kRows});
  } else if (const ListedBook* before = list_.At(page.first - 1); before != nullptr) {
    BeginListing({.from = From::kPastName, .name = before->name, .read = before->read, .after = kRows});
  } else if (const ListedBook* after = list_.At(end); after != nullptr) {
    BeginListing({.from = From::kName, .name = after->name, .read = after->read, .before = kRows});
  } else {
    // Only where the books changed while the library listed them.
    menu_.TheMenu().MarkAt(0);
    BeginListing({.from = From::kStart, .after = kRows});
  }
}

void LibraryScreen::BeginRows(const ui::Menu::Page& page) noexcept {
  EndExtras();
  rowsFirst_ = page.first;
  rowsCount_ = page.count;
  list_.UseRows(0, {});
  index_.BeginRead(list_.Books(page.first, page.count));
  rowsDue_ = true;
  titlesToShow_ = false;
  shownCovers_.fill(std::nullopt);
}

void LibraryScreen::RowsRead() noexcept {
  rowsDue_ = false;
  list_.UseRows(rowsFirst_, index_.Rows());
  list_.UsePart(index_.OpenPart());
  drawDue_ = true;
  titlesDue_ = true;
  titleAt_ = 0;
  waitUntil_ = clock_.NowUs() + kTitleWaitUs;
  BeginCovers();
}

void LibraryScreen::BeginCovers() noexcept {
  const bool openFirst = list_.OpenFirst() && rowsFirst_ == 0;
  const auto room = [this](std::size_t index) {
    return desk_.drawer.PictureRoom(list_.MenuItemAt(0, index), desk_.panel, margin_);
  };
  // Every row but the open book's is like the one after it.
  covers_.Begin({.books = list_.Books(rowsFirst_, rowsCount_),
                 .rows = index_.Rows(),
                 .index = &index_,
                 .openFirst = openFirst,
                 .openRoom = openFirst ? room(0) : ui::RowPictureSize{},
                 .room = room(rowsFirst_ + (openFirst ? 1 : 0))});
}

bool LibraryScreen::CoversGoFirst() const noexcept {
  return covers_.Searching() || (covers_.Working() && !PageNeedsTitles());
}

void LibraryScreen::CoverTurn(std::uint64_t now) noexcept {
  // The covers are made in the memory that titles are read in.
  title_.Release();
  const std::uint64_t until = now + kTitleTurnUs;
  const bool searching = covers_.Searching();
  while (covers_.Step()) {
    // Once the open book's cover is found, the page is drawn, and its titles come
    // first.
    if (clock_.NowUs() >= until || (searching && !covers_.Searching())) {
      return;
    }
  }
}

std::optional<std::size_t> LibraryScreen::NextTitle() noexcept {
  const std::span<const BookRow> rows = index_.Rows();
  for (; titleAt_ < list_.Held(); ++titleAt_) {
    const std::size_t at = list_.First() + ((rowsFirst_ - list_.First() + titleAt_) % list_.Held());
    if (titleAt_ < rowsCount_ ? titleAt_ < rows.size() && rows[titleAt_].NeedsTitle()
                              : index_.CanAdd() && !index_.MayHold(list_.NameAt(at))) {
      return at;
    }
  }
  return std::nullopt;
}

bool LibraryScreen::PageNeedsTitles() const noexcept {
  return titlesDue_ && std::ranges::any_of(index_.Rows(), &BookRow::NeedsTitle);
}

bool LibraryScreen::WaitsForMore(std::uint64_t now) const noexcept {
  return now < waitUntil_ && input_.Empty() && sleep_ == SleepStage::kAwake &&
         (PageNeedsTitles() || covers_.Searching());
}

bool LibraryScreen::MoreToShow() const noexcept {
  for (std::size_t row = 0; row < shownCovers_.size(); ++row) {
    if (covers_.Picture(row) != shownCovers_[row]) {
      return true;
    }
  }
  return titlesToShow_;
}

bool LibraryScreen::ShowsMore(std::uint64_t now) const noexcept {
  if (!MoreToShow() || PageNeedsTitles() || !input_.Empty()) {
    return false;
  }
  return titlesToShow_ || (now - shownAt_ >= kCoverPauseUs && (!covers_.Working() || now - drawnAt_ >= kCoverShowUs));
}

void LibraryScreen::TitleTurn(std::uint64_t now) noexcept {
  const std::uint64_t until = now + kTitleTurnUs;
  do {
    if (title_.Reading()) {
      if (!title_.Step()) {
        TitleRead();
      }
      continue;
    }
    if (covers_.Working() && !PageNeedsTitles()) {
      return;  // The covers come before the titles of the other books.
    }
    const std::optional<std::size_t> next = NextTitle();
    if (!next) {
      EndTitles();
      return;
    }
    if (!title_.Take()) {
      stream_.SendText("library: no memory to read titles in");
      EndTitles();
      return;
    }
    if (titlesRead_ == 0) {
      titlesSince_ = clock_.NowUs();
    }
    title_.Begin(list_.NameAt(*next));
  } while (titlesDue_ && clock_.NowUs() < until);
}

void LibraryScreen::TitleRead() noexcept {
  if (title_.Ended() == TitleReader::Result::kCardFailed) {
    // The books keep the names of their files until the library reads the page
    // again.
    stream_.SendText("library: the card failed as the library read a title");
    EndTitles();
    return;
  }
  // A book that could not be read has a record too, without a title, so that the
  // library does not read it again each time.
  const std::size_t at = list_.First() + ((rowsFirst_ - list_.First() + titleAt_) % list_.Held());
  const ListedBook& book = list_.Books(at, 1).front();
  const core::StorageStatus status = index_.Add({.name = book.name,
                                                 .epub = book.epub,
                                                 .row = {.title = title_.Title(), .author = title_.Author()},
                                                 .cover = title_.Cover()});
  if (status != core::StorageStatus::kOk) {
    core::LogLine line;
    line.Text("library: could not keep a title (").Text(core::StorageStatusName(status)).Text(")");
    stream_.SendText(line.View());
  }
  if (titleAt_ < rowsCount_ && titleAt_ < index_.Rows().size()) {
    titlesToShow_ = true;
    covers_.AddRow(titleAt_, index_.Rows()[titleAt_]);
  }
  ++titlesRead_;
  ++titleAt_;
}

void LibraryScreen::EndTitles() noexcept {
  title_.Release();
  titlesDue_ = false;
  if (titlesRead_ != 0) {
    core::LogLine line;
    line.Text("library: read ")
        .Count(titlesRead_, " title", " titles")
        .Text(" in ")
        .Number((clock_.NowUs() - titlesSince_) / 1000)
        .Text(" ms");
    stream_.SendText(line.View());
    titlesRead_ = 0;
  }
}

void LibraryScreen::EndExtras() noexcept {
  EndTitles();
  covers_.Stop();
}

void LibraryScreen::SaveOpenBook() noexcept {
  const std::uint64_t began = clock_.NowUs();
  const core::StorageStatus status = index_.Save();
  core::LogLine line;
  line.Text("library: the open book's row ");
  if (status == core::StorageStatus::kOk) {
    line.Text("is saved, in ").Number((clock_.NowUs() - began) / 1000).Text(" ms");
  } else {
    line.Text("could not be saved (").Text(core::StorageStatusName(status)).Text(")");
  }
  stream_.SendText(line.View());
}

ui::MenuItem LibraryList::MenuItemAt(std::uint16_t, std::size_t index) const {
  // The menu divides the list into pages before the rows are read, so what a row
  // has room for does not depend on what is known of its book.
  const bool open = openFirst_ && index == 0;
  return {.kind = ui::MenuItem::Kind::kOption,
          .current = open,
          .second = true,
          .third = open,
          .bar = open,
          .heading = openFirst_ && index < 2};
}

ui::MenuHeading LibraryList::MenuHeadingAt(std::uint16_t, std::size_t index) const {
  if (index == 0) {
    return {.text = "Continue", .detail = std::to_string(books_) + (books_ == 1 ? " book" : " books")};
  }
  return {.text = "All books", .detail = "Recent first"};
}

ui::MenuText LibraryList::MenuTextAt(std::uint16_t, std::size_t index) const {
  const BookRow row = index >= rowsFirst_ && index - rowsFirst_ < rows_.size() ? rows_[index - rowsFirst_] : BookRow{};
  ui::MenuText text;
  text.label = std::string(row.title.empty() ? BookMenu::BookLabel(NameAt(index)) : row.title);
  text.second = std::string(row.author);
  if (openFirst_ && index == 0) {
    text.third = std::string(part_);
  }
  if (index >= picturesFirst_ && index - picturesFirst_ < pictures_.size()) {
    text.picture = pictures_[index - picturesFirst_];
  }
  text.secondItalic = true;
  if (row.share) {
    text.percent = row.share->percent;
  }
  if (row.isNew) {
    text.value = "New";
  } else if (row.share && row.share->exact && row.share->percent >= 100) {
    text.value = "Finished";
  } else if (row.share) {
    text.value = (row.share->exact ? "" : "~") + std::to_string(row.share->percent) + "%";
  }
  return text;
}

ui::MenuAfter LibraryList::MenuChoose(std::uint16_t, std::size_t index) {
  chosen_ = index;
  return ui::MenuAfter::kClose;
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
  core::LogLine line;
  line.Text("library: ").Text(title).Text(" (").Text(core::StorageStatusName(status_)).Text(")");
  stream_.SendText(line.View());
}

void LibraryScreen::Draw(ui::GlyphPanel::Change change) noexcept {
  titlesToShow_ = false;
  drawnAt_ = clock_.NowUs();
  for (std::size_t row = 0; row < shownCovers_.size(); ++row) {
    std::optional<ui::RowPicture> picture = covers_.Picture(row);
    if (picture && !picture->size.Empty() && !shownCovers_[row]) {
      picture = ui::RowPicture{};  // The panel may still show something else there.
    }
    shownCovers_[row] = picture;
  }
  list_.UsePictures(rowsFirst_, shownCovers_);
  if (list_.MenuCount(0) == 0) {
    menu_.ForgetDrawn();
    DrawEmpty();
    desk_.panel.Show(ui::GlyphPanel::Change::kTurn);
    showing_ = true;
    return;
  }
  menu_.Draw(desk_.drawer, desk_.panel, margin_);
  desk_.panel.Show(change);
  showing_ = true;
  core::LogLine line;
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
  const auto input = input_.FollowMenu(event, down_ ? ui::MenuGestures{} : menu_.Gestures());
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
  return !showing_ && !WorkDue() && !MoreToShow() && sleep_ == SleepStage::kAwake && !done_ && !desk_.display.Busy();
}

bool LibraryScreen::WorkDue() const noexcept {
  return orderDue_ || listing_ || rowsDue_ || index_.Reading() || index_.SaveDue() || drawDue_ || titlesDue_ ||
         covers_.Working() || !input_.Empty();
}

bool LibraryScreen::WorkWaiting() const noexcept {
  if (Resting() || done_) {
    return false;
  }
  if (showing_) {
    return desk_.panel.WorkWaiting() || BackgroundDue();
  }
  // Nothing is to be done while covers that are ready wait for their time.
  return WorkDue() || ShowsMore(clock_.NowUs()) || sleep_ != SleepStage::kAwake;
}

bool LibraryScreen::BackgroundDue() const noexcept {
  // A press and a sleep request wait for the index and the open book's row:
  // without them the index would keep the book's older progress. Covers and
  // titles wait for both.
  const bool awake = sleep_ == SleepStage::kAwake;
  return (index_.Reading() && (awake || index_.OpenUnsaved())) || (index_.SaveDue() && (!drawDue_ || !awake)) ||
         ((titlesDue_ || covers_.Working()) && awake && input_.Empty());
}

void LibraryScreen::BackgroundTurn(std::uint64_t now) noexcept {
  if (index_.Reading()) {
    static_cast<void>(index_.ReadStep());
  } else if (index_.SaveDue() && (!drawDue_ || sleep_ != SleepStage::kAwake)) {
    SaveOpenBook();
  } else if (CoversGoFirst()) {
    CoverTurn(now);
  } else {
    TitleTurn(now);
  }
}

void LibraryScreen::PanelFailed() noexcept {
  stream_.SendText("library: the panel failed, press a button to try again");
  down_ = true;
  showing_ = false;
  EndExtras();
  titlesToShow_ = false;
  shownCovers_.fill(std::nullopt);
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
        drawDue_ = true;
        if (rowsCount_ != 0 && !rowsDue_) {
          // The failure ended the covers. The page waits, as it first did, to know
          // whether the open book has one.
          waitUntil_ = clock_.NowUs() + kTitleWaitUs;
          BeginCovers();
        }
      }
    }
    return;
  }
  const std::uint64_t now = clock_.NowUs();
  const bool awake = sleep_ == SleepStage::kAwake;
  if (!awake) {
    EndExtras();
  }
  if (showing_) {
    const bool hurry = sleep_ == SleepStage::kRequested || !input_.Empty();
    const ui::GlyphPanel::Turn turn = desk_.panel.Tick(now + 20'000, hurry);
    if (turn == ui::GlyphPanel::Turn::kFailed) {
      PanelFailed();
    } else if (turn == ui::GlyphPanel::Turn::kShown) {
      showing_ = false;
      shown_ = true;
      shownAt_ = clock_.NowUs();
      input_.Shown(ui::ScreenInput::Destination::kList, desk_.display.LastShow().shownAtUs);
    } else if (turn == ui::GlyphPanel::Turn::kWaiting && BackgroundDue()) {
      BackgroundTurn(now);
    }
    return;
  }
  // The library reads the order and lists the books while the panel refreshes. As
  // it sleeps it needs no order, but for an open book the index goes on to read
  // the file (BackgroundDue()), to find the place of that book's record.
  orderDue_ = orderDue_ && awake;
  if (orderDue_) {
    if (!index_.ReadStep()) {
      OrderRead();
    }
    return;
  }
  if (listing_ && !awake) {
    shelf_.CancelList();
    listing_ = false;
    entering_ = false;
    // The open book's row must still find its place in the index.
    if (index_.OpenUnsaved()) {
      index_.BeginRead({});
    }
  }
  if (listing_) {
    if (const auto status = shelf_.ListTurn()) {
      Listed(*status);
    }
    return;
  }
  // It also reads what the rows show.
  if (rowsDue_ && awake) {
    if (!index_.ReadStep() || index_.RowsKnown()) {
      RowsRead();
    }
    return;
  }
  // It draws a page once more when every title of it that can be read has come,
  // before it reads the titles of the other books, and with the covers after a pause.
  // A press comes before that drawing.
  const bool busy = desk_.panel.Busy(now);
  const bool draws = drawDue_ ? !WaitsForMore(now) : ShowsMore(now);
  if (draws && awake && !busy) {
    const ui::GlyphPanel::Change change = drawDue_ ? ui::GlyphPanel::Change::kTurn : ui::GlyphPanel::Change::kMore;
    drawDue_ = false;
    Draw(change);
    return;
  }
  if (busy && desk_.panel.Failed()) {
    EndExtras();
  }
  if (BackgroundDue()) {
    BackgroundTurn(now);
    return;
  }
  if (busy) {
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
    desk_.drawer.DrawBand(SleepDrawer::AsleepLine(desk_.wake), desk_.panel, margin_);
    desk_.panel.Show(ui::GlyphPanel::Change::kTurn);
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
  if (!input_.Empty() && !input_.DiscardEarlyTap()) {
    Take(input_.Pop());
  }
}

void LibraryScreen::Take(const ui::ScreenPress& press) noexcept {
  // A touch that does nothing else still has the list drawn without the mark.
  const bool markGone = press.touch && menu_.NoteTouch();
  ui::Menu::Result result = ui::Menu::Result::kNothing;
  if (list_.MenuCount(0) == 0 && press.swipe == ui::Swipe::kNone) {
    // The note that there are no books, which Confirm or a tap ends.
    if (!press.touch && press.action != ui::Action::kSelect) {
      return;
    }
    result = ui::Menu::Result::kClosed;
  } else {
    result = menu_.Take(press);
  }
  if (result == ui::Menu::Result::kClosed) {
    last_ = ui::EventOf(press);
    empty_ = list_.MenuCount(0) == 0;
    // A row chosen is on the page drawn, whose books the list holds.
    if (const std::optional<std::size_t> index = list_.Chosen()) {
      name_ = list_.NameAt(*index);
      chosen_ = true;
    }
    desk_.Release();
    EndExtras();
    covers_.Forget();
    list_.Clear();
    order_.Begin({});
    index_.Release();
    shelf_.ForgetListed();
    done_ = true;
  } else if (markGone || result != ui::Menu::Result::kNothing) {
    if (press.swipe != ui::Swipe::kNone && result != ui::Menu::Result::kNothing) {
      input_.SwipedTo(ui::ScreenInput::Destination::kList);
    }
    ShowMark();
    if (drawDue_) {
      drawDue_ = false;
      Draw();
    }
  }
}

}  // namespace bn::reader
