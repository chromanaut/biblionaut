#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/block_file.h"
#include "core/byte_map.h"
#include "core/clock.h"
#include "core/display.h"
#include "core/input.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "draw/font.h"
#include "epub/bundle.h"
#include "epub/place_file.h"
#include "epub/segment.h"
#include "layout/chapter_hyphenators.h"
#include "layout/chapter_pager.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "layout/hyphenator.h"
#include "layout/line_breaker.h"
#include "layout/page_chooser.h"
#include "layout/paragraph_setter.h"
#include "reader/actions.h"
#include "reader/glyph_panel.h"
#include "reader/menu.h"
#include "reader/menu_drawer.h"
#include "reader/page_drawer.h"
#include "reader/page_pictures.h"
#include "reader/screen.h"

namespace bn::reader {

// What the application shows in place of the test pattern when it is asked
// to show a book (App::ViewBook()): the books imported into the bundles in
// the card's /pages (epub/bundle.h), a page at a time, set in the faces of
// the fonts image as a book's styles ask (layout/face_setting.h).
//
// It is gone through by the actions (reader/actions.h):
//
//   at start            the first page of the first book, by a full refresh
//   next                the next page, by a half refresh
//   previous            the page before
//   next chapter        the chapter after, from its start
//   previous chapter    the chapter before, from its start
//   select, menu        the menu, from the page shown
//
// The menu (reader/menu.h) is a page of its own, drawn as a page of text is
// and shown by a fast refresh, a line for each item of the list shown and
// the list's title above them; the item marked has a square before it, and
// the option in force is in bold. Its lists:
//
//   Font                Size, the image's sizes; Typeface, serif or sans
//   Lines               ragged, as the book sets them, justified
//   Books               the books, the one open among them
//
// An option chosen is taken at once, and the menu shown again in it; a
// book chosen is opened, where it was left, and the menu closed. Once the
// menu is closed the page shown before it is shown again: the same page, or
// where something chosen changes how pages are set, the page about the
// place it began at.
//
// Where each book was left is saved in a file of its own, of the bundle's
// name, in the folder's .places (epub/place_file.h): once a page has been
// shown, grays and all, and kSaveAfterUs have gone by with no other asked
// for; and before the panel is put to sleep, and before another book is
// opened, if the page shown has not been saved by then. A book is opened
// where it was left, if its place is of the same book's EPUB, and from
// its start otherwise. On a tour no place is read or saved.
//
// The books are the files of the folder, in the order of their names. A
// chapter is a document of the book's spine that was imported and has
// something in it; the others are passed over, in whichever direction is
// being gone. The page after a chapter's last is the first of the chapter
// after, and the page before its first is the last of the chapter before.
//
// Where the import could not take all of a chapter, a note says so, and
// why, as its bundle's record gives it (epub/chapter_import.h): a page drawn
// as the menu is, of the viewer's own words. A chapter refused, of which
// nothing could be imported, is that note and nothing else; a chapter cut
// short has the note as the page after its last. Paging comes to a note and
// goes past it as to any other page: the page after it is the first of the
// chapter after, and the page before the note after a chapter cut short is
// that chapter's last. No place is saved on a note: the place saved stays
// that of the page before it.
//
// A page is chosen by the chapter pager (layout/chapter_pager.h): filled
// down from the line after the page shown, filled up to the line before
// it, or, where the size or the face has changed, the page about the place
// the page shown began at; and drawn by reader::PageDrawer
// (reader/page_drawer.h), which reads the blocks of the page's lines again
// from the chapter and places their glyphs, dropped capitals, markers,
// rules, lines under text and pictures. The page's text is as far in from
// each edge of the panel as the margin the viewer is given, and a run's
// words are broken by the built-in table of its language, and not at all
// where no table is of it (layout/chapter_hyphenators.h): the book's own
// language is read from its bundle when it is opened, the reader's default
// language standing for it where it names none, and which table each of a
// chapter's languages has is worked out when the chapter is.
//
// The fonts image is read through a core::ByteMap, as a device has it. The
// setting holds the faces a page asks for; when more than kKeptFaces are
// held as a page is begun, all are given up, and the page holds its own
// again.
//
// Each picture the drawer placed on the page is made the size it is shown,
// from the book's EPUB, unless the picture cache has it, and its rows go
// into the page's bands as they are made (reader/page_pictures.h). A line
// of log text says what became of each, and one what was not drawn of the
// page for want of room.
//
// Nothing here waits. Tick() works for about kSliceUs and returns: a book
// and a chapter are opened, a page chosen, its blocks read and the panel
// written a piece at a time, and the buttons go on around it.
//
// While nothing else is asked, and the panel is refreshing or has the page
// shown, the page after it is set ahead, in turns of kAheadSliceUs: Down
// then has only to draw it, and the setting is done while the page shown
// is read. Anything else asked leaves what was set ahead, and so does
// anything that changes how pages are set. It is set as it would be after
// the press, faces and all: a page begun with more faces held than
// kKeptFaces gives them up first, which waits for the panel to let go of
// the page shown.
//
// What a button asks for while a page is on its way is done at once:
//   - a press the same way as the one that asked for the page (Down after
//     Down) has the page set, if it is not yet, and gone past without
//     being drawn or shown;
//   - a press the other way (Up after Down, Left after Right) gives it up,
//     and the page shown stays, with nothing done to the panel;
//   - anything else is done from the page on its way if that is set, and
//     from the page shown if it is not;
//   - but the menu waits for the page, and is opened from it once it is on
//     the panel.
// A refresh that has begun is let finish, but for its grays. While a
// book's first page is on its way there is no page of the book to come
// back to: what is asked is done once the page is drawn. While the menu
// is open, an action is the menu's, taken
// once the panel is at rest. For each page shown, a line of log text says
// where it is and how long making it took, and another what the panel took
// to show it.
//
// The memory for the glyphs of a page, the bands, the breaker, the setter,
// the pager's records, the lines of the page drawn, the bytes of the page's
// own pictures and the drawer's painter is taken from the heap at Start():
// about 92 KB for the X4's panel. What a page's
// pictures need is taken the first time it is wanted, and kept: about 4.5
// KB to show one the cache has, and about 106 KB more to make one
// (reader/page_pictures.h).
class BookViewer final : public Screen, private MenuSource {
 public:
  static constexpr std::string_view kFolder = "/pages";
  // Where the books' places are saved, a file for each, of the bundle's
  // name. It begins with a dot, and is passed over as the books are listed.
  static constexpr std::string_view kPlaces = "/pages/.places";
  // Where the pictures of the books' pages are kept, made: the same cache
  // as the drawing viewer's.
  static constexpr std::string_view kPictureCache = "/.picture-cache";

