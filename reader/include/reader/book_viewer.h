#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/clock.h"
#include "core/display.h"
#include "core/haptics.h"
#include "core/input.h"
#include "core/light.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "draw/font.h"
#include "epub/bundle.h"
#include "epub/contents_index.h"
#include "epub/memory_budget.h"
#include "layout/chapter_lines.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "layout/hyphenator.h"
#include "reader/actions.h"
#include "reader/battery_level.h"
#include "reader/book_menu.h"
#include "reader/book_shelf.h"
#include "reader/card_paths.h"
#include "reader/chapter_titles.h"
#include "reader/desk.h"
#include "reader/glyph_panel.h"
#include "reader/import_ahead_chooser.h"
#include "reader/menu.h"
#include "reader/menu_drawer.h"
#include "reader/page_count.h"
#include "reader/page_drawer.h"
#include "reader/page_finder.h"
#include "reader/page_history.h"
#include "reader/page_memory.h"
#include "reader/screen.h"
#include "reader/settings_file.h"
#include "reader/settings_keeper.h"
#include "reader/shelf_importer.h"
#include "reader/sleep_drawer.h"

namespace bn::reader {

// What the application shows in place of the test pattern when it is asked to
// show a book (ViewBook(), reader/viewers.h): the EPUBs in the card's /books,
// from the bundles that it makes of them (epub/bundle.h,
// reader/book_shelf.h), one page at a time, laid out in the faces of the
// fonts image as a book's styles request (layout/face_setting.h).
//
// The actions (reader/actions.h) move through it:
//
//   at start            the book that was open, where it was left, or the
//                       first book; by a full refresh
//   next                the next page, by a half refresh
//   previous            the page before
//   next chapter        the next chapter, from its start
//   previous chapter    the previous chapter, from its start
//   select, menu        the menu, from the page shown
//
// The menu (reader/book_menu.h) is a separate page, drawn as a page of text is
// and shown with a fast refresh: a row for each item of the list shown, under
// the list's title. The marked row has an outline around it, and the option
// in force is in bold. reader::BookMenu holds its lists (Contents, Sleep
// screen and Vibration) and its pages for the text and the front light, and
// passes each choice to the viewer (BookMenu::Owner). The viewer applies a
// chosen option at once, and shows the menu again with the new choice. The
// menu passes on what the reader chooses on the Text page only while the
// panel is at rest (BookMenu::Apply()), because the panel may be drawing from
// the faces of the previous choice until then. Books closes the menu and asks
// the shell to open the library.
//
// Choosing an entry of the table of contents closes the menu and shows the
// page where the entry begins. Contents has its mark on the entry that gives
// the page shown its title in the line below it, or, where there is none, on
// the one nearest to the start of the page's chapter. A heading that leads to
// no page leads to the first page of the entries under it, where one of them has
// one, and otherwise the menu stays on the list. Each time the menu opens,
// the viewer reads where the entries are in the bundle
// (epub/contents_index.h), in turns while the panel shows the menu, and the
// menu takes no press until that is done. An entry that points to an id is
// found once its chapter is open (PageFinder::Go()), so the viewer first
// imports a chapter that has not been imported yet, as it does for any page.
//
// Once the panel shows a page of controls, the Text page or the light's, the
// viewer passes each press and each finger's event on it to the menu as it
// comes (BookMenu::TakeEvent()), not with the presses that wait, so that the
// presses count and the light follows the finger while the panel refreshes.
// Once the menu is closed, the viewer shows again the page that was shown
// before it: the same page, or, where a choice changes how pages are laid out,
// the page about the place where that page began.
//
// reader::BookShelf (reader/book_shelf.h) lists and opens the books, and keeps
// where each was left. The viewer saves the place of a page in a separate file
// for each book, named after the bundle, in the folder's .places
// (epub/place_file.h). It saves the place once a page has been shown, including
// its grays, and kSaveAfterUs have passed with no other request. It also saves
// it before the panel goes to sleep, and before another book opens, if it has
// not saved the page shown by then. The viewer opens a book where it was left,
// if its place belongs to the same book's EPUB, and from its start otherwise.
//
// The viewer also keeps its settings on the card (reader/settings_file.h): the
// open book, the size, typeface and alignment, the sleep screen, the light's
// position and warmth once the reader has set them, and the vibration once
// the reader has chosen it. It reads them as it starts, opens the book they
// name if the card still has it, and lays out text as they say, except for an
// alignment that Justify() chose, which it does not keep. It saves them
// whenever it saves a place, if they changed. If it could not read them as it
// started, it reads them once it finds the card again, and saves none until
// it has read them or the reader has chosen something in the menu.
// On a tour, the viewer neither reads nor saves a place or its settings.
//
// The books are the files of the folder, in the order of their names: the
// bundles, and the EPUBs that have no bundle beside them. A chapter is a
// document of the book's spine that was imported and has content. The viewer
// skips the other documents, in whichever direction it is moving. The page
// after a chapter's last page is the first page of the next chapter, and the
// page before its first page is the last page of the previous chapter.
//
// When a book has no bundle that the viewer can use, the shelf importer
// (reader/shelf_importer.h) makes one from its EPUB with reader::BookImporter
// as the book is opened, with none of its chapters imported
// yet, and the viewer then opens the book like any other. This happens for an
// EPUB with no bundle yet; for a bundle of another version of the format, or a
// damaged one; and for a bundle made from the EPUB before it changed
// (BookShelf::ToBeMade()). The importer makes the bundle in the reader's
// folder, which the viewer creates if it is missing. The viewer does not leave
// a half-made bundle behind.
// The memory, the note after kImportNoteAfterUs and sleep are handled as for a
// chapter (below), and any request waits meanwhile, as it does while any book's
// first page is pending. For a book whose bundle cannot be made, the viewer
// shows a note that states this and why, with no page of the book; closing the
// menu on that note makes the viewer try again.
//
// When the viewer reaches a document that has not been imported yet, the shelf
// importer (reader/shelf_importer.h) imports it, starting with the chapter
// that holds the place where a book was left, and the finder then looks for
// its page again. The importer reads the chapter from the book's EPUB, if the
// EPUB has the length that the bundle records and its ZIP directory has the
// checksum that the bundle records. The finder stops reading the bundle while
// the importer adds the chapter to it, and opens the chapter again afterward.
// The viewer allocates the importer for the chapter and frees it afterward.
//
// On a device with PSRAM, the importer's memory fits beside the viewer's.
// The viewer shows a note that it is preparing the chapter once the import
// has taken kImportNoteAfterUs, and the note stays until the page appears.
// On a device without PSRAM, ViewBook() calls GiveUpMemoryToImport(),
// and the importer does not fit beside all of the viewer's memory. The
// viewer then frees the memory it lays out and draws pages in (the
// finder's, the painter's and the pictures'), which no note needs, and
// allocates the importer beside the rest: the panel's list and bands, and
// the letters for a page's own pictures. Since it can still draw, it shows
// the note only once the import has taken kImportNoteAfterUs, as on a
// device with PSRAM. Where the importer does not fit even so, or the panel
// is still busy with the page shown, whose pictures are in the memory it
// would free, the viewer shows the note at once, waits until the panel has
// started the note's refresh, and frees all the memory it holds except its
// own object. Either way, it allocates the memory it freed again after the
// import.
//
// For a chapter that the viewer cannot import, because the EPUB is missing,
// there is not enough free memory, or importing it failed, the viewer shows a
// note that states this and why. The viewer records nothing about the chapter,
// and tries again when it next reaches it. While the importer imports a
// chapter, a press in the other direction cancels the import, as it abandons a
// pending page, and so does putting the panel to sleep; any other request waits
// for the page.
//
// The viewer also imports chapters ahead, while the reader reads the page
// shown: once the panel is at rest, nothing else is left to do ahead, and no
// press has come for kImportAheadAfterUs since the last press or page.
// reader::ImportAheadChooser (reader/import_ahead_chooser.h) chooses the
// chapter: the nearest that has not been imported, as far as ImportReach
// allows. The viewer imports it a step at a time and shows no note, and keeps
// the importer, with the EPUB open, from one chapter to the next
// (ShelfImporter::ImportNext()). Without PSRAM it frees its pages' memory as
// for any import, and keeps the page after, which the panel wrote ahead into
// its spare plane. A press during the import:
//   - with PSRAM, pauses it, and the finder reads the bundle through the file
//     that the importer has opened for update. Nothing reads the bundle while
//     the importer commits a chapter (ImportAheadHolds());
//   - without PSRAM, pauses it for Down onto the page after, where the panel
//     wrote that page ahead and it has no picture, and abandons it otherwise.
//     After that Down, the viewer frees the importer once the chapter is
//     imported, so that it can lay out the pages around the page shown;
//   - continues it at the press, as an import at the press, where the press
//     needs the chapter being imported: Down from the chapter's last page, or
//     Right.
// Another book and sleep abandon it. The viewer continues a paused import at
// the next rest, and begins an abandoned one again from its start. A failure
// ahead shows nothing, and the viewer imports that chapter when the reader
// reaches it. The chooser does not choose a chapter that the viewer could not
// import since the book was opened, and where the reason holds for every
// chapter, or too many chapters failed, it chooses nothing more in the book.
//
// Where the importer could not import all of a chapter, a note reports this and
// why, as the chapter's record in the bundle states (epub/import_reason.h).
// The note is a page of the viewer's own words, drawn as the menu is. A refused
// chapter, of which the importer could import nothing, is that note and nothing
// else. A chapter that was cut short has the note as the page after its last
// page. Paging reaches a note and moves past it as it does any other page: the
// page after it is the first page of the next chapter, and the page before the
// note after a chapter that was cut short is that chapter's last page. The
// viewer saves no place on a note: the saved place stays that of the page
// before it.
//
// Up shows the page that was shown before, as it was shown. The viewer keeps
// the last kPagesRemembered pages of the open book that it has shown, each
// once: where each began and ended, and whether the finder filled it down from
// its first line or up from its last. The page before the one shown is the kept
// page that ended where the page shown begins, and the finder lays it out again
// the same way, which produces the same lines. From a chapter's start, it is
// the page that ended the previous chapter, where that chapter is whole. A page
// that the finder filled upward anew could hold a line or two more at its top,
// where the page that the viewer showed on the way forward ended early to keep
// lines together. Opening another book, or choosing another size, typeface or
// alignment, empties the history. Where the history has no such page, the
// finder fills the page before upward, as it does a page that was never shown.
//
// reader::PageFinder (reader/page_finder.h) finds and lays out a page, and also
// finds the notes. It fills the page down from the line after the page shown,
// uses the page shown before it as it was, fills the page up to the line before
// it, or, where the size or the face has changed, finds the page about the
// place where the page shown began. reader::PageDrawer (reader/page_drawer.h)
// draws the page: it reads the blocks of the page's lines again from the
// chapter, and places their glyphs, drop caps, markers, rules, lines under text
// and pictures. The page's text is as far in from each edge of the panel as the
// margin that the viewer is given. The viewer reads the book's own language
// from its bundle when it opens the book, and passes it to the finder, which
// lays out the chapters in it.
//
// The viewer reads the fonts image through a core::ByteMap, as a device has it.
//
// The viewer makes each picture that the drawer placed on the page, at the size
// that the page shows it, from the book's EPUB, unless the picture cache has
// it. It writes the picture's rows into the page's bands as it makes them
// (reader/page_pictures.h). The viewer logs a line about what happened to each
// picture, and one about what it did not draw on the page for lack of room.
//
// Nothing here waits. Tick() works for about kSliceUs and returns: the viewer
// opens a book and a chapter, chooses a page, reads its blocks and writes the
// panel a piece at a time, and the buttons keep working around it.
//
// While nothing else is requested, and the panel is refreshing or showing the
// page, the finder lays out the page after it ahead, in turns of kAheadSliceUs,
// so that the layout happens while the page shown is being read. The finder
// lays out the page as it would after the press, faces included. When a page
// begins with more than kKeptFaces faces held, the finder releases them first,
// so laying the page out ahead waits until the panel has released the page
// shown. Once the panel has released that page, and the page after is laid out,
// the viewer draws that page ahead too, in the same turns, into the list that
// the page shown no longer needs. It places the page's glyphs
// (reader/page_drawer.h) and makes its pictures. Where the next page turned
// would be shown with a fast refresh, the panel also writes the page before
// showing it (GlyphPanel::Prepare()). Down then only has to start the refresh,
// or to continue from where the work on the page after stopped. Any other
// request discards what was laid out or drawn ahead, and so does anything that
// changes how pages are laid out: the viewer draws into the list again, and the
// panel writes the page that the viewer then shows as it writes any other.
//
// Once the viewer has drawn and written the page after ahead, or where it will
// not do so, it counts the pages of the chapter shown, for the line below a
// page, where it has not counted them since the chapter was shown or the way
// pages are laid out changed (PageCount). It borrows the finder's pager, which
// lays the chapter out page by page from its first line, as Down shows the
// pages, a turn at a time. The count releases no face, so it holds every face
// that the chapter uses, and the viewer gives it up where the image cannot
// hold them all, since it would lay some text out in another face than Down
// does. A press abandons the page being counted, and the count goes on from
// that page at the next turn with nothing else to do. Once the count is done,
// where the page shown has no number because the viewer drew it before the
// count was done, the viewer lays that page out again as it was laid out,
// draws it with its number, and shows it as a page turned, with a fast
// refresh. Where the card fails a read meanwhile, or the finder cannot lay the
// page out again, the page shown stays, without its number. The viewer then
// draws the page after ahead again, with its number. Then the finder lays out
// ahead the page before the one shown, in the same turns: the page as it was
// shown, where the viewer has it, and otherwise the page filled up to the top
// of the page shown. Up then uses that page as Down uses the page after: the
// viewer only draws and writes it. The finder lays it out only in the chapter
// of the page shown, and only while no more than kKeptFaces faces are held, so
// that it releases no face that the page after was drawn in. The viewer does
// not lay out the page before ahead while drawing ahead is off (DrawAhead()).
// A tour requests its next page only once there is nothing more to do ahead,
// as a person reading turns a page once it is read.
//
// Every press counts. The viewer handles presses in the order they arrive, and
// keeps up to kMostWaiting of them while it cannot handle them yet. It drops a
// press that arrives while that many wait, and logs a line. While a page is
// pending, the viewer handles a press as soon as it can:
//   - a press the same way as the one that requested the page (Down after
//     Down) waits until the page is laid out, and the viewer then skips the
//     page without drawing or showing it;
//   - a press the other way (Up after Down, Left after Right) abandons the
//     pending page. If the viewer skipped pages on the way to it, it lays
//     out the last of them again, as it laid it out before, and shows it.
//     Otherwise the page shown stays, and the viewer leaves the panel alone;
//   - a press for a chapter waits until the pending page is laid out, and
//     the viewer handles it from that page;
//   - the menu waits for the page, and opens once the page is on the panel.
// So Down, Down and Up while a refresh is under way show the page after the one
// shown, and Down and Up show nothing new. The viewer keeps the goal of the
// pending page, and of each page it skipped since the page shown, up to
// kMostLegs of them; a press that would skip more waits until the pending page
// is shown. The viewer lets a refresh that has begun finish, but skips its
// grays. While a book's first page is pending, there is no page of the book to
// return to, so the viewer handles a press from that page once it is drawn.
// While the menu is open, the menu handles each press, in order, once the panel
// is at rest, and the viewer then draws and shows the menu once. For each page
// shown, the viewer logs where the page is and how long making it took, and, on
// another line, how long the panel took to show it.
//
// The panel can fail after the viewer has started (core::Display::Failed()):
// its controller rejects a write, or never finishes a refresh. The panel then
// stops its controller, and the viewer waits for a press. The press starts the
// panel again (GlyphPanel::StartAgain()) and shows the page again with a full
// refresh, as closing the menu does: the page that was on its way to the panel
// or on it, laid out again where the menu had changed how pages are laid out,
// or the book chosen in the menu. The viewer closes the menu, and drops the
// presses that waited and what it laid out or drew ahead. A press that waited
// while the panel was failing counts as that press, so the viewer starts the
// panel again at once. If the panel does not start, the next press tries
// again. An import under way continues meanwhile, and Power puts the device to
// sleep as at any other time. Each attempt keeps the panel busy for at most as
// long as the panel waits for a refresh before it fails, so the viewer tries
// again only when a press asks it to.
//
// At Start(), the viewer allocates from the heap the memory for the glyphs of a
// page, the bands, the bytes of the page's own pictures, the finder's line
// breaker, paragraph setter, pager's records and lines of the page found, and
// the drawer's painter: about 92 KB for the X4's panel. It allocates what a
// page's pictures need the first time a page needs it, and keeps it: about 4.5
// KB to show a picture that the cache has, and about 106 KB more to make one
// (reader/page_pictures.h).
class BookViewer final : public Screen, private BookMenu::Owner {
 public:
  static constexpr std::string_view kFolder = BookShelf::kFolder;
  // The folder where the viewer saves the books' places, a file for each book,
  // named after its bundle. Its name begins with a dot, so the shelf skips it
  // when it lists the books.
  static constexpr std::string_view kPlaces = BookShelf::kPlaces;
  // Where the viewer keeps the pictures that it has made for the books' pages:
  // the same cache as the drawing viewer's.
  static constexpr std::string_view kPictureCache = kPictureCacheFolder;

