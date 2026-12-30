#include "library/library_screen.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "books/book_shelf.h"
#include "books/card_paths.h"
#include "books/reading_order.h"
#include "books/trace_ids.h"
#include "books/work_policy.h"
#include "core/input.h"
#include "core/log_line.h"
#include "core/storage.h"
#include "core/trace.h"
#include "core/work_slice.h"
#include "library/library_tabs.h"
#include "settings/asleep_line.h"
#include "ui/actions.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/menu_drawer.h"
#include "ui/row_picture.h"
#include "ui/screen_input.h"

namespace bn::reader {
namespace {

// Each listing holds as many books as a page can have rows.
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
      covers_(storage, clock, stream),
      cycle_(desk, clock, stream, "library") {
  name_.reserve(core::Storage::kMaxPath);
}

void LibraryScreen::ShowCardWarning(std::uint16_t margin) noexcept {
  cardWarning_ = true;
  Enter(false, margin, false);
}

void LibraryScreen::Enter(bool open, std::uint16_t margin, bool hints, const LastBook& last,
                          const LibraryPlace& place) noexcept {
  // These names stay valid until Done(), because the shelf opens no book until
  // then.
  const std::string_view first = open ? std::string_view(shelf_.Name()) : last.name;
  lastPart_ = open ? std::string_view() : last.part;
  place_ = place;
  cycle_.Begin();
  orderDue_ = false;
  listing_ = false;
  entering_ = false;
  list_.Clear();
  order_.Begin({});
  menu_.ForgetDrawn();
  menu_.UseFrame({.hints = hints, .mark = hints, .back = !first.empty()});
  menu_.UseTabs(TabsOver(LibraryTab::kLibrary));
  tabAsked_ = LibraryTab::kLibrary;
  input_.ClearQueue();
  input_.DropTapsUntilShown();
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
  // The card can prove incompatible during a foreground import, while the
  // importer has the panel's buffers.
  if (cardWarning_ && !desk_.panel.TakeMemoryBack()) {
    stream_.SendText("library: cannot allocate memory for the card warning");
    cycle_.GiveUp();
    return;
  }
  if (!desk_.ChooseFaces(margin)) {
    stream_.SendText("library: no regular serif or sans face");
    cycle_.GiveUp();
    return;
  }
  if (cardWarning_) {
    drawDue_ = true;
    return;
  }
  desk_.panel.UseBitmaps(covers_.Bytes());
  order_.Begin(first);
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
  if (place_.Name().empty()) {
    BeginListing({.from = From::kStart, .after = kRows});
  } else {
    BeginListing({.from = From::kName, .name = place_.Name(), .read = place_.read, .after = kRows});
  }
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
    ShowNote();
    return;
  }
  const std::vector<ListedBook>& books = shelf_.Listed();
  const std::size_t first = shelf_.ListedFirst();
  list_.Set(shelf_.Books(), first, books, shelf_.FirstRead() >= ReadingOrder::kOpenInOtherCase);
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
    ShowNote();
    return;
  }
  if (entering) {
    // Find the first book of the page. Books whose names begin with the same
    // bytes can precede it in the listing. If the card no longer holds it, begin
    // at the first book listed.
    const auto began =
        std::ranges::find_if(books, [this](const ListedBook& book) noexcept { return place_.BeganWith(book.name); });
    const auto before = began == books.end() ? 0U : static_cast<std::size_t>(began - books.begin());
    menu_.TheMenu().Open(0);
    menu_.TheMenu().MarkAt(first + before + place_.row);
  } else {
    menu_.TheMenu().MarkAt(menu_.TheMenu().Mark());
  }
  ShowMark();
}

void LibraryScreen::ShowNote() noexcept {
  // The menu has no items, only the tabs. There is no Back action, because the
  // open book cannot be read from this card either.
  ui::MenuDrawer::Frame frame = menu_.Frame();
  frame.back = false;
  menu_.UseFrame(frame);
  menu_.TheMenu().Open(0);
  drawDue_ = true;
}