  enum class State : std::uint8_t {
    kNotStarted,
    kReady,
    kFailed,  // The image is not one, the panel failed, or there was no memory.
    kAsleep,
  };

  // Which note a page is, if it is one.
  enum class Note : std::uint8_t {
    kNone,      // A page of the chapter's text.
    kRefused,   // That nothing of the chapter could be imported.
    kCutShort,  // That the rest of the chapter, after the page before, could not be.
  };

  // The widest margin left round the text, on a panel whose page is `width`
  // by `height`: a quarter of its narrower side, 120 pixels on an X4. A
  // margin given wider is held to it.
  static constexpr std::uint16_t MostMargin(std::uint16_t width, std::uint16_t height) noexcept {
    return static_cast<std::uint16_t>((width < height ? width : height) / 4);
  }
  // The size text is first read at, in pixels: the image's nearest.
  static constexpr std::uint16_t kFirstSize = 30;
  // The most books of the folder that are listed.
  static constexpr std::size_t kMostBooks = 64;
  // The most lines of a page: one of more is cut short there.
  static constexpr std::size_t kMostLines = 128;
  // When a page is begun with more faces than this held, all are given up.
  static constexpr std::size_t kKeptFaces = 8;
  // Bytes kept for a page's own pictures (PageDrawer::Target::own): its
  // dropped capitals, one as large as a letter's may be, 255 pixels either
  // way, or several smaller; its markers drawn as pictures; and its strip
  // of ink.
  static constexpr std::size_t kLetterBytes = 16384;
  // How long Tick() works before it returns.
  static constexpr std::uint64_t kSliceUs = 20'000;
  // How long a turn of setting the page after the one shown ahead works:
  // a press waits behind it for no longer, and one step of the pager.
  static constexpr std::uint64_t kAheadSliceUs = 5'000;
  // How long a page is shown before its place is saved: pages gone through
  // one after another are not each saved, and the page stopped at is.
  static constexpr std::uint64_t kSaveAfterUs = 500'000;
  // On a tour: the pages gone forward through in each book, and then back.
  static constexpr std::size_t kTourForward = 6;
  static constexpr std::size_t kTourBack = 2;