  enum class State : std::uint8_t {
    kNotStarted,
    kReady,
    kFailed,  // The fonts image is not valid, the panel did not start, or there was no memory.
    kAsleep,
  };

  // Which note a page is, if it is a note, and so what the note states.
  enum class Note : std::uint8_t {
    kNone,             // A page of the chapter's text.
    kRefused,          // The importer could import none of the chapter.
    kCutShort,         // The importer could not import the rest of the chapter, after the page before.
    kNotImported,      // The chapter is not imported, and the viewer could not import it now.
    kBookNotImported,  // The book has no bundle that the viewer can use, and it could not make one now.
    kBookNotOpened,    // The viewer cannot open the book, or show its page (NotOpened holds the reason).
    kNoBooks,          // The folder has no books.
    kListFailed,       // The shelf could not read the books folder.
    kNoCard,           // There is no memory card that storage could start.
  };

  // Why the viewer cannot open a book, or show the page where the book was,
  // other than for lack of a bundle (NotImported).
  enum class NotOpened : std::uint8_t {
    kNotABook,       // Its file, named as an EPUB, is not a ZIP file.
    kNameTooLong,    // Its file's name makes a path longer than the card's file system accepts.
    kUnreadable,     // The viewer could not read its file, or open its bundle.
    kNotPrepared,    // The importer made its bundle, and the viewer still cannot open it.
    kNothingToShow,  // No chapter of it has anything to show.
    kPageNotSet,     // The finder could not lay out again the page where the book was.
    kPageNotRead,    // The card failed to read the page where the book was, which the finder was laying out again.
  };