void LibraryScreen::ShowMark() noexcept {
  const ui::Menu::Page page = menu_.TheMenu().PageIn(desk_.drawer.ListRoom(desk_.panel, margin_, menu_.ListFrame()));
  if (list_.Holds(page.first, page.count)) {
    KeepPlace(page);
    if (page.first == rowsFirst_ && page.count == rowsCount_) {
      drawDue_ = true;
    } else {
      BeginRows(page);
    }
    return;
  }
  // List the books next to the name that the list holds nearest to the page. The
  // next and the previous page need one listing. A page that the reader skips to
  // can need several, and Listed() returns here after each one.
  const std::size_t end = page.first + page.count;
  const std::size_t heldEnd = list_.First() + list_.Held();
  const std::size_t from = std::clamp(page.first, list_.First(), heldEnd);
  const std::size_t to = std::clamp(end, list_.First(), heldEnd);
  if (page.first == 0) {
    BeginListing({.from = From::kStart, .after = kRows});
  } else if (end >= list_.MenuCount(0)) {
    BeginListing({.from = From::kEnd, .before = kRows});
  } else if (from > list_.First()) {
    const ListedBook& before = list_.Books(from - 1, 1).front();
    BeginListing({.from = From::kPastName, .name = before.name, .read = before.read, .after = kRows});
  } else if (to < heldEnd) {
    const ListedBook& after = list_.Books(to, 1).front();
    BeginListing({.from = From::kName, .name = after.name, .read = after.read, .before = kRows});
  } else {
    // This happens only if the books changed while the library listed them.
    menu_.TheMenu().MarkAt(0);
    BeginListing({.from = From::kStart, .after = kRows});
  }
}