  using Placed = GlyphPanel::Placed;

  // `fonts` has the bytes of the fonts image (draw/font.h), and
  // `defaultLanguage` is the tag of the reader's default language, which a
  // book that names none is taken to be in; both have to outlast the viewer.
  // `margin` is the space left round the page's text, in pixels, on every
  // side, held to MostMargin() at Start().
  BookViewer(core::Display& display, core::Clock& clock, core::Storage& storage, core::TraceStream& stream,
             core::ByteMap& fonts, std::string_view defaultLanguage, std::uint16_t margin);
  ~BookViewer() override;
  BookViewer(const BookViewer&) = delete;
  BookViewer& operator=(const BookViewer&) = delete;

  // Has the viewer go through the books by itself, for timing it on a
  // device with nobody at the buttons: in each book, kTourForward pages
  // forward from its start and then kTourBack back; a line says when it is
  // done, and the buttons are then as they always are. Call before Start().
  void Tour() noexcept { tour_ = true; }
  // How lines are justified to begin with (layout::Justification): ragged
  // unless this says otherwise. Call before Start().
  void Justify(layout::Justification justification) noexcept { choices_.justification = justification; }
  layout::Justification Justification() const noexcept { return choices_.justification; }
  bool TourDone() const noexcept { return tourDone_; }

  void Start() noexcept override;
  void OnInput(const core::InputEvent& event) noexcept override;
  void Tick() noexcept override;
  void Sleep() noexcept override;
  bool Resting() const noexcept override { return state_ == State::kAsleep || state_ == State::kFailed; }
  bool WorkWaiting() const noexcept override;

  State CurrentState() const noexcept { return state_; }
  // The names of the books, in the order they are shown; and which is open.
  const std::vector<std::string>& Books() const noexcept { return names_; }
  std::size_t Book() const noexcept { return book_; }
  // Whether a page of the book is shown or on its way; then which chapter
  // it is of, the place of its first line and of the line after its last.
  bool HasPage() const noexcept { return hasPage_; }
  std::size_t Chapter() const noexcept { return chapter_; }
  layout::ChapterPlace First() const noexcept { return page_.first; }
  layout::ChapterPlace Next() const noexcept { return page_.next; }
  // Whether that page is a note, and what the last note drawn says.
  Note PageNote() const noexcept { return note_; }
  const std::string& NoteTitle() const noexcept { return noteTitle_; }
  const std::string& NoteText() const noexcept { return noteText_; }
  // How many pages have been fully shown, and how many places saved.
  std::size_t Shown() const noexcept { return shown_; }
  std::size_t PlacesSaved() const noexcept { return placesSaved_; }
  // The size text is read at, and whether in the serif or the sans.
  std::uint16_t Size() const noexcept { return setting_.Size(); }
  draw::FaceRole Role() const noexcept { return choices_.kind; }
  // Whether the page last shown had its gray pass.
  bool GrayShown() const noexcept { return panel_.GrayShown(); }
  // The page last drawn, or being drawn: its lines, until another is to be
  // drawn, its glyphs, and its size.
  std::span<const layout::ChapterLine> Lines() const noexcept { return {lines_.get(), lineCount_}; }
  std::span<const Placed> Glyphs() const noexcept { return panel_.Glyphs(); }
  std::uint16_t PageWidth() const noexcept { return panel_.PageWidth(); }
  std::uint16_t PageHeight() const noexcept { return panel_.PageHeight(); }
  // The space left round the page's text: as given, and once started as
  // held.
  std::uint16_t Margin() const noexcept { return margin_; }
  // The setting, for what it counted.
  const layout::FaceSetting& Setting() const noexcept { return setting_; }
  // Whether the menu is open; and if it is, which list it shows, and of
  // that list its title, how many items it has, and each one's text.
  bool MenuOpen() const noexcept { return menu_.IsOpen(); }
  const Menu& TheMenu() const noexcept { return menu_; }
  std::string ShownMenuTitle() const { return MenuTitle(menu_.List()); }
  std::size_t ShownMenuCount() const { return MenuCount(menu_.List()); }
  std::string ShownMenuLabel(std::size_t index) const { return MenuLabel(menu_.List(), index); }