  // Why the viewer could not import a chapter, or a book's bundle, now.
  using NotImported = ShelfImporter::NotImported;

  // What a bundle that the viewer makes records as its maker.
  static constexpr std::string_view kMadeBy = "book viewer";

  // The widest margin around the text, on a panel whose page is `width` by
  // `height`: a quarter of its narrower side, 120 pixels on an X4. The viewer
  // limits a wider margin to this.
  static constexpr std::uint16_t MostMargin(std::uint16_t width, std::uint16_t height) noexcept {
    return static_cast<std::uint16_t>((width < height ? width : height) / 4);
  }
  // The size in which the viewer first lays out text, in pixels: the nearest
  // size that the image has.
  static constexpr std::uint16_t kFirstSize = 30;
  // The most books of the folder that the shelf lists.
  static constexpr std::size_t kMostBooks = BookShelf::kMostBooks;
  // The most lines a page holds: the pager cuts a page short at this many.
  static constexpr std::size_t kMostLines = PageFinder::kMostLines;
  // When a page begins with more faces than this held, the finder releases them
  // all.
  static constexpr std::size_t kKeptFaces = PageFinder::kKeptFaces;
  // Bytes for a page's own pictures (PageMemory::kLetterBytes).
  static constexpr std::size_t kLetterBytes = PageMemory::kLetterBytes;
  // How long Tick() works before it returns.
  static constexpr std::uint64_t kSliceUs = 20'000;
  // How long a turn of laying out the page after the one shown ahead works: a
  // press waits behind it for no longer than this and one step of the pager.
  static constexpr std::uint64_t kAheadSliceUs = 5'000;
  // How long the viewer shows a page before it saves the page's place: it does
  // not save each of the pages turned one after another, only the page where
  // the turning stops.
  static constexpr std::uint64_t kSaveAfterUs = 500'000;
  // How long after the last press or touch the application puts the device
  // to sleep by itself (SleepAfterUs()), unless SleepAfter() says otherwise.
  static constexpr std::uint64_t kSleepAfterUs = 600'000'000;
  // How long the importer imports a chapter before the viewer shows a note that
  // it is doing so.
  static constexpr std::uint64_t kImportNoteAfterUs = 1'000'000;
  // How far the viewer imports ahead while the reader reads the page shown.
  using ImportReach = ImportAheadChooser::Reach;
  static constexpr ImportReach kImportAheadReach = ImportReach::kRestOfBook;
  // How long the viewer waits after a press, and after a page is shown, before
  // it imports ahead, so that a reader who turns pages quickly sets off no
  // import that the next press would abandon. A tour waits for nothing: it
  // presses nothing until the import is over.
  static constexpr std::uint64_t kImportAheadAfterUs = 2'000'000;
  // On a tour: how many pages the viewer turns forward in each book, and then
  // back.
  static constexpr std::size_t kTourForward = 6;
  static constexpr std::size_t kTourBack = 2;
  // How many of the pages shown the viewer keeps, so that Up shows the page
  // before as it was shown.
  static constexpr std::size_t kPagesRemembered = PageHistory::kCapacity;
  // The most presses that wait to be taken.
  static constexpr std::size_t kMostWaiting = 16;
  // The most pages that the route from the page shown holds: the pending page
  // and the pages skipped before it.
  static constexpr std::size_t kMostLegs = 16;
  // How many entries after a heading of the contents that leads to no page the
  // viewer looks at, for one under it that does.
  static constexpr std::size_t kMostUnderHeading = 16;

  using Placed = GlyphPanel::Placed;

  // `desk` holds the panel and the fonts that the viewer draws with
  // (reader/desk.h). The viewer starts it in Start(). The desk, shelf,
  // settings keeper and default language must outlast the viewer. The viewer
  // uses `defaultLanguage` for a book that names none. `margin` is the space
  // around the page's text, in pixels, on every side, which Start() limits to
  // MostMargin(). `budget` is the memory budget that the importer imports a
  // chapter with: the device's (epub/memory_budget.h).
  BookViewer(Desk& desk, BookShelf& shelf, SettingsKeeper& keeper, core::Clock& clock, core::Storage& storage,
             core::TraceStream& stream, std::string_view defaultLanguage, std::uint16_t margin,
             const epub::MemoryBudget& budget = epub::kBudgetWithoutPsram);
  ~BookViewer() override;
  BookViewer(const BookViewer&) = delete;
  BookViewer& operator=(const BookViewer&) = delete;