void LibraryScreen::KeepPlace(const ui::Menu::Page& page) noexcept {
  place_ = {.row = static_cast<std::uint8_t>(menu_.TheMenu().Mark() - page.first)};
  if (page.first != 0) {
    const ListedBook& first = list_.Books(page.first, 1).front();
    place_.read = first.read;
    place_.SetName(first.name);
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
  list_.UsePart(lastPart_.empty() ? index_.OpenPart() : lastPart_);
  drawDue_ = true;
  titles_ = Titles::kFind;
  titleAt_ = 0;
  waitUntil_ = clock_.NowUs() + kTitleWaitUs;
  BeginCovers();
}

void LibraryScreen::BeginCovers() noexcept {
  const bool openFirst = list_.OpenFirst() && rowsFirst_ == 0;
  const auto room = [this](std::size_t index) {
    return desk_.drawer.PictureRoom(list_.MenuItemAt(0, index), desk_.panel, margin_);
  };
  // All rows except the open book's have the same layout.
  covers_.Begin({.books = list_.Books(rowsFirst_, rowsCount_),
                 .rows = index_.Rows(),
                 .index = &index_,
                 .openFirst = openFirst,
                 .openRoom = openFirst ? room(0) : ui::RowPictureSize{},
                 .room = room(rowsFirst_ + (openFirst ? 1 : 0))});
}

const ListedBook& LibraryScreen::TitleBook() const noexcept {
  const std::size_t at = list_.First() + ((rowsFirst_ - list_.First() + titleAt_) % list_.Held());
  return list_.Books(at, 1).front();
}

bool LibraryScreen::PageNeedsTitles() const noexcept {
  return titles_ != Titles::kIdle && std::ranges::any_of(index_.Rows(), &BookRow::NeedsTitle);
}

bool LibraryScreen::WaitsForMore(std::uint64_t now) const noexcept {
  return now < waitUntil_ && input_.Empty() && cycle_.Awake() && (PageNeedsTitles() || covers_.Searching());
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
  return titlesToShow_ ||
         (now - cycle_.ShownAt() >= kCoverPauseUs && (!covers_.Working() || now - drawnAt_ >= kCoverShowUs));
}

bool LibraryScreen::TitleStep() noexcept {
  if (titles_ == Titles::kRead) {
    if (title_.Step()) {
      return true;
    }
    // Saving the title syncs the card, which can take long. So save it in a
    // later turn, after the loop has read the input and polled the panel.
    titles_ = Titles::kSave;
    return false;
  }
  if (titleAt_ == list_.Held()) {
    EndTitles();
    return false;
  }
  const ListedBook& book = TitleBook();
  const std::span<const BookRow> rows = index_.Rows();
  const bool needed = titleAt_ < rowsCount_ ? titleAt_ < rows.size() && rows[titleAt_].NeedsTitle()
                                            : index_.CanAdd() && !index_.MayHold(book.name);
  if (!needed) {
    ++titleAt_;
    return true;
  }
  if (!title_.Take()) {
    stream_.SendText("library: no memory to read titles in");
    EndTitles();
    return false;
  }
  if (titlesRead_ == 0) {
    titlesSince_ = clock_.NowUs();
  }
  title_.Begin(book.name);
  titles_ = Titles::kRead;
  return true;
}

void LibraryScreen::TitleRead() noexcept {
  if (title_.Ended() == TitleReader::Result::kCardFailed) {
    // The rows show the file names until the library reads the page again.
    stream_.SendText("library: the card failed as the library read a title");
    EndTitles();
    return;
  }
  // Also add a record for a damaged book, without a title, so that the library
  // does not read the book again each time.
  const ListedBook& book = TitleBook();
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
  titles_ = Titles::kIdle;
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
  // The menu divides the list into pages before the library has read the rows,
  // so the height of a row must not depend on the index's data.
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
  text.label = std::string(row.title.empty() ? BookLabel(NameAt(index)) : row.title);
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
  if (menu_.DrawNote(desk_.drawer, {.title = title, .text = text, .action = "Look again"}, desk_.panel, margin_)) {
    input_.DropTapsUntilShown();
  }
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
      // A fast refresh would leave traces of the last screen under the cover
      // (docs/library-cover.md), so draw an empty frame first.
      picture = ui::RowPicture{};
    }
    shownCovers_[row] = picture;
  }
  list_.UsePictures(rowsFirst_, shownCovers_);
  if (list_.MenuCount(0) == 0) {
    DrawEmpty();
    cycle_.Show(ui::GlyphPanel::Change::kTurn);
    return;
  }
  if (menu_.Draw(desk_.drawer, desk_.panel, margin_)) {
    input_.DropTapsUntilShown();
  }
  cycle_.Show(change);
  core::LogLine line;
  line.Text("library: ").Count(list_.MenuCount(0), " book", " books").Text(", the mark on ");
  if (menu_.OnTabs()) {
    line.Text("the tabs");
  } else {
    line.Number(menu_.TheMenu().Mark() + 1);
  }
  stream_.SendText(line.View());
}

void LibraryScreen::OnInput(const core::InputEvent& event) noexcept {
  if (!cycle_.Awake() || done_ || (cardWarning_ && !cycle_.Down())) {
    return;
  }
  const auto input = input_.FollowMenu(event, cycle_.Down() ? ui::MenuGestures{} : menu_.Gestures());
  if (!input) {
    return;
  }
  if (const auto press = input_.Read(input->event, false, input->swipe)) {
    // If the queue is full, drop this press.
    static_cast<void>(input_.Push(*press));
    // Drop an early tap now. While a press waits, the library draws a due page
    // at once, without its titles and its first cover (WaitsForMore()).
    static_cast<void>(input_.Ready());
  }
}

void LibraryScreen::Sleep() noexcept {
  if (!done_) {
    cycle_.Sleep(input_);
  }
}

bool LibraryScreen::Idle() const noexcept {
  return !cycle_.Showing() && !WorkDue() && titles_ == Titles::kIdle && !covers_.Working() && !MoreToShow() &&
         cycle_.Awake() && !done_ && !desk_.display.Busy();
}

bool LibraryScreen::WorkDue() const noexcept {
  return orderDue_ || listing_ || rowsDue_ || index_.Reading() || index_.SaveDue() || drawDue_ || !input_.Empty();
}