  // The menu's lists.
  enum MenuList : std::uint8_t {
    kMenuTop,
    kMenuFont,
    kMenuSize,
    kMenuTypeface,
    kMenuLines,
    kMenuBooks,
  };

 private:
  enum class Phase : std::uint8_t {
    kIdle,
    kOpeningBook,  // The bundle being opened.
    kSeeking,      // A chapter being looked for and opened.
    kPaging,       // The pager choosing the page.
    kDrawing,      // The page's blocks read again, and its glyphs placed.
    kPicturing,    // The page's pictures made, where the cache does not have them.
    kShowing,      // The panel being shown it.
    kMenu,         // The menu on the panel, or on its way to it.
  };

  // What was asked for, to be done when it can be.
  enum class Asked : std::uint8_t {
    kNothing,
    kNextPage,
    kPreviousPage,
    kNextChapter,
    kPreviousChapter,
    kMenu,    // The menu opened.
    kBook,    // The book bookAsked_ opened.
    kAgain,   // The page shown before the menu, set again about its place in what was chosen.
    kReturn,  // The page shown before the menu, shown again.
  };

  // How a chapter is come into.
  enum class Entry : std::uint8_t {
    kStart,  // Its first page.
    kEnd,    // Its last.
    kDown,   // The page that begins with the line holding a place.
    kUp,     // The page that ends above a place.
    kAbout,  // The page about a place.
  };

  // The page that is wanted: of which chapter, come into how; and where
  // to look if that chapter has nothing to show: at the chapter after (1),
  // the one before (-1), or nowhere (0). Where the place is the one a book
  // was left at, it is found once the chapter is open.
  struct Goal {
    std::size_t chapter = 0;
    Entry entry = Entry::kStart;
    layout::ChapterPlace place;
    int direction = 0;
    bool left = false;
  };

  // How far looking for a chapter has got.
  enum class Seek : std::uint8_t {
    kRecord,  // Its record is to be read.
    kOpen,    // Its segment is being opened.
    kLeft,    // The place the book was left at is being found in it, by its source.
    kBegin,   // The pager is to be begun.
  };

  // How far the page after the one shown has been set ahead.
  enum class Ahead : std::uint8_t {
    kNone,     // Not begun.
    kSetting,  // The pager is setting it.
    kSet,      // The pager has it, or has found that there is none there.
    kDone,     // It is the next chapter's, or could not be set: not tried again.
  };

  // Whether a press goes the same way as the one before it (Down after
  // Down), or the other way (Up after Down, Left after Right).
  static bool SameWay(Asked asked, Asked before) noexcept;
  static bool OtherWay(Asked asked, Asked before) noexcept;