  // Makes the viewer move through the books by itself, to time it on a device
  // with nobody at the buttons: in each book, kTourForward pages forward from
  // its start and then kTourBack back. The viewer times each page from when the
  // tour requested it, as it times a page that a button requests from the
  // press. It logs a line when the tour is done, and the buttons then work as
  // usual. Call before Start().
  void Tour() noexcept { tour_ = true; }
  // How the viewer justifies lines to begin with (layout::Justification),
  // whatever the settings keep; without this, as the settings keep, or
  // ragged where they keep none. The settings go on keeping their own
  // alignment until the reader chooses one in the menu. Call before
  // Start().
  void Justify(layout::Justification justification) noexcept {
    choices_.justification = justification;
    keeper_.GiveJustification();
  }
  layout::Justification Justification() const noexcept { return choices_.justification; }
  // What the screen shows while the device sleeps.
  SleepScreen SleepScreenChosen() const noexcept { return keeper_.SleepScreenChosen(); }
  bool TourDone() const noexcept { return tourDone_; }
  // Makes the viewer free its pages' memory for every chapter or book that
  // it imports, and all the memory it can where the importer does not fit
  // even so, after it shows its note. The application calls it on a device
  // without PSRAM, where the importer does not fit beside all the viewer's
  // memory; tests call it on a computer. Without it, the viewer allocates
  // the importer beside its own memory, and frees its memory only if that
  // allocation fails. Call it before Start().
  void GiveUpMemoryToImport() noexcept { memory_.GiveUpToImport(); }
  // Whether the viewer draws and writes the page after the one shown ahead: it
  // does unless this turns it off. Call before Start(). This is for tests that
  // inspect the list (Glyphs(), Lines()) as the page shown has it, which
  // drawing ahead fills with the page after.
  void DrawAhead(bool on) noexcept { drawAhead_ = on; }
  // How far the viewer imports ahead while the page shown is read: as far as
  // kImportAheadReach unless this says otherwise. Call before Start(). This is
  // for tests, most of which count what an import at the press does, which an
  // import ahead would have done already.
  void ImportAhead(ImportReach reach) noexcept { aheadChooser_.SetReach(reach); }
  // Whether the viewer draws a line above each page of a book, with the
  // book's title, and a line below it, with the chapter's title and the
  // battery's level: it does unless this turns them off. Call before
  // Start(). This is for tests that place a page's text from the margin.
  void PageLines(bool on) noexcept { pageLines_ = on; }
  // The battery's level that the line below each page shows; none without
  // this, or while the level has no percentage. `level` must outlive the
  // viewer.
  void ShowBattery(const BatteryLevel* level) noexcept { battery_ = level; }
  // The front light that the menu's Light sets (core/light.h); none without
  // this, and the menu then has no Light. `light` must outlive the viewer.
  // Call before Start().
  void UseLight(core::Light* light) noexcept {
    light_ = light;
    menu_.UseLight(light);
  }
  // The vibration motor's buzz that the menu's Vibration turns on and off
  // (core/haptics.h); none without this, and the menu then has no Vibration.
  // `haptics` must outlive the viewer. Call before Start().
  void UseHaptics(core::Haptics* haptics) noexcept {
    haptics_ = haptics;
    menu_.UseHaptics(haptics);
  }
  // Whether the device has a row of four buttons below the page, which the menu
  // then labels; it does not unless this says so. Call before Start().
  void UseButtonRow(bool has) noexcept { menu_.UseButtonRow(has); }
  bool ButtonRow() const noexcept { return menu_.ButtonRow(); }
  // How long after the last press or touch the application puts the device
  // to sleep by itself, in microseconds: kSleepAfterUs without this, and 0
  // for never. Call before Start().
  void SleepAfter(std::uint64_t us) noexcept { sleepAfterUs_ = us; }
  // How far the line above a book's page and the line below it each take
  // from the page's text (MenuDrawer::PageLineRoom()); 0 where the page has
  // no such lines.
  std::uint16_t LineRoom() const noexcept { return lineRoom_; }

  void Start() noexcept override;
  void OnInput(const core::InputEvent& event) noexcept override;
  void Tick() noexcept override;
  void Sleep() noexcept override;
  bool Resting() const noexcept override { return state_ == State::kAsleep || state_ == State::kFailed; }
  bool WorkWaiting() const noexcept override;
  // Idle while a page, a note or the menu is on the panel and at rest, with
  // nothing waiting, nothing to find or draw ahead, and the place and the
  // settings saved: a restart then loses no page turned. Always idle once
  // the viewer has failed, since it can do nothing more.
  bool Idle() const noexcept override;
  // The device may sleep lightly while the viewer waits for a press
  // (docs/power.md, Light sleep while reading).
  bool WantsLightSleep() const noexcept override { return true; }
  // Never on a tour, which shows its pages with nobody at the buttons, until
  // the tour is done.
  std::uint64_t SleepAfterUs() const noexcept override { return tour_ && !tourDone_ ? 0 : sleepAfterUs_; }

  State CurrentState() const noexcept { return state_; }
  // The names of the books, in the order the viewer lists them, and which book
  // is open.
  const std::vector<std::string>& Books() const noexcept { return shelf_.Names(); }
  std::size_t Book() const noexcept { return shelf_.Book(); }
  // Whether a page of the book is shown or pending; and then its chapter, the
  // place of its first line, and the place of the line after its last.
  bool HasPage() const noexcept { return hasPage_; }
  std::size_t Chapter() const noexcept { return chapter_; }
  layout::ChapterPlace First() const noexcept { return page_.first; }
  layout::ChapterPlace Next() const noexcept { return page_.next; }
  // Whether that page is a note, and the title and text of the last note
  // drawn.
  Note PageNote() const noexcept { return note_; }
  const std::string& NoteTitle() const noexcept { return noteTitle_; }
  const std::string& NoteText() const noexcept { return noteText_; }
  // Whether the viewer is importing a chapter or a book's bundle; how many
  // chapters it has imported, how many bundles it has made, and how many times
  // it freed the memory of the pages for an import; the title of the note that
  // it shows while it imports; and why the last import that failed did not
  // succeed.
  bool Importing() const noexcept { return phase_ == Phase::kImporting; }
  std::size_t ChaptersImported() const noexcept { return importer_.ChaptersImported(); }
  std::size_t BooksMade() const noexcept { return importer_.BooksMade(); }
  std::size_t MemoryGivenUp() const noexcept { return memory_.MemoryGivenUp(); }
  std::size_t PagesGivenUp() const noexcept { return memory_.PagesGivenUp(); }
  const std::string& ImportTitle() const noexcept { return importTitle_; }
  NotImported WhyNotImported() const noexcept { return importer_.Why(); }
  // Whether the viewer is importing ahead, with the importer allocated; how
  // many chapters it imported ahead; and how many imports ahead a press or
  // sleep abandoned.
  bool ImportingAhead() const noexcept {
    return ImportingChapterAhead() || aheadImport_ == AheadImport::kBetweenChapters;
  }
  std::size_t ChaptersImportedAhead() const noexcept { return importedAhead_; }
  std::size_t ImportsAheadAbandoned() const noexcept { return aheadAbandoned_; }
  // Whether the viewer is counting the pages of the chapter shown now, for
  // the line below a page.
  bool Counting() const noexcept {
    Goal before;
    return NextAheadWork(before) == AheadWork::kCount;
  }
  // Why the last book that the viewer could not open failed to open.
  NotOpened WhyNotOpened() const noexcept { return whyNotOpened_; }
  // How many pages the panel has fully shown, and how many places the shelf has
  // saved.
  std::size_t Shown() const noexcept { return shown_; }
  std::size_t PlacesSaved() const noexcept { return shelf_.PlacesSaved(); }
  // The size in which text is laid out, and whether in the serif or the sans.
  std::uint16_t Size() const noexcept { return setting_.Size(); }
  draw::FaceRole Role() const noexcept { return choices_.kind; }
  // Whether the page last shown had its gray pass.
  bool GrayShown() const noexcept { return panel_.GrayShown(); }
  // The page last drawn, or being drawn: its lines, until the viewer begins to
  // draw another page, its glyphs, and its size.
  std::span<const layout::ChapterLine> Lines() const noexcept { return finder_.Lines(); }
  std::span<const Placed> Glyphs() const noexcept { return panel_.Glyphs(); }
  std::uint16_t PageWidth() const noexcept { return panel_.PageWidth(); }
  std::uint16_t PageHeight() const noexcept { return panel_.PageHeight(); }
  // The space around the page's text: as given, and, once the viewer has
  // started, as limited.
  std::uint16_t Margin() const noexcept { return margin_; }
  // The face setting, for its counts.
  const layout::FaceSetting& Setting() const noexcept { return setting_; }
  // Whether the menu is open; and if it is, of the list or the page of controls
  // that it shows: its title, how many items or rows it has, each one's text,
  // and which is marked.
  // The shell calls LeaveForLibrary after a turn. Once it succeeds, only
  // the library draws until the shell returns the desk with Resume().
  bool LeaveForLibrary() noexcept;
  void Resume(std::optional<std::size_t> chosen, const core::InputEvent& event) noexcept;
  bool Touched() const noexcept { return menu_.Touched(); }
  std::optional<core::InputEvent> NextInput() noexcept;

