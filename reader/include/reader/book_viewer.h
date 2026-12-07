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
#include "epub/memory_budget.h"
#include "epub/place_file.h"
#include "layout/chapter_pager.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "layout/hyphenator.h"
#include "reader/actions.h"
#include "reader/book_importer.h"
#include "reader/book_shelf.h"
#include "reader/glyph_panel.h"
#include "reader/menu.h"
#include "reader/menu_drawer.h"
#include "reader/page_drawer.h"
#include "reader/page_finder.h"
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
//   Alignment           left, as in the book, justified
//   Books               the books, the one open among them
//
// An option chosen is taken at once, and the menu shown again in it; a
// book chosen is opened, where it was left, and the menu closed. Once the
// menu is closed the page shown before it is shown again: the same page, or
// where something chosen changes how pages are set, the page about the
// place it began at.
//
// The books are listed and opened, and where each was left kept, by
// reader::BookShelf (reader/book_shelf.h). The place of a page is saved in
// a file of its own, of the bundle's name, in the folder's .places
// (epub/place_file.h): once a page has been shown, grays and all, and kSaveAfterUs have gone by with no other asked
// for; and before the panel is put to sleep, and before another book is
// opened, if the page shown has not been saved by then. A book is opened
// where it was left, if its place is of the same book's EPUB, and from
// its start otherwise. On a tour no place is read or saved.
//
// The books are the files of the folder, in the order of their names: the
// bundles, and the EPUBs that have none beside them. A chapter is a
// document of the book's spine that was imported and has something in it;
// the others are passed over, in whichever direction is being gone. The
// page after a chapter's last is the first of the chapter after, and the
// page before its first is the last of the chapter before.
//
// A book with no bundle it can use has one made from its EPUB as it is
// opened, by reader::BookImporter, with none of its chapters imported yet,
// and is then opened as any other: an EPUB with no bundle beside it; a
// bundle of another version of the format, or damaged, made again from the
// first EPUB of its name that is found (reader/book_epub.h); and a bundle of
// another EPUB than the one beside it, made again from that one
// (BookShelf::ToBeMade()). A bundle that cannot be made is not left half
// made. The memory, the note after kImportNoteAfterUs and sleep are as for
// a chapter (below), and what is asked meanwhile waits, as it does while
// any book's first page is on its way. A book that cannot be made is a note
// that says so and why, with no page of the book; closing the menu on it
// tries again.
//
// A document that is not imported yet is imported when it is come to, the
// chapter of the place a book was left at first, by reader::BookImporter
// (reader/book_importer.h), and its page then looked for again. It is
// imported from the book's EPUB, found by the bundle's name
// (reader/book_epub.h), as long as the bundle says and with the checksum of
// its ZIP directory the bundle says; the bundle is closed while the
// importer adds the chapter to it, and opened again after. The viewer
// allocates the importer for the chapter and frees it afterward.
//
// On a device with PSRAM, the importer's memory fits beside the viewer's.
// The viewer shows a note that it is preparing the chapter once the import
// has taken kImportNoteAfterUs, and the note stays until the page appears.
// On a device without PSRAM, the application calls GiveUpMemoryToImport().
// The viewer then shows the note at once, and waits until the panel has
// started the note's refresh. It frees all the memory it holds except its
// own object: the memory it lays out and draws pages in (the finder's, the
// painter's and the pictures'), the panel's list and bands, and the letters
// for a page's own pictures. It imports the chapter, and then allocates all
// of that memory again.
//
// A chapter that cannot be imported, for
// want of the EPUB or of the memory, or because importing it failed, is a
// note that says so and why; nothing is recorded of it, and it is tried
// again when it is next come to. While a chapter is imported, a press the
// other way gives the import up, as it gives up a page on its way, and so
// does the panel being put to sleep; anything else waits for the page.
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
// Up shows the page shown before, as it was shown. The viewer keeps the
// last kPagesRemembered pages of the book open that it has shown, each
// once: where each began and ended, and whether it was filled down from its
// first line or up from its last. The page before the one shown is the one
// of them that ended where it begins, set again the same way, which sets
// the same lines; from a chapter's start, the page that ended the chapter
// just before, where that chapter is whole. Filled up anew, it could hold a
// line or two more at its top, where the page shown there going down ended
// early to keep lines together. Another book, or another size, typeface or
// justification, empties the history; and where it has no such page, the
// page before is filled up, as a page never shown is.
//
// A page is found and set by reader::PageFinder (reader/page_finder.h),
// which also finds the notes: filled down from the line after the page
// shown, the page shown before it as it was, filled up to the line before
// it, or, where the size or the face has changed, the page about the place
// the page shown began at; and drawn
// by reader::PageDrawer (reader/page_drawer.h), which reads the blocks of
// the page's lines again from the chapter and places their glyphs, dropped
// capitals, markers, rules, lines under text and pictures. The page's text
// is as far in from each edge of the panel as the margin the viewer is
// given. The book's own language is read from its bundle when it is opened,
// and given to the finder, whose chapters are set in it.
//
// The fonts image is read through a core::ByteMap, as a device has it.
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
// shown, the finder sets the page after it ahead, in turns of
// kAheadSliceUs, and the setting is done while the page shown is read. It
// is set as it would be after the press, faces and all: a page begun with
// more faces held than kKeptFaces gives them up first, so setting it ahead
// waits for the panel to let go of the page shown. Once the panel has let go
// of it, and the page after is set, that page is drawn ahead too, into the
// list the page shown is done with, in the same turns: its glyphs placed
// (reader/page_drawer.h), its pictures made, and, where the page turned next
// would be shown by a fast refresh, written into the panel ahead of its
// showing (GlyphPanel::Prepare()). Down then has only to start the refresh,
// or to go on from as far as the page after had got. Anything else asked
// leaves what was set or drawn ahead, and so does anything that changes how
// pages are set: the list is drawn into again, and the panel writes a page
// shown as any other.
//
// Once the page after has been drawn and written ahead, or where it is not
// to be, the finder sets the page before the one shown ahead in the same
// turns: the page as it was shown, where the viewer has it, and otherwise
// the page filled up to the top of the page shown. Up then takes that page
// as Down takes the page after, and only draws and writes it. The finder
// sets it only in the chapter of the page shown, and only while no more
// faces are held than kKeptFaces, so that it gives up no face the page
// after was drawn in. The viewer does not set the page before ahead while
// drawing ahead is off (DrawAhead()). A tour asks for its next page only
// once there is nothing more to do ahead, as a reader turns a page that
// has been read.
//
// Every press counts. The viewer takes presses in the order they arrive,
// and keeps up to kMostWaiting of them while it cannot take them yet. It
// drops a press that arrives while that many wait, and logs a line. While a
// page is on its way, the viewer takes a press as soon as it can:
//   - a press the same way as the one that asked for the page (Down after
//     Down) waits until the page is set, and the viewer then goes past the
//     page without drawing or showing it;
//   - a press the other way (Up after Down, Left after Right) gives up the
//     page on its way. If the viewer went past pages on the way to it, it
//     sets the last of them again, as it was set, and shows it. Otherwise
//     the page shown stays, and the viewer leaves the panel alone;
//   - a press for a chapter waits until the page on its way is set, and the
//     viewer takes it from that page;
//   - the menu waits for the page, and opens once the page is on the panel.
// So Down, Down and Up while a refresh is under way show the page after the
// one shown, and Down and Up show nothing new. The viewer keeps the goal of
// the page on its way, and of each page it went past since the page shown,
// up to kMostLegs of them; a press that would go past more waits until the
// page on its way is shown.
// The viewer lets a refresh that has begun finish, but gives up its grays.
// While a book's first page is on its way, there is no page of the book to
// return to, so the viewer takes a press once that page is drawn, from it.
// While the menu is open, the menu takes each press, in order, once the
// panel is at rest, and the viewer then draws and shows the menu once. For
// each page shown, the viewer logs where the page is and how long making it
// took, and, on another line, how long the panel took to show it.
//
// The memory for the glyphs of a page, the bands, the bytes of the page's
// own pictures, the finder's breaker, setter, pager's records and lines of
// the page found, and the drawer's painter is taken from the heap at
// Start(): about 92 KB for the X4's panel. What a page's
// pictures need is taken the first time it is wanted, and kept: about 4.5
// KB to show one the cache has, and about 106 KB more to make one
// (reader/page_pictures.h).
class BookViewer final : public Screen, private MenuSource {
 public:
  static constexpr std::string_view kFolder = BookShelf::kFolder;
  // Where the books' places are saved, a file for each, of the bundle's
  // name. It begins with a dot, and is passed over as the books are listed.
  static constexpr std::string_view kPlaces = BookShelf::kPlaces;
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
    kNone,             // A page of the chapter's text.
    kRefused,          // That nothing of the chapter could be imported.
    kCutShort,         // That the rest of the chapter, after the page before, could not be.
    kNotImported,      // That the chapter is not imported, and could not be now.
    kBookNotImported,  // That the book has no bundle it can use, and one could not be made now.
    kBookNotOpened,    // That the book cannot be opened, or its page shown (NotOpened says why).
    kNoBooks,          // That the folder has no books.
  };

  // Why a book cannot be opened, or the page it was at shown, other than
  // for want of a bundle (NotImported).
  enum class NotOpened : std::uint8_t {
    kNotABook,       // Its file is no bundle, and there is no EPUB of its name.
    kUnreadable,     // Its file could not be read, or its bundle could not be opened.
    kNotPrepared,    // Its bundle was made, and still cannot be opened.
    kNothingToShow,  // No chapter of it has anything to show.
    kPageNotSet,     // The page it was at could not be set again.
  };

  // Why a chapter, or a book's bundle, could not be imported now.
  enum class NotImported : std::uint8_t {
    kNoEpub,    // The book's EPUB is not on the card.
    kNoMemory,  // There is not the memory free.
    kFailed,    // Importing it failed.
  };

  // What a bundle made here says made it.
  static constexpr std::string_view kMadeBy = "book viewer";

  // The widest margin left round the text, on a panel whose page is `width`
  // by `height`: a quarter of its narrower side, 120 pixels on an X4. A
  // margin given wider is held to it.
  static constexpr std::uint16_t MostMargin(std::uint16_t width, std::uint16_t height) noexcept {
    return static_cast<std::uint16_t>((width < height ? width : height) / 4);
  }
  // The size text is first read at, in pixels: the image's nearest.
  static constexpr std::uint16_t kFirstSize = 30;
  // The most books of the folder that are listed.
  static constexpr std::size_t kMostBooks = BookShelf::kMostBooks;
  // The most lines of a page: one of more is cut short there.
  static constexpr std::size_t kMostLines = PageFinder::kMostLines;
  // When a page is begun with more faces than this held, all are given up.
  static constexpr std::size_t kKeptFaces = PageFinder::kKeptFaces;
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
  // How long a chapter is imported before a note says it is being.
  static constexpr std::uint64_t kImportNoteAfterUs = 1'000'000;
  // On a tour: the pages gone forward through in each book, and then back.
  static constexpr std::size_t kTourForward = 6;
  static constexpr std::size_t kTourBack = 2;
  // How many of the pages shown are kept, for Up to show the page before as
  // it was shown.
  static constexpr std::size_t kPagesRemembered = 32;
  // How many presses wait to be taken, at the most.
  static constexpr std::size_t kMostWaiting = 16;
  // How many pages the route from the page shown holds, at the most: the
  // page on its way and the pages gone past before it.
  static constexpr std::size_t kMostLegs = 16;

  using Placed = GlyphPanel::Placed;

  // `fonts` has the bytes of the fonts image (draw/font.h), and
  // `defaultLanguage` is the tag of the reader's default language, which a
  // book that names none is taken to be in; both have to outlast the viewer.
  // `margin` is the space left round the page's text, in pixels, on every
  // side, held to MostMargin() at Start(). `budget` is what a chapter is
  // imported with: the device's (epub/memory_budget.h).
  BookViewer(core::Display& display, core::Clock& clock, core::Storage& storage, core::TraceStream& stream,
             core::ByteMap& fonts, std::string_view defaultLanguage, std::uint16_t margin,
             const epub::MemoryBudget& budget = epub::kBudgetWithoutPsram);
  ~BookViewer() override;
  BookViewer(const BookViewer&) = delete;
  BookViewer& operator=(const BookViewer&) = delete;

  // Has the viewer go through the books by itself, for timing it on a
  // device with nobody at the buttons: in each book, kTourForward pages
  // forward from its start and then kTourBack back, each timed from when the
  // tour asked for it as a page a button asks for is from the press; a line
  // says when it is done, and the buttons are then as they always are. Call
  // before Start().
  void Tour() noexcept { tour_ = true; }
  // How lines are justified to begin with (layout::Justification): ragged
  // unless this says otherwise. Call before Start().
  void Justify(layout::Justification justification) noexcept { choices_.justification = justification; }
  layout::Justification Justification() const noexcept { return choices_.justification; }
  bool TourDone() const noexcept { return tourDone_; }
  // Makes the viewer free all the memory it can for every chapter or book
  // that it imports, after it shows its note. The application calls it on a
  // device without PSRAM, where the importer does not fit beside the viewer;
  // tests call it on a computer. Without it, the viewer allocates the
  // importer beside its own memory, and frees its memory only if that
  // allocation fails. Call it before Start().
  void GiveUpMemoryToImport() noexcept { giveUpMemory_ = true; }
  // Whether the page after the one shown is drawn and written ahead: it is
  // unless this says not. Call before Start(); for tests that look at the
  // list (Glyphs(), Lines()) as the page shown has it, which drawing ahead
  // fills with the page after.
  void DrawAhead(bool on) noexcept { drawAhead_ = on; }

  void Start() noexcept override;
  void OnInput(const core::InputEvent& event) noexcept override;
  void Tick() noexcept override;
  void Sleep() noexcept override;
  bool Resting() const noexcept override { return state_ == State::kAsleep || state_ == State::kFailed; }
  bool WorkWaiting() const noexcept override;

  State CurrentState() const noexcept { return state_; }
  // The names of the books, in the order they are shown; and which is open.
  const std::vector<std::string>& Books() const noexcept { return shelf_.Names(); }
  std::size_t Book() const noexcept { return shelf_.Book(); }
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
  // Whether a chapter, or a book's bundle, is being imported; how many
  // chapters have been, how many bundles made, and how many times the memory
  // of the pages was given up for one; what the note that one is being
  // imported says; and why the last that could not be was not.
  bool Importing() const noexcept { return phase_ == Phase::kImporting; }
  std::size_t ChaptersImported() const noexcept { return imported_; }
  std::size_t BooksMade() const noexcept { return booksMade_; }
  std::size_t MemoryGivenUp() const noexcept { return memoryGivenUp_; }
  const std::string& ImportTitle() const noexcept { return importTitle_; }
  NotImported WhyNotImported() const noexcept { return whyNot_; }
  // Why the last book that could not be opened was not.
  NotOpened WhyNotOpened() const noexcept { return whyNotOpened_; }
  // How many pages have been fully shown, and how many places saved.
  std::size_t Shown() const noexcept { return shown_; }
  std::size_t PlacesSaved() const noexcept { return shelf_.PlacesSaved(); }
  // The size text is read at, and whether in the serif or the sans.
  std::uint16_t Size() const noexcept { return setting_.Size(); }
  draw::FaceRole Role() const noexcept { return choices_.kind; }
  // Whether the page last shown had its gray pass.
  bool GrayShown() const noexcept { return panel_.GrayShown(); }
  // The page last drawn, or being drawn: its lines, until another is to be
  // drawn, its glyphs, and its size.
  std::span<const layout::ChapterLine> Lines() const noexcept { return finder_.Lines(); }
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
    kImporting,    // The chapter looked for being imported (Import says how far).
  };

  // How far importing a chapter, or making a book's bundle, has got.
  enum class Import : std::uint8_t {
    kLooking,    // The book's EPUB is looked for, a name at a time,
    kOpening,    // and one of its length opened, if it is the bundle's.
    kAdding,     // The bundle is opened to be added to,
    kChapter,    // and the chapter imported.
    kReopening,  // The book is opened again.
    kRoom,       // The viewer shows the note, then frees its memory for the importer.
    kFinding,    // The EPUB a bundle is to be made of is looked for, a name at a time,
    kReading,    // and opened, and its package read;
    kMaking,     // and the bundle made.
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

  // How far the page after the one shown has been drawn ahead.
  enum class DrawnAhead : std::uint8_t {
    kNone,       // Not begun.
    kDrawing,    // Its glyphs are being placed.
    kPicturing,  // Its pictures are being made.
    kDrawn,      // Drawn, waiting for the panel to be at rest to be written ahead.
    kWriting,    // The panel is writing it ahead of its showing.
    kDone,       // All that is to be done ahead of it is done.
  };

  using Goal = PageFinder::Goal;
  using Entry = PageFinder::Entry;

  // Whether a press goes the other way from the one before it (Up after
  // Down, Left after Right).
  static bool OtherWay(Asked asked, Asked before) noexcept;

  void OpenBook(std::size_t index) noexcept;
  // The bundle is open, or would not open.
  void BookOpened() noexcept;
  // Keeps the place of the page just shown, to be saved kSaveAfterUs later.
  void KeepPlace() noexcept;
  // Takes what the reader chose to the setting. False if the image has no
  // face to read in.
  bool Choose() noexcept;
  // What a press of `action` asks for on a page: nothing for Back.
  static Asked AskedOf(Action action) noexcept;
  // Moves the oldest press that waits into `asked_`, if nothing is asked
  // and the menu is not open.
  void TakeWaiting() noexcept;
  // Removes the oldest press that waits, and returns it.
  struct Waiting {
    Action action = Action::kNone;
    GlyphPanel::Press press;
  };
  Waiting PopWaiting() noexcept;
  // Gives the menu every press that waits, in order, and shows the menu
  // once after them, unless one of them closed it.
  void TakeMenuPresses() noexcept;
  // Does what a button asked for, if it can be done from the page shown or
  // on its way. True if a page is now being looked for.
  bool TakeAsked() noexcept;
  // Begins the page that `goal` leads to, which `asked` asked for: gives up
  // the page on its way, if it is being drawn or written, and takes the
  // page set or drawn ahead where that is the page asked for.
  void BeginPage(const Goal& goal, Asked asked, bool asShown, DrawnAhead drawn) noexcept;
  // Removes the page on its way from the route and begins the page gone
  // past before it, as it was set. The route holds at least two pages.
  void BackAlongRoute() noexcept;
  // Whether the page on its way was asked for from a page of the book that
  // is on the panel, which it can be given up for.
  bool FromShown() const noexcept;
  // A press while a page is on its way: done now, if it can be. True if it
  // was, and the turn is over.
  bool TakeOver() noexcept;
  // Abandons what was on its way, and keeps the page on the panel; and
  // draws and shows the current page again, for when the panel shows the
  // note that a chapter or a book is being prepared in its place.
  void BackToShown() noexcept;
  void ShowShownAgain() noexcept;
  // The page shown kept with the pages shown before it, if it is a page and
  // is not among them; those pages forgotten; and the goal for the page
  // before the one shown as it was shown, if it is among them.
  void RememberShown() noexcept;
  void ForgetShown() noexcept;
  bool ShownBefore(Goal& goal) const noexcept;
  // The goal for the page before the one shown: as it was shown, where the
  // pages shown have it, and true; otherwise filled up, or the chapter
  // before at its end, and false.
  bool PreviousGoal(Goal& goal) const noexcept;
  // Whether the page after the one shown is to be set ahead now.
  bool AheadWanted() const noexcept;
  // Whether the page before the one shown is to be set ahead now, and its
  // goal.
  bool BeforeWanted(Goal& goal) const noexcept;
  // Whether it is to be drawn ahead, and not all of it is yet; whether a
  // turn of that can be had now, without waiting for the panel; a turn of
  // it, until `until`; and the page drawn ahead, as far as `drawn` had got,
  // taken as the page asked for.
  bool DrawAheadWanted() const noexcept;
  bool DrawAheadReady() const noexcept;
  void DrawAheadStep(std::uint64_t until) noexcept;
  void TakeDrawnAhead(DrawnAhead drawn) noexcept;
  // The finder is to look for the page of `goal`; and what a step of its
  // came to, taken up.
  void Go(const Goal& goal) noexcept;
  void Looked(PageFinder::Found found) noexcept;
  // The finder has found the page: it is drawn.
  void PageFound() noexcept;
  // Nothing new can be shown.
  void Stay() noexcept;
  // Shows the note that the book cannot be opened, or its page shown, for
  // the reason `plain`, which the note says; the log says `why`.
  void NotOpenedNote(NotOpened plain, std::string_view why) noexcept;
  // Shows the note that the folder has no books.
  void ShowNoBooks() noexcept;
  // Shows the note `note` of the chapter looked for, whose record is
  // `record`, as its page.
  void ShowNote(Note note, const epub::BundleChapter& record) noexcept;
  // Draws the note `title` and `text` into the panel and shows it.
  void DrawAndShowNote() noexcept;

  // Importing the chapter looked for: begun; the importer had, the memory
  // of the pages given up for it if it cannot be had beside them, and that
  // memory taken back; a step of it; what could not be done; the importer
  // let go, and the book opened again; the book open again, and the page
  // looked for again, or what else is to be done; given up for a press or
  // for sleep; and the notes that it is being imported, and that it could
  // not be.
  void BeginImport() noexcept;
  // Making the bundle of the book being opened, which has none it can use:
  // begun; a step of it, until the importer is taken and the EPUB opened;
  // the importer let go, and the book opened, or what else is to be done;
  // and the note that it could not be made.
  void BeginMaking() noexcept;
  void FindStep() noexcept;
  void AfterMaking() noexcept;
  void ShowBookNotImported() noexcept;
  // TakeImporterBeside() allocates the importer beside the viewer's memory,
  // where the viewer may try that, and returns whether it succeeded.
  // MakeRoom() shows the note at once and moves to Import::kRoom. In that
  // state, RoomStep() waits until the panel has the note, then frees the
  // viewer's memory (GiveUpMemory()) and allocates the importer.
  // TakeMemoryBack() allocates the viewer's memory again afterward.
  bool TakeImporterBeside() noexcept;
  void MakeRoom() noexcept;
  void RoomStep() noexcept;
  void GiveUpMemory() noexcept;
  bool TakeMemoryBack() noexcept;
  void ImportStep() noexcept;
  void ImportFailed(NotImported why) noexcept;
  void FinishImport() noexcept;
  void AfterImport() noexcept;
  void GiveUpImport() noexcept;
  // Draws and shows the note that the viewer is preparing a chapter or a
  // book: after the import has taken a while, or at once, before the viewer
  // frees its memory.
  void ShowImportNote(bool atOnce) noexcept;
  void ShowNotImported() noexcept;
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
  Asked tourAsk_ = Asked::kNothing;  // What the tour asks for once nothing is left to do ahead.

  // The page after the one shown drawn ahead: whether it is to be, how far
  // it has got, whether its pictures were begun and the panel took it to
  // write ahead, and how long drawing, making and writing it took; and of
  // the page being shown, the same of what came ahead.
  bool drawAhead_ = true;
  DrawnAhead drawnAhead_ = DrawnAhead::kNone;
  bool madeAhead_ = false;
  bool writtenAhead_ = false;
  std::uint64_t drawnAheadUs_ = 0;
  std::uint64_t madeAheadUs_ = 0;
  std::uint64_t writtenAheadUs_ = 0;
  bool cameDrawnAhead_ = false;
  bool cameMadeAhead_ = false;
  bool cameWrittenAhead_ = false;
  std::uint64_t cameDrawnAheadUs_ = 0;
  std::uint64_t cameMadeAheadUs_ = 0;
  std::uint64_t cameWrittenAheadUs_ = 0;

  State state_ = State::kNotStarted;
  Phase phase_ = Phase::kIdle;
  Asked asked_ = Asked::kNothing;
  std::size_t bookAsked_ = 0;  // The book Asked::kBook opens.
  bool sleepAsked_ = false;
  GlyphPanel::Press pressAsked_;  // The press `asked_` came of, if any.

  // The presses that wait to be taken, the oldest at `waitingAt_`.
  std::array<Waiting, kMostWaiting> waiting_{};
  std::size_t waitingAt_ = 0;
  std::size_t waitingCount_ = 0;

  // The route from the page shown: the goal each page was set from, with
  // what asked for it and whether it was set as it was shown. The last is
  // the page on its way, and the others are the pages gone past before it.
  struct Leg {
    Goal goal;
    Asked asked = Asked::kNothing;
    bool asShown = false;
  };
  std::array<Leg, kMostLegs> route_{};
  std::size_t legs_ = 0;

  // The menu, whether the panel has shown it as it is, and whether
  // something chosen in it changes how pages are set.
  Menu menu_{*this};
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

  // The books, the one that is open, and where each was left; and when the
  // place kept of the page shown is to be saved.
  BookShelf shelf_;
  std::uint64_t saveAtUs_ = 0;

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
  std::size_t shown_ = 0;

  // A page shown, as it is kept: of which chapter, where it began and
  // ended, whether it was filled down from its first line or up from its
  // last, and whether it was the last page of a chapter imported whole.
  struct PageShown {
    std::size_t chapter = 0;
    layout::ChapterPlace first;
    layout::ChapterPlace next;
    bool filledDown = true;
    bool endsChapter = false;
  };
  // The pages shown of the book open, each once, the last kPagesRemembered
  // of them, the newest just before `historyAt_`; and whether the page on
  // its way was asked for as it was shown.
  std::array<PageShown, kPagesRemembered> history_{};
  std::size_t historyCount_ = 0;
  std::size_t historyAt_ = 0;
  bool asShown_ = false;

  // The page's pictures.
  std::unique_ptr<PagePictures> pictures_;
  bool epubSaid_ = false;  // A line has said where the open book's EPUB is.

  // What finds and sets the pages.
  PageFinder finder_;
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

  // The state of a chapter's import: the budget and the importer, and how
  // far the import has got; which chapter, and what the bundle records of
  // the book, which the EPUB must match; the EPUB being looked for, by the
  // names it may have, and which name is next; when the import began; whether
  // the note is on its way to the panel, and whether the viewer has drawn it;
  // whether the import was cancelled, or failed and why; whether the book's
  // bundle is closed; and whether the viewer has freed its memory for the
  // import.
  epub::MemoryBudget budget_;
  std::unique_ptr<BookImporter> importer_;
  Import import_ = Import::kLooking;
  std::size_t importChapter_ = 0;
  epub::BundleBook importOf_;
  std::string epubPath_;
  std::size_t epubAt_ = 0;
  std::uint64_t importBeganUs_ = 0;
  bool importNoteOn_ = false;
  bool importNoteDrawn_ = false;
  bool importGivenUp_ = false;
  bool importFailed_ = false;
  NotImported whyNot_ = NotImported::kNoEpub;
  NotOpened whyNotOpened_ = NotOpened::kUnreadable;
  std::string notOpenedWhy_;  // What the log says of it.
  std::string importTitle_;
  bool bundleClosed_ = false;
  bool memoryOut_ = false;
  bool giveUpMemory_ = false;
  std::size_t imported_ = 0;
  std::size_t memoryGivenUp_ = 0;
  // Making a book's bundle: whether it is that, and not a chapter, being
  // imported; when the EPUB it is made of was last written; whether
  // anything of it has been written, which is taken away if it is not
  // finished; whether one was made as the book was last chosen, which is not
  // made again if it still cannot be used; and how many have been.
  bool making_ = false;
  std::uint32_t epubModified_ = 0;
  bool bundleBegun_ = false;
  bool madeBook_ = false;
  std::size_t booksMade_ = 0;
};

}  // namespace bn::reader