  void ListBooks() noexcept;
  void OpenBook(std::size_t index) noexcept;
  // The bundle is open, or would not open.
  void BookOpened() noexcept;
  // Where the open book's place is saved: nothing if the path would be
  // too long.
  std::string PlacePath() const;
  // Reads where the open book was left. True if it is to be opened there.
  bool ReadPlace() noexcept;
  // The chapter the book was left in is open: where in it.
  void FindLeft() noexcept;
  // Keeps the place of the page just shown, to be saved.
  void KeepPlace() noexcept;
  // Saves the place kept, if it is not the one saved already.
  void SavePlace() noexcept;
  // Takes what the reader chose to the setting. False if the image has no
  // face to read in.
  bool Choose() noexcept;
  // Does what a button asked for, if it can be done from the page shown or
  // on its way. True if a page is now being looked for.
  bool TakeAsked() noexcept;
  // Whether the page on its way was asked for from a page of the book that
  // is on the panel, which it can be given up for.
  bool FromShown() const noexcept;
  // A press while a page is on its way: done now, if it can be. True if it
  // was, and the turn is over.
  bool TakeOver() noexcept;
  // What was on its way is given up, and the page on the panel stays.
  void BackToShown() noexcept;
  // Whether the page after the one shown is to be set ahead now; a turn of
  // setting it, until `until`; and what was set ahead given up.
  bool AheadWanted() const noexcept;
  void AheadStep(std::uint64_t until) noexcept;
  void DropAhead() noexcept { ahead_ = Ahead::kNone; }
  // Takes what was set ahead as the page for `goal`, if it is that page.
  // True if it did.
  bool TakeAhead(const Goal& goal) noexcept;
  // When a page is begun with more faces held than kKeptFaces, all are
  // given up.
  void KeepFewFaces() noexcept;
  // What the pager remembered of blocks is forgotten, and what was set
  // ahead with it.
  void ForgetBlocks() noexcept;
  void Go(const Goal& goal) noexcept;
  void SeekStep() noexcept;
  // The chapter looked at has nothing to show: on to the next, or none.
  void Advance() noexcept;
  // Nothing new can be shown.
  void Stay() noexcept;
  // Shows a page with nothing on it, and says why.
  void EmptyPage(std::string_view why) noexcept;
  // Shows the note `note` of the chapter looked for, whose record is
  // `record`, as its page.
  void ShowNote(Note note, const epub::BundleChapter& record) noexcept;
  void BeginPaging() noexcept;
  void PagingDone() noexcept;
  void BeginDrawing() noexcept;
  // The page's pictures are made, or were given up: what became of them
  // said.
  void SayPictures() noexcept;
  // The page's glyphs are placed: its pictures are made, if it has any,
  // and then it is shown.
  void Drawn() noexcept;
  void ShowDrawn() noexcept;
  void Finished() noexcept;
  // What a tour does when what it asked for has been done.
  void TourOn() noexcept;
  void SayFaces() noexcept;
  void Fail() noexcept;

  // The menu: opened, from the page shown; drawn as the list it shows and
  // given to the panel; what an action came to; and closed, the page shown
  // before it asked for again.
  void OpenMenu() noexcept;
  void ShowMenu() noexcept;
  void DrawMenu() noexcept;
  void MenuActed(Menu::Result result) noexcept;
  void CloseMenu() noexcept;
  // What the menu's lists hold (MenuSource).
  std::string MenuTitle(std::uint16_t list) const override;
  std::size_t MenuCount(std::uint16_t list) const override;
  std::string MenuLabel(std::uint16_t list, std::size_t index) const override;
  MenuItem MenuItemAt(std::uint16_t list, std::size_t index) const override;
  MenuAfter MenuChoose(std::uint16_t list, std::size_t index) override;
  // The size, the kind of face or the way lines are justified chosen: taken
  // to the setting, and said. False if the image has no face to read in.
  bool ChooseSetting() noexcept;

  core::Display& display_;
  core::Clock& clock_;
  core::Storage& storage_;
  core::TraceStream& stream_;
  core::ByteMap& fontMap_;
  std::string_view defaultLanguage_;
  std::uint16_t margin_;

  bool tour_ = false;
  bool tourDone_ = false;
  std::size_t tourSteps_ = 0;

  State state_ = State::kNotStarted;
  Phase phase_ = Phase::kIdle;
  Asked asked_ = Asked::kNothing;
  std::size_t bookAsked_ = 0;  // The book Asked::kBook opens.
  bool sleepAsked_ = false;
  GlyphPanel::Press pressAsked_;  // The press `asked_` came of, if any.

  // The menu, the action it is to take once the panel is at rest, and
  // whether the panel has shown it as it is; whether something chosen in
  // it changes how pages are set.
  Menu menu_{*this};
  Action menuAction_ = Action::kNone;
  bool menuShown_ = false;
  bool menuChanged_ = false;

  // The faces, and what the reader chose.
  draw::FontImage fonts_;
  layout::FaceMeasure measure_;
  layout::FaceSetting setting_;
  // A hyphenator for each built-in table.
  std::unique_ptr<layout::Hyphenator[]> hyphenators_;
  std::size_t hyphenatorCount_ = 0;
  layout::ReadingChoices choices_;
  std::size_t facesSaid_ = 0;  // How many were held when a line last said.