  bool MenuOpen() const noexcept { return menu_.IsOpen(); }
  const Menu& TheMenu() const noexcept { return menu_.TheMenu(); }
  std::string ShownMenuTitle() const { return menu_.ShownTitle(); }
  std::size_t ShownMenuCount() const { return menu_.ShownCount(); }
  std::string ShownMenuLabel(std::size_t index) const { return menu_.ShownLabel(index); }
  MenuText ShownMenuText(std::size_t index) const { return menu_.ShownText(index); }
  std::size_t ShownMenuMark() const noexcept { return menu_.ShownMark(); }
  // Where the menu last drawn has its parts, and where its page of controls
  // last drawn has its rows.
  const MenuDrawer::Spots& ShownMenuSpots() const noexcept { return menu_.Spots(); }
  const RowSpots& ShownPageSpots() const noexcept { return menu_.PageSpots(); }
  // Whether the menu shows the Text page, or the light's page; and the light's
  // position while it shows the light's.
  bool TextOpen() const noexcept { return menu_.TextOpen(); }
  bool LightOpen() const noexcept { return menu_.LightOpen(); }
  std::uint8_t LightShown() const noexcept { return menu_.LightAt(); }

 private:
  enum class Phase : std::uint8_t {
    kIdle,
    kListing,      // The shelf is listing the books at startup or after a retry.
    kOpeningBook,  // The viewer is opening the bundle.
    kSeeking,      // The finder is finding and opening a chapter.
    kPaging,       // The pager is choosing the page.
    kDrawing,      // The drawer is reading the page's blocks again and placing its glyphs.
    kPicturing,    // The viewer is making the page's pictures that the cache does not have.
    kShowing,      // The panel is showing the page.
    kMenu,         // The menu is on the panel, or on its way to it.
    kImporting,    // The importer is importing the chapter that the finder looked for (Import records how far).
    kSleepScreen,  // The viewer shows what the screen shows while the device sleeps (SleepStage records how far).
  };

  // How far showing the screen for sleep has progressed.
  enum class SleepStage : std::uint8_t {
    kDrawingCover,  // The sleep drawer finds the cover and makes it.
    kShowing,       // The panel is showing the screen.
    kSleeping,      // The screen is shown: the panel goes to sleep.
  };

  // How far importing a chapter, or making a book's bundle, has progressed.
  enum class Import : std::uint8_t {
    kImporting,  // The shelf importer imports the chapter, or makes the bundle.
    kRoom,       // The viewer shows the note, then frees its memory for the importer.
    kReopening,  // The viewer opens the book again.
  };

  // How far importing ahead has progressed.
  enum class AheadImport : std::uint8_t {
    kNone,
    kChecking,         // The viewer looks for the first chapter to import.
    kImporting,        // The importer works on a chapter.
    kPaused,           // A press paused the current chapter's import.
    kBetweenChapters,  // The viewer looks for another chapter with the EPUB still open.
    kReopening,        // The shelf reopens the bundle after a failed commit.
    kReseating,        // The finder reopens the chapter it closed to free memory.
  };

  // A press can show the page in the panel's spare plane only once.
  enum class KeptPage : std::uint8_t { kNone, kReady, kShown };

  // What a press needs from the background import before navigation can proceed.
  enum class AheadPress : std::uint8_t { kPass, kWait, kCancelSearch, kPause, kShowKept, kContinue, kRelease };

  // What was requested, which the viewer does when it can.
  enum class Asked : std::uint8_t {
    kNothing,
    kNextPage,
    kPreviousPage,
    kNextChapter,
    kPreviousChapter,
    kMenu,    // Open the menu.
    kBook,    // Open the book bookAsked_.
    kEntry,   // Show the page where the entry chosen in the contents begins (entryChapter_ and entryId_).
    kAgain,   // Lay out the page shown before the menu again, about its place, with what was chosen.
    kReturn,  // Show the page shown before the menu again.
  };

  // How far the viewer has drawn the page after the one shown ahead.
  enum class DrawnAhead : std::uint8_t {
    kNone,       // Not begun.
    kDrawing,    // The drawer is placing its glyphs.
    kPicturing,  // The viewer is making its pictures.
    kDrawn,      // Drawn, and waiting for the panel to be at rest, so that the panel can write it ahead.
    kWriting,    // The panel is writing it ahead of showing it.
    kDone,       // The viewer has done all the work on it that it does ahead.
  };

  using Goal = PageFinder::Goal;
  using Entry = PageFinder::Entry;

  // The last leg leads to the pending page. The earlier ones lead to the
  // pages skipped since the panel last showed a page.
  struct Leg {
    Goal goal;
    Asked asked = Asked::kNothing;
    bool asShown = false;
  };

  class Route {
   public:
    void Clear() noexcept { count_ = 0; }
    bool Full() const noexcept { return count_ == legs_.size(); }
    // TakeAsked checks for room before it consumes the press.
    void Add(const Leg& leg) noexcept { legs_[count_++] = leg; }
    void Start(const Leg& leg) noexcept {
      Clear();
      Add(leg);
    }
    bool Reverses(Asked asked) const noexcept;
    // Return to the last page skipped, if any. Otherwise the viewer decides
    // whether to keep the page on the panel or draw it again.
    const Leg* Back() noexcept;

   private:
    std::array<Leg, kMostLegs> legs_{};
    std::size_t count_ = 0;
  };