bool LibraryScreen::WorkWaiting() const noexcept {
  if (Resting() || done_) {
    return false;
  }
  const Background work = NextBackground();
  const bool ready = work == Background::kCover ? !covers_.JobWillWake() : work != Background::kNone;
  if (cycle_.Showing()) {
    return desk_.panel.WorkWaiting() || ready;
  }
  // Covers that are ready need no turn until kCoverPauseUs has passed
  // (ShowsMore()).
  return ready || WorkDue() || ShowsMore(clock_.NowUs()) || !cycle_.Awake();
}

LibraryScreen::Background LibraryScreen::NextBackground() const noexcept {
  // Save the open book's progress even if a press or a sleep request is
  // waiting.
  const bool awake = cycle_.Awake();
  if (index_.Reading() && (awake || index_.OpenUnsaved())) {
    return Background::kIndex;
  }
  if (index_.SaveDue() && (!drawDue_ || !awake)) {
    return Background::kSave;
  }
  if (!awake || !input_.Empty() || (pendingInput_ != nullptr && pendingInput_->Pending())) {
    return Background::kNone;
  }
  // The order is: whether the open book has a cover, the titles of the page,
  // the covers of the page, and then the titles of other books.
  if (covers_.Searching() || (covers_.Working() && !PageNeedsTitles())) {
    return Background::kCover;
  }
  return titles_ != Titles::kIdle ? Background::kTitle : Background::kNone;
}

void LibraryScreen::BackgroundTurn(Background work, std::uint64_t now) noexcept {
  const auto until =
      drawDue_ && WaitsForMore(now) ? WorkPolicy::Foreground(now, waitUntil_) : WorkPolicy::Background(now);
  const core::Deadline deadline{clock_, until, pendingInput_};
  switch (work) {
    case Background::kNone:
      return;
    case Background::kIndex: {
      BN_TRACE_PROFILE_SCOPE(kSpanLibraryIndex);
      (void)index_.ReadStep();
      return;
    }
    case Background::kSave: {
      BN_TRACE_PROFILE_SCOPE(kSpanLibrarySave);
      SaveOpenBook();
      return;
    }
    case Background::kCover: {
      BN_TRACE_PROFILE_SCOPE(kSpanLibraryCovers);
      // TitleReader and PagePictures use the same memory. End the slice as soon
      // as the search for the open book's cover ends, because the first drawing
      // may wait for that.
      title_.Release();
      const bool searching = covers_.Searching();
      (void)core::RunSlice(deadline, true, [this, searching] {
        return covers_.Step() && !covers_.WaitingForJob() && (!searching || covers_.Searching());
      });
      return;
    }
    case Background::kTitle: {
      if (titles_ == Titles::kSave) {
        BN_TRACE_PROFILE_SCOPE(kSpanLibraryTitleSave);
        const bool visible = titleAt_ < rowsCount_;
        titles_ = Titles::kFind;
        TitleRead();
        // That was the last title that the page needed. Free the memory for the
        // text shaper and the covers, which use it too.
        if (visible && !PageNeedsTitles()) {
          title_.Release();
        }
        return;
      }
      BN_TRACE_PROFILE_SCOPE(kSpanLibraryTitles);
      (void)core::RunSlice(deadline, true, [this] { return TitleStep(); });
      return;
    }
  }
}

void LibraryScreen::PanelFailed() noexcept {
  EndExtras();
  titlesToShow_ = false;
  shownCovers_.fill(std::nullopt);
}