  // The books, and the one that is open.
  std::vector<std::string> names_;
  std::size_t book_ = 0;
  std::array<std::uint8_t, 4096> fileBuffer_{};
  core::BlockFile file_{fileBuffer_};
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> bundlePage_{};
  epub::Bundle bundle_{bundlePage_};
  // The open book's own language, as its bundle has it.
  std::array<std::uint8_t, epub::kSegmentMostLanguage> bookLanguageRoom_{};
  std::string_view bookLanguage_;
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> readerPage_{};
  epub::SegmentReader reader_{readerPage_};
  std::size_t chapters_ = 0;
  bool chapterOpen_ = false;        // The reader has a chapter open,
  std::size_t openChapter_ = 0;     // which is this one,
  epub::BundleChapter openRecord_;  // whose record is this.

  // Where the book was left, and the page shown saved.
  epub::PlaceFile places_{storage_};
  epub::SavedPlace left_;       // Where it was left, as read, while it is being found.
  bool hasSaved_ = false;       // A place of the book is saved:
  epub::SavedPlace saved_;      // this one.
  bool savePending_ = false;    // The place of the page last shown is to be saved:
  epub::SavedPlace pending_;    // this,
  std::uint64_t saveAtUs_ = 0;  // then.
  bool placesMade_ = false;     // The folder of the places is there.
  std::size_t placesSaved_ = 0;

  // The page shown or on its way.
  bool hasPage_ = false;
  bool needsShow_ = false;  // It was given up, or gone past, before the panel showed it.
  std::size_t chapter_ = 0;
  Note note_ = Note::kNone;         // It is a note,
  std::uint8_t noteReason_ = 0;     // for the reason its chapter's record gave,
  std::string noteTitle_;           // and the last note drawn said this,
  std::string noteText_;            // and this.
  GlyphPanel::Press press_;         // The press it was asked for by, if any,
  Asked flight_ = Asked::kNothing;  // and what that press asked for.
  bool hasShown_ = false;           // The page on the panel is of a chapter:
  std::size_t shownBook_ = 0;       // of this book,
  std::size_t shownChapter_ = 0;    // this chapter,
  layout::ChapterPage shownPage_;   // where in it,
  Note shownNote_ = Note::kNone;    // and whether it is a note.
  layout::ChapterPage page_;
  std::size_t lineCount_ = 0;
  std::size_t shown_ = 0;

  // The page being looked for.
  Goal goal_;
  Seek seek_ = Seek::kRecord;
  epub::BundleChapter record_;

  // The page after the one shown, set ahead: of which chapter, from where,
  // and how long setting it has taken.
  Ahead ahead_ = Ahead::kNone;
  std::size_t aheadChapter_ = 0;
  layout::ChapterPlace aheadFrom_;
  std::uint64_t aheadUs_ = 0;
  // The page being made came set ahead, in part or wholly, which took this
  // long before it was asked for.
  bool cameAhead_ = false;
  std::uint64_t cameAheadUs_ = 0;

  // The page's pictures.
  std::unique_ptr<PagePictures> pictures_;
  bool epubSaid_ = false;  // A line has said where the open book's EPUB is.

  // The setter, the pager and what they work in. The pager gives a page's
  // lines in records of its own, and they are copied for the page to be
  // drawn from, so that the page after can be set while it is shown.
  std::unique_ptr<layout::LineBreaker::Node[]> nodes_;
  std::unique_ptr<layout::ParagraphSetter::Record[]> records_;
  std::unique_ptr<layout::ParagraphSetter> setter_;
  std::unique_ptr<layout::PageFromBottom::Entry[]> entries_;
  std::unique_ptr<layout::ChapterLine[]> pagerLines_;
  std::unique_ptr<layout::ChapterLine[]> lines_;
  std::unique_ptr<layout::ChapterPager> pager_;
  // The bytes of the page's own pictures, which the panel places them from.
  std::unique_ptr<std::uint8_t[]> letters_;

  // The page's glyphs and the panel, and what draws a page, or the menu,
  // into them.
  GlyphPanel panel_;
  PageDrawer drawer_;
  MenuDrawer menuDrawer_;

  // How long the parts of making the page took.
  std::uint64_t openUs_ = 0;
  std::uint64_t pagedUs_ = 0;
  std::uint64_t drawnUs_ = 0;
  std::uint64_t picturedUs_ = 0;
};

}  // namespace bn::reader