  // Read at most this many entries per turn, including hidden files and folders.
  static constexpr std::size_t kListEntries = 16;
  void ListBooks(std::uint64_t until) noexcept;
  // Open the saved book in a completed, nonempty listing, or the first book.
  void OpenKeptBook() noexcept;
  void OpenBook(std::size_t index) noexcept;
  // The bundle is open, or failed to open.
  void BookOpened() noexcept;
  // Keeps the place of the page just shown, to save it kSaveAfterUs later.
  void KeepPlace() noexcept;
  // Saves where the book was left and the settings, and begins showing the
  // screen that the reader chose for sleep (SleepScreenChosen()), once the
  // panel is at rest. For the band, where the list does not hold the page
  // shown, it first draws that page again.
  void BeginSleep() noexcept;
  // A step of showing that screen, until `until`.
  void SleepStep(std::uint64_t until) noexcept;
  // What the sleep drawer draws from and with.
  SleepDrawer::Page SleepPage() noexcept;
  // Draws the plain page and shows it.
  void ShowPlainSleep() noexcept;
  // Places the band over the page in the list, which is the page shown, and
  // shows it.
  void ShowBand() noexcept;
  // Shows the screen that the sleep drawer drew, which is `screen`, and logs
  // it: the band by a fast refresh where the panel can, and the others anew.
  void ShowSleepScreen(SleepScreen screen) noexcept;
  // Puts the panel to sleep, and the viewer once the panel sleeps.
  void GoToSleep() noexcept;
  // Saves where the open book was left and the settings, each if it
  // changed since it was last saved.
  void SaveWhereLeft() noexcept;
  // The size, the typeface, the alignment and the book in force, for the
  // settings to keep; and has the keeper save them, unless the viewer is on a
  // tour or has no book listed.
  ReaderSettings Settings() const;
  void SaveSettings() noexcept;
  // Has the keeper read the settings, and applies their typeface, their
  // light, and their alignment, unless Justify() chose one. Returns them, or
  // nothing where none are saved, the card could not be read, or on a tour.
  std::optional<ReaderSettings> ReadSettings() noexcept;
  // Passes the reading choices to the face setting, in their typeface or,
  // where the image has no face for it, the other, and at the size whose
  // position `kept` holds, if it holds one. Returns false if the image has
  // no face to lay out text in.
  bool ChooseKept(const std::optional<ReaderSettings>& kept) noexcept;
  // On retry, return whether the viewer recovered settings it could not
  // read at startup and should open the book they name.
  bool RetrySettings() noexcept;
  // Passes the reading choices to the face setting, with the page's text as
  // high as the lines above and below it leave room for. Returns false if
  // the image has no face to lay out text in.
  bool Choose() noexcept;
  // What a press of `action` requests on a page: nothing for Back.
  static Asked AskedOf(Action action) noexcept;
  // The id that a page requested by `asked` is at in its chapter: the chosen
  // entry's, or none.
  std::string_view IdOf(Asked asked) const noexcept;
  // Moves the oldest press that waits into `asked_`, if no request is pending
  // and the menu is not open.
  void TakeWaiting() noexcept;
  // A press, or a touch and where it landed, until the viewer can handle it.
  using Waiting = BookPress;
  // Adds a press to those that wait, and handles it if nothing is pending.
  void AddWaiting(const Waiting& waiting) noexcept;
  // Takes an event of a finger that landed on the top edge of a page while
  // the menu was closed: it waits until the finger swipes down, which opens
  // the menu, or lifts, which makes it a touch where it landed. Returns true
  // if the event belonged to that finger.
  bool TakeEdgeFinger(const core::InputEvent& event) noexcept;
  // Removes the oldest press that waits, and returns it.
  Waiting PopWaiting() noexcept;
  // Passes every press that waits to the menu, in order, and shows the menu
  // once after them, unless one of them closed it.
  void TakeMenuPresses() noexcept;
  // Does what a button requested, if the viewer can do it from the page that is
  // shown or pending. Returns true if the finder is now looking for a page.
  bool TakeAsked() noexcept;
  // Begins the requested page, abandoning any drawing or writing of the
  // pending page. Uses work done ahead where it matches the request.
  void BeginPage(const Leg& leg, DrawnAhead drawn) noexcept;
  // Clears the times of the page that is shown or pending, and what the finder
  // and the viewer did on it ahead, for a page that the viewer begins or shows
  // again.
  void BeginTimes() noexcept;
  // Whether the pending page was requested from a page of the book that is on
  // the panel, so that the viewer can abandon it for that page.
  bool FromShown() const noexcept;
  // Handles a press made while a page is pending, now if it can. Returns true
  // if it did, and the turn is over.
  bool TakeOver() noexcept;
  // BackToShown() abandons what was pending, and keeps the page on the panel.
  // ShowShownAgain() draws and shows the current page again, for when the panel
  // shows the note that a chapter or a book is being prepared, or the menu, in
  // its place. ShownAgain() returns the goal that lays that page out: from its
  // first line, or, where the menu has changed how pages are laid out since,
  // about the place where it began.
  void BackToShown() noexcept;
  void ShowShownAgain() noexcept;
  Goal ShownAgain() const noexcept;
  // Remember a page only once the panel shows it. Notes have no page range.
  void RememberShown() noexcept;
  // Sets the goal for the page before the one shown: as it was shown, where the
  // kept pages have it, and returns true; otherwise filled up, or the chapter
  // before at its end, and returns false.
  bool PreviousGoal(Goal& goal) const noexcept;
  // The work that the viewer does ahead of a press, for the page shown, in the
  // order in which it does it: laying out the page after, drawing it, counting
  // the chapter's pages, and laying out the page before. Each kind waits
  // until the kinds before it are done or not wanted, and importing a chapter
  // ahead waits until all of them are (ImportAheadWanted()). NextAheadWork()
  // returns the kind that is next, with the page before's goal in `before`
  // for kLayOutBefore, and is the only place that puts them in that order.
  enum class AheadWork : std::uint8_t { kNone, kLayOutAfter, kDrawAfter, kCount, kLayOutBefore };
  AheadWork NextAheadWork(Goal& before) const noexcept;
  // Whether the finder should lay out the page after the one shown ahead now.
  bool AheadWanted() const noexcept;
  // Whether the finder should lay out the page before the one shown ahead,
  // and that page's goal; whatever the work before it, which NextAheadWork()
  // puts first.
  bool BeforeWanted(Goal& goal) const noexcept;
  // CountWanted() returns whether the viewer should count the pages of the
  // chapter shown, whatever the work before it, which NextAheadWork() puts
  // first; and CountStep() counts them for a turn, until `until`.
  bool CountWanted() const noexcept;
  void CountStep(std::uint64_t until) noexcept;
  // Lays out the page shown again as it was laid out, to draw and show it with
  // its number, once the count is done.
  void NumberShown() noexcept;
  // Keeps the page shown, without its number, where the viewer could not lay
  // it out again to number it.
  void NotNumbered(std::string_view why) noexcept;
  // DrawAheadWanted() returns whether the viewer should draw the page after
  // ahead and has not finished it. DrawAheadReady() returns whether a turn of
  // that work can run now, without waiting for the panel. DrawAheadStep() does
  // a turn of it, until `until`. TakeDrawnAhead() uses the page drawn ahead,
  // as far as `drawn` had progressed, as the requested page.
  bool DrawAheadWanted() const noexcept;
  bool DrawAheadReady() const noexcept;
  void DrawAheadStep(std::uint64_t until) noexcept;
  void TakeDrawnAhead(DrawnAhead drawn) noexcept;
  // Go() has the finder look for the page of `goal`, at `id` in its chapter
  // where there is one. Looked() acts on the result of one of the finder's
  // steps.
  void Go(const Goal& goal, std::string_view id = {}) noexcept;
  void Looked(PageFinder::Found found) noexcept;
  // The finder has found the page: begins drawing it.
  void PageFound() noexcept;
  // There is nothing new to show.
  void Stay() noexcept;
  // The card failed to read the book during the search. The viewer searches
  // for the same page once more. If the card fails again, the viewer keeps the
  // page that is on the panel. Where the panel shows no page to keep (the book
  // is being opened, or the panel shows the menu or a note in place of the
  // page), the viewer shows a note that it could not read the card.
  void CardFailed() noexcept;
  // Shows the note that the viewer cannot open the book, or show its page, for
  // the reason `plain`, which the note states; the log states `why`.
  void NotOpenedNote(NotOpened plain, std::string_view why) noexcept;
  // Shows and logs why the shelf lists no books. Closing the menu retries
  // the listing for an empty folder, a missing card or a read error.
  void ShowNoBooks(core::StorageStatus listed) noexcept;
  // Starts storage again, which finds a card that someone has put in, or taken
  // out and put back, and changes nothing while the card that was there still
  // answers. On a device, finding no card takes an attempt to start one, and a
  // second attempt where the first fails within half a second, as it does for
  // an empty slot (docs/storage.md).
  void LookForCard() noexcept;
  // Shows the note `note` of the chapter that the finder looked for, whose
  // record is `record`, as its page.
  void ShowNote(Note note, const epub::BundleChapter& record) noexcept;
  // Draws the note `title` and `text` into the panel and shows it.
  void DrawAndShowNote() noexcept;

  // Importing the chapter that the finder looked for. BeginImport() begins it.
  // The viewer allocates the importer, frees the memory of the pages for it if
  // it cannot allocate the importer beside them, and allocates that memory
  // again afterward (below). ImportStep() does a step of the import, and
  // AfterStep() acts on what a step of the shelf importer came to.
  // ImportFailed() handles what the importer could not do. FinishImport()
  // frees the importer and opens the book again where the importer left it
  // closed. AfterImport() acts once the book is open again: the finder looks
  // for the page again, or the viewer handles an import that was canceled or
  // failed. GiveUpImport() cancels the import for a press or for sleep.
  // ShowImportNote() and ShowNotImported() show the notes that the viewer is
  // importing the chapter, and that it could not.
  void BeginImport() noexcept;
  // Making the bundle of the book being opened, which has no bundle that the
  // viewer can use. BeginMaking() begins it, and the shelf importer makes it,
  // a step at a time, as it imports a chapter. AfterMaking() acts once the
  // importer is freed: the viewer opens the book, or handles an attempt to
  // make the bundle that was canceled or failed. ShowBookNotImported() shows
  // the note that the viewer could not make the bundle.
  void BeginMaking() noexcept;
  void AfterMaking() noexcept;
  void ShowBookNotImported() noexcept;
  // TakeImporterBeside() allocates the importer beside the viewer's memory,
  // or, without PSRAM, beside the panel's memory once GivePagesUp() has
  // freed the pages' memory, and returns whether it succeeded. MakeRoom()
  // shows the note at once and moves to Import::kRoom. In that state,
  // RoomStep() waits until the panel has the note, then frees all the
  // viewer's memory (GiveUpMemory()) and allocates the importer.
  // TakeMemoryBack() allocates whatever memory the viewer freed again
  // afterward.
  bool TakeImporterBeside() noexcept;
  void MakeRoom() noexcept;
  void RoomStep() noexcept;
  void GivePagesUp() noexcept;
  void GiveUpMemory() noexcept;
  bool TakeMemoryBack() noexcept;
  void ImportStep() noexcept;
  void AfterStep(ShelfImporter::Result result) noexcept;
  void ImportFailed() noexcept;
  void FinishImport() noexcept;
  void AfterImport() noexcept;
  void GiveUpImport() noexcept;
  // Draws and shows the note that the viewer is preparing a chapter or a
  // book: after the import has taken a while, or at once, before the viewer
  // frees its memory.
  void ShowImportNote(bool atOnce) noexcept;
  void ShowNotImported() noexcept;