void LibraryScreen::Tick() noexcept {
  if (done_ || Resting()) {
    return;
  }
  if (cycle_.Down()) {
    if (cycle_.TryAgain(input_)) {
      drawDue_ = true;
      if (rowsCount_ != 0 && !rowsDue_) {
        // PanelFailed() stopped the covers. The drawing waits again to find out
        // whether the open book has a cover.
        waitUntil_ = clock_.NowUs() + kTitleWaitUs;
        BeginCovers();
      }
    }
    return;
  }
  const std::uint64_t now = clock_.NowUs();
  const bool awake = cycle_.Awake();
  if (!awake) {
    EndExtras();
  }
  if (cycle_.Showing()) {
    const ui::GlyphPanel::Turn turn = cycle_.Follow(now, input_);
    if (turn == ui::GlyphPanel::Turn::kFailed) {
      PanelFailed();
    } else if (turn == ui::GlyphPanel::Turn::kWaiting) {
      // Follow() polls the panel, and a slow poll can use the whole turn. Work
      // only in the time that is left.
      const Background work = NextBackground();
      if (work != Background::kNone && clock_.NowUs() < WorkPolicy::Background(now)) {
        BackgroundTurn(work, now);
      }
    }
    return;
  }
  // Before sleep, the library needs no order. If a book is open, the index
  // still reads the rest of the file (NextBackground()) to find the position of
  // that book's record.
  orderDue_ = orderDue_ && awake;
  if (orderDue_) {
    BN_TRACE_PROFILE_SCOPE(kSpanLibraryIndex);
    if (!index_.ReadStep()) {
      OrderRead();
    }
    return;
  }
  if (listing_ && !awake) {
    shelf_.CancelList();
    listing_ = false;
    entering_ = false;
    // The index must still find the position of the open book's record.
    if (index_.OpenUnsaved()) {
      index_.BeginRead({});
    }
  }
  if (listing_) {
    if (const auto status = shelf_.ListTurn({clock_, WorkPolicy::Foreground(now), pendingInput_})) {
      Listed(*status);
    }
    return;
  }
  if (rowsDue_ && awake) {
    BN_TRACE_PROFILE_SCOPE(kSpanLibraryIndex);
    if (!index_.ReadStep() || index_.RowsKnown()) {
      RowsRead();
    }
    return;
  }
  // Draw the page if it is due, or if titles or covers have become ready since
  // the last drawing (ShowsMore()).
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
  if (const Background work = NextBackground(); work != Background::kNone) {
    BackgroundTurn(work, now);
    return;
  }
  if (busy) {
    if (desk_.panel.Failed()) {
      cycle_.Failed(input_);
      PanelFailed();
    }
    return;
  }
  if (cycle_.SleepAsked() && cardWarning_ && (drawDue_ || !desk_.batteryEmpty)) {
    // Keep the warning on the panel during sleep. If the battery is empty,
    // SleepStep() adds a band with that message, but only after the panel has
    // shown the warning.
    if (drawDue_) {
      drawDue_ = false;
      Draw();
    }
    if (!desk_.batteryEmpty) {
      cycle_.SkipBand();
    }
    return;
  }
  if (!awake) {
    cycle_.SleepStep(AsleepLine(desk_.wake, desk_.batteryEmpty), margin_);
    return;
  }
  if (input_.Ready()) {
    Take(input_.Pop());
  }
}

void LibraryScreen::Take(const ui::ScreenPress& press) noexcept {
  const ui::Menu::Result result = menu_.Take(press);
  if (const auto tab = menu_.TakeTab()) {
    tabAsked_ = static_cast<LibraryTab>(*tab);
  }
  // On the note that there are no books, Confirm or a tap outside the tabs
  // looks for them again.
  const bool noBooks = list_.MenuCount(0) == 0;
  const bool again =
      noBooks && press.swipe == ui::Swipe::kNone &&
      (press.touch ? menu_.TapOf(press).kind != ui::MenuTap::Kind::kTab : press.action == ui::Action::kSelect);
  if (result == ui::Menu::Result::kClosed || tabAsked_ != LibraryTab::kLibrary || again) {
    last_ = ui::EventOf(press);
    empty_ = again;
    // The list holds the name, because the chosen row is on the page shown.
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
  } else if (result != ui::Menu::Result::kNothing) {
    if (noBooks) {
      drawDue_ = true;
    } else {
      ShowMark();
      if (List().ShownPage().first != Spots().first) {
        // The list moved to another page. The library may have to read the card
        // before it draws that page, so drop taps from now on.
        input_.DropTapsUntilShown();
      }
    }
    if (drawDue_) {
      drawDue_ = false;
      Draw();
    }
  }
}

}  // namespace bn::reader