  // Importing ahead, while the reader reads the page shown. ImportAheadWanted()
  // returns whether a turn of that work should run now, `now` being the time
  // and `busy` whether the panel is busy, and ImportAheadStep() does a turn of
  // it, until `until`. ImportAheadHolds() returns whether the work must go on
  // before anything else reads the bundle: the importer is committing a
  // chapter, or the shelf is opening the bundle again. CheckAheadStep() reads
  // the records of the chapters that aheadChooser_ names until it chooses one
  // to import, and ImportAheadOf() begins importing it: with the importer kept
  // from the chapter before, or anew (BeginImportAhead()). AheadStep() does a
  // step of the shelf importer. PressDuringImport() decides what a press needs
  // without changing the import. TakeAskedAhead() applies that decision and
  // returns true if the turn is over. A press can pause the import, continue
  // it in the foreground (ContinueAheadAtPress()) or abandon it
  // (DropImportAhead()), and ShowKeptAhead() shows the page after on the panel
  // while the import waits. GoOnAtPress() turns the import ahead into an import
  // at the press, for that press or for a search that reaches the chapter
  // (BeginImport()). ImportAheadFailed() tells the chooser which chapter the
  // viewer could not import, and why. EndImportAhead() frees the importer once
  // the import is over or abandoned, and AfterImportAhead() has the finder open
  // the chapter shown again where it closed it (ReseatStep()).
  bool ImportAheadWanted(std::uint64_t now, bool busy) const noexcept;
  // A paused chapter can still become the chapter the reader requested.
  bool ImportingChapterAhead() const noexcept {
    return aheadImport_ == AheadImport::kImporting || aheadImport_ == AheadImport::kPaused;
  }
  bool ImportAheadHolds() const noexcept;
  void ImportAheadStep(std::uint64_t until) noexcept;
  void CheckAheadStep(std::uint64_t until) noexcept;
  void ImportAheadOf(std::size_t chapter) noexcept;
  void BeginImportAhead(std::size_t chapter) noexcept;
  void AheadStep() noexcept;
  AheadPress PressDuringImport() const noexcept;
  bool TakeAskedAhead() noexcept;
  void ShowKeptAhead() noexcept;
  void ContinueAheadAtPress() noexcept;
  void GoOnAtPress() noexcept;
  void ImportAheadFailed() noexcept;
  void DropImportAhead() noexcept;
  void EndImportAhead() noexcept;
  void AfterImportAhead() noexcept;
  void ReseatStep(std::uint64_t until) noexcept;
  void BeginDrawing() noexcept;
  // Begins finding the titles around the page that begins at `first` in the
  // chapter of the page found, unless the titles found, or being found, serve
  // that page.
  void BeginTitles(layout::ChapterPlace first) noexcept;
  // One step of drawing the page found, which begins at `first`: first of
  // finding its chapter's titles, then of the drawer, and then placing the
  // lines above and below the page. Returns true once all are done.
  bool DrawStep(layout::ChapterPlace first) noexcept;
  // Places the lines above and below the page that begins at `first`.
  void PlacePageLines(layout::ChapterPlace first) noexcept;
  // The viewer has made the page's pictures, or abandoned them: logs what
  // happened to each.
  void SayPictures() noexcept;
  // The drawer has placed the page's glyphs: the viewer makes its pictures, if
  // it has any, and then shows it.
  void Drawn() noexcept;
  void ShowDrawn() noexcept;
  void Finished() noexcept;
  // What a tour does once the viewer has done what the tour requested.
  void TourOn() noexcept;
  void SayFaces() noexcept;
  // The viewer cannot go on: it does nothing more, and rests.
  void Fail() noexcept;
  // The panel failed after the viewer started: the viewer abandons what was on
  // its way to the panel, closes the menu, drops the presses that waited, and
  // waits for a press, which StartPanelAgain() handles. An import continues.
  void PanelFailed() noexcept;
  // While the panel is down: puts the device to sleep where sleep was asked,
  // or starts the panel again where a press asked, and requests the page that
  // the press shows.
  void StartPanelAgain() noexcept;

  // The menu. OpenMenu() opens it from the page shown, and begins finding the
  // entries of the table of contents, which ContentsStep() continues until
  // `until`. ShowMenu() draws the menu as it is and passes it to the panel.
  // CloseMenu() closes it, and requests the page shown before it again, unless
  // the reader chose a book or an entry in it.
  void OpenMenu() noexcept;
  void ContentsStep(std::uint64_t until) noexcept;
  void ShowMenu() noexcept;
  void CloseMenu() noexcept;
  // What the menu shows, and what choosing in it does (BookMenu::Owner).
  BookMenu::Chosen MenuChosen() const noexcept override;
  bool MenuHasKind(draw::FaceRole kind) const noexcept override;
  void MenuChooseSize(std::uint16_t size) noexcept override;
  bool MenuChooseKind(draw::FaceRole kind) noexcept override;
  void MenuChooseJustification(layout::Justification justification) noexcept override;
  void MenuChooseSleepScreen(SleepScreen screen) noexcept override;
  void MenuBooks() noexcept override;
  std::string MenuEntryLabel(std::size_t index) noexcept override;
  std::size_t MenuEntryDepth(std::size_t index) noexcept override;
  bool MenuChooseEntry(std::size_t index) noexcept override;
  void MenuKeepLight(std::uint8_t position) noexcept override;
  void MenuKeepWarmth(std::uint8_t warmth) noexcept override;
  void MenuKeepVibration(bool on) noexcept override;
  // Passes a chosen size, kind of face or justification to the face setting,
  // and logs it. Returns false if the image has no face to lay out text in.
  bool ChooseSetting() noexcept;

  // What the viewer draws with. The references below to the faces, the panel
  // and the menu's drawer are to the desk's.
  Desk& desk_;
  core::Display& display_;
  core::Clock& clock_;
  core::Storage& storage_;
  core::TraceStream& stream_;
  std::string_view defaultLanguage_;
  std::uint16_t margin_;

  bool tour_ = false;
  bool tourDone_ = false;
  std::size_t tourSteps_ = 0;
  Asked tourAsk_ = Asked::kNothing;  // What the tour requests once nothing is left to do ahead.

  // The work that the viewer did on a page while it drew the page ahead: how
  // long drawing the page, making its pictures and writing it took; whether the
  // viewer began its pictures; and whether the panel accepted the page to write
  // ahead.
  struct WorkAhead {
    std::uint64_t drawnUs = 0;
    std::uint64_t madeUs = 0;
    std::uint64_t writtenUs = 0;
    bool made = false;
    bool written = false;
  };

  // The page after the one shown, drawn ahead: whether the viewer draws it
  // ahead, how far it has progressed, and the work done on it so far.
  bool drawAhead_ = true;
  DrawnAhead drawnAhead_ = DrawnAhead::kNone;
  WorkAhead ahead_;
  // The list does not hold the page shown as the panel shows it, though
  // drawnAhead_ is kNone. It holds the page after, drawn ahead, which the viewer
  // no longer tracks, since a press requested another page or the finder stopped
  // for an import ahead. Or the viewer abandoned a page, and with it what it had
  // drawn into the list and the pictures. The list holds the page shown again
  // once the viewer shows a page.
  bool listStale_ = false;

  State state_ = State::kNotStarted;
  Phase phase_ = Phase::kIdle;
  Asked asked_ = Asked::kNothing;
  std::size_t bookAsked_ = 0;  // The book Asked::kBook opens.
  // The chapter that Asked::kEntry goes to, and the id there, if any.
  std::size_t entryChapter_ = 0;
  std::string entryId_;
  std::uint64_t sleepAfterUs_ = kSleepAfterUs;
  bool sleepAsked_ = false;
  GlyphPanel::Press pressAsked_;  // The press that `asked_` came from, if any.

  // The presses that wait to be taken, the oldest at `waitingAt_`.
  std::array<Waiting, kMostWaiting> waiting_{};
  std::size_t waitingAt_ = 0;
  std::size_t waitingCount_ = 0;

  Route route_;

  // The menu, whether the panel has shown it as it is, and whether a choice in
  // it has changed how pages are laid out since the page shown was.
  BookMenu menu_{*this, stream_};
  bool libraryAsked_ = false;
  bool menuShown_ = false;
  bool menuChanged_ = false;
  // The panel shows the menu in place of the page shown before it, or is about
  // to, until the viewer has shown a page or a note.
  bool menuOnPanel_ = false;
  // Where the entries of the book's table of contents are, for the menu.
  epub::ContentsIndex contents_;
  // A finger that landed on the top edge of a page (TakeEdgeFinger()): none,
  // one that may yet swipe down, and one that has swiped, whose moves and
  // lift do nothing more.
  enum class EdgeFinger : std::uint8_t { kNone, kLanded, kSwiped };
  EdgeFinger edgeFinger_ = EdgeFinger::kNone;
  Waiting edgeTouch_;
  SwipeChoices swipe_;

  // The front light, which the viewer sets as it starts, to the position and
  // the warmth that the settings keep for it, and the vibration motor's buzz,
  // which it turns on or off as the settings keep it.
  core::Light* light_ = nullptr;
  core::Haptics* haptics_ = nullptr;

  // The faces, and the reading choices.
  draw::FontImage& fonts_;
  layout::FaceMeasure& measure_;
  layout::FaceSetting& setting_;
  // A hyphenator for each built-in table.
  std::unique_ptr<layout::Hyphenator[]> hyphenators_;
  std::size_t hyphenatorCount_ = 0;
  layout::ReadingChoices choices_;
  std::size_t facesSaid_ = 0;  // How many faces were held when the viewer last logged them.

  // The books, the open book, and where each was left; and when the viewer
  // saves the kept place of the page shown.
  BookShelf& shelf_;
  std::uint64_t saveAtUs_ = 0;

  // How far showing the screen for sleep has progressed.
  SleepStage sleepStage_ = SleepStage::kDrawingCover;
  // The viewer is drawing the page shown again for the band, because the list
  // did not hold it (BeginSleep()).
  bool bandRedrawing_ = false;

  // The reader's settings; and whether the viewer saves them at saveAtUs_,
  // because it has shown a page since it last did, and they may have changed
  // with it.
  SettingsKeeper& keeper_;
  bool settingsDue_ = false;

  // The panel failed after the viewer started, and the viewer has not started
  // it again; a press since asks the viewer to (restartPress_ is when, if it
  // was not a press that waited), and the viewer then takes afterRestart_.
  bool panelDown_ = false;
  bool restartAsked_ = false;
  GlyphPanel::Press restartPress_;
  Asked afterRestart_ = Asked::kReturn;

  // The page that is shown or pending.
  bool hasPage_ = false;
  bool needsShow_ = false;  // The viewer abandoned it, or skipped it, before the panel showed it.
  std::size_t chapter_ = 0;
  Note note_ = Note::kNone;      // It is a note,
  std::uint8_t noteReason_ = 0;  // for the reason its chapter's record states,
  std::string noteTitle_;        // and the last note drawn has this title
  std::string noteText_;         // and this text.
  GlyphPanel::Press press_;      // The press that requested it, if any.
  // The viewer has opened a book and has shown no page or note of it since.
  // Whatever the panel shows, it is not a page that the viewer can return to.
  bool bookPending_ = false;
  bool hasShown_ = false;          // The page on the panel is of a chapter:
  std::size_t shownBook_ = 0;      // of this book,
  std::size_t shownChapter_ = 0;   // this chapter,
  layout::ChapterPage shownPage_;  // where in it,
  Note shownNote_ = Note::kNone;   // and whether it is a note.
  layout::ChapterPage page_;
  std::size_t shown_ = 0;

  PageHistory history_;
  // Whether the pending page was requested as it was shown.
  bool asShown_ = false;

  // The memory that the viewer lays out and draws pages in, the page's
  // pictures and its own pictures' bytes among it, which it lends to an
  // import where the device has no PSRAM.
  PageMemory memory_;
  bool epubSaid_ = false;  // The viewer has logged where the open book's EPUB is.

  // What finds and lays out the pages.
  PageFinder finder_;

  // The page's glyphs and the panel, and what draws a page, or the menu,
  // into them.
  GlyphPanel& panel_;
  PageDrawer drawer_;
  MenuDrawer& menuDrawer_;
  SleepDrawer sleepDrawer_{clock_, stream_, menuDrawer_, panel_};
  // The lines above and below a book's page: how much room each takes from
  // the page's text, the book's title, the chapter's titles, and the
  // battery's level.
  bool pageLines_ = true;
  std::uint16_t lineRoom_ = 0;
  std::array<std::uint8_t, MenuDrawer::kLinePartRoom> bookTitleRoom_{};
  std::string_view bookTitle_;
  ChapterTitles titles_;
  // The entry of the table of contents that gives a page its title: of the page
  // last drawn, which may be the page after, drawn ahead, and of the page shown.
  std::optional<std::size_t> entryDrawn_;
  std::optional<std::size_t> entryShown_;
  const BatteryLevel* battery_ = nullptr;
  // The pages of the chapter shown, for each page's number, and how long
  // counting them has taken.
  PageCount count_;
  std::uint64_t countUs_ = 0;
  // Whether the page shown has its number, or has none to have: a note, or no
  // line below the page. And whether the viewer is laying the page shown out
  // again, to show it with its number.
  bool shownNumbered_ = true;
  bool numbering_ = false;

  // How long each part of making the page that is shown or pending took; and,
  // where the viewer drew the page ahead, the work it did on the page then.
  // The page's log lines report them. BeginTimes() clears them for a new page,
  // and for the page shown when the viewer shows it again.
  struct PageTimes {
    std::uint64_t openUs = 0;
    std::uint64_t pagedUs = 0;
    std::uint64_t drawnUs = 0;
    std::uint64_t picturedUs = 0;
    std::optional<WorkAhead> ahead;
  };
  PageTimes times_;

  // The state of a chapter's import: what imports it, and how far the import
  // has progressed; when the import began; whether the note is on its way to
  // the panel, and whether the viewer has drawn it for this import; whether the
  // import was canceled, or failed; and whether the viewer has freed its memory
  // for the import.
  ShelfImporter importer_;
  Import import_ = Import::kImporting;
  std::uint64_t importBeganUs_ = 0;
  bool importNoteOn_ = false;
  bool importNoteDrawn_ = false;
  // The panel shows an import's note in place of the page shown before it, or is
  // about to, until the viewer has shown a page or another note. It may be the
  // note of an import before the one under way.
  bool importNoteOnPanel_ = false;
  bool importGivenUp_ = false;
  bool importFailed_ = false;
  bool cardRetried_ = false;  // The search under way is the second attempt after the card failed.
  // The search under way began where the book was left, and no other search
  // has begun since.
  bool fromWhereLeft_ = false;
  NotOpened whyNotOpened_ = NotOpened::kUnreadable;
  std::string notOpenedWhy_;  // What the log states about it.
  std::string importTitle_;
  ImportAheadChooser aheadChooser_{kImportAheadReach};
  AheadImport aheadImport_ = AheadImport::kNone;
  std::uint64_t restSinceUs_ = 0;  // When the viewer last received a press or showed a page.
  bool reseatPaging_ = false;      // The finder has reopened the chapter and is laying out the page.
  std::size_t importedAhead_ = 0;
  std::size_t aheadAbandoned_ = 0;
  // While the importer uses the finder's memory, the viewer can still show
  // one picture-free page and recognize the end of a whole chapter.
  KeptPage keptAhead_ = KeptPage::kNone;
  layout::ChapterPage keptPage_;
  std::optional<layout::ChapterPlace> aheadEnd_;
  // Making a book's bundle: whether the viewer is making a bundle, and not
  // importing a chapter; and whether the importer made one when the book was
  // last chosen, which the viewer does not make again if it still cannot use
  // it.
  bool making_ = false;
  bool madeBook_ = false;
};

}  // namespace bn::reader
