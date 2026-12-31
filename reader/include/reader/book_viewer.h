#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "core/clock.h"
#include "core/date_time.h"
#include "core/display.h"
#include "core/input.h"
#if defined(BN_PICTURE_JOBS) || defined(BN_IMPORT_JOBS)
#include "core/job.h"
#endif
#include "books/book_note.h"
#include "books/book_notes.h"
#include "books/book_page.h"
#include "books/book_progress.h"
#include "books/book_shelf.h"
#include "books/book_tour.h"
#include "books/card_paths.h"
#include "books/displayed_page.h"
#include "books/footnote_stack.h"
#include "books/foreground_import.h"
#include "books/import_ahead.h"
#include "books/menu_contents.h"
#include "books/page_finder.h"
#include "books/page_history.h"
#include "books/page_route.h"
#include "books/reading_stats.h"
#include "books/shelf_importer.h"
#include "books/work_policy.h"
#include "core/memory_probe.h"
#include "core/power.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "draw/font.h"
#include "epub/bundle.h"
#include "epub/memory_budget.h"
#include "layout/chapter_lines.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "layout/hyphenator.h"
#include "reader/book_menu.h"
#include "reader/import_memory.h"
#include "reader/page_chrome.h"
#include "reader/page_drawer.h"
#include "reader/page_memory.h"
#include "reader/page_preparation.h"
#include "reader/panel_recovery.h"
#include "reader/reading_progress.h"
#include "reader/sleep_drawer.h"
#include "reader/text_choices.h"
#include "reader/viewer_diagnostics.h"
#include "reader/viewer_sleep.h"
#include "settings/battery_level.h"
#include "settings/device_settings.h"
#include "settings/reader_settings.h"
#include "settings/settings_session.h"
#include "ui/actions.h"
#include "ui/desk.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/menu_drawer.h"
#include "ui/screen.h"
#include "ui/screen_input.h"

namespace bn::reader {

// What the application shows in place of the test pattern when it is asked to
// show a book (ViewBook(), app/viewers.h): the EPUBs in the card's /books,
// from the bundles that it makes of them (epub/bundle.h,
// books/book_shelf.h), one page at a time, laid out in the faces of the
// fonts image as a book's styles request (layout/face_setting.h).
//
// The actions (ui/actions.h) move through it:
//
//   at start            the switcher resumes a saved book or opens the library
//   next                the next page, by a half refresh
//   previous            the page before
//   next chapter        the next chapter, from its start
//   previous chapter    the previous chapter, from its start
//   select, menu        the menu, from the page shown
//
// The menu offers the footnotes referenced on the page shown. A footnote
// covers that page like the menu. Next and previous turn within the note,
// and Back returns one level. Select opens any references on the note page
// or returns one level when there are none.
//
// If a press for the next page or the next chapter finds no page, the viewer
// opens the end of the book over the page shown (BookMenu::OpenEnd()). From this
// list of the menu, the reader opens the library or returns to the page. A press
// for a page before the first page changes nothing.
//
// The menu (reader/book_menu.h) is a separate page, drawn as a page of text is
// and shown with a fast refresh: a row for each item of the list shown, under
// the list's title. The marked row has an outline around it, and the option
// in force is in bold. reader::BookMenu holds its lists and its page for the
// text, and passes each choice to the viewer (BookMenu::Owner); the device's
// settings among them are those of any screen (settings/device_menu.h). The viewer
// applies a chosen option at once, and shows the menu again with the new
// choice. The menu passes on what the reader chooses on the Text page only
// while the panel is at rest (BookMenu::Apply()), because the panel may be
// drawing from the faces of the previous choice until then. Books closes the
// menu and asks the screen switcher to open the library.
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
// reader::BookShelf (books/book_shelf.h) lists and opens the books, and keeps
// where each was left. The viewer saves the place of a page in a separate file
// for each book, named after the bundle, in the folder's .places
// (epub/place_file.h). It saves the place once a page has been shown, including
// its grays, and kSaveAfterUs have passed with no other request, also while the
// menu is open or a chapter is being imported. It also saves it before the
// panel goes to sleep, and before another book opens, if it has not saved the
// page shown by then. The viewer opens a book where it was left, if its place
// belongs to the same book's EPUB, and from its start otherwise.
//
// The switcher shares a settings session between books and the library.
// The viewer applies its text choices to the available fonts and panel.
// ReadingProgress requests a save whenever the viewer saves a place.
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
// (books/shelf_importer.h) makes one from its EPUB with reader::BookImporter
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
// importer (books/shelf_importer.h) imports it, starting with the chapter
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
// the memory for a page's bitmaps. Since it can still draw, it shows
// the note only once the import has taken kImportNoteAfterUs, as on a
// device with PSRAM. Where the importer does not fit even so, or the panel
// is still busy with the page shown, whose pictures are in the memory it
// would free, the viewer shows the note at once, waits until the panel has
// started the note's refresh, and releases the panel buffers and the memory
// for bitmaps too. After the import it restores the page buffers.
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
// reader::ImportAheadChooser (books/import_ahead_chooser.h) chooses the
// chapter: the nearest that has not been imported, as far as ImportReach
// allows. The viewer imports it a step at a time and shows no note, and keeps
// the importer, with the EPUB open, from one chapter to the next
// (ShelfImporter::ImportNext()). Without PSRAM it frees its pages' memory as
// for any import, and keeps the page after, which the panel wrote ahead into
// its spare plane. A press during the import:
//   - with PSRAM, pauses it, and the finder reads the bundle through the file
//     that the importer has opened for update. Nothing reads the bundle while
//     the importer commits a chapter (ImportAhead::HoldsBundle());
//   - without PSRAM, pauses it for Down onto the page after, where the panel
//     wrote that page ahead and it has no picture boxes, and abandons it otherwise.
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
// reader::PageFinder (books/page_finder.h) finds and lays out a page, and also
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
// (books/page_pictures.h). The viewer logs a line about what happened to each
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
// (reader/page_drawer.h) and makes its pictures. The panel then writes the page
// before showing it (GlyphPanel::Prepare()). Down then only has to start the
// refresh, or to continue from where the work on the page after stopped. Any
// other request discards what was laid out or drawn ahead, and so does anything
// that changes how pages are laid out: the viewer draws into the list again,
// and the panel writes the page that the viewer then shows as it writes any
// other.
//
// The footer uses the section that supplies the title. SectionPages
// combines document counts and trims them at the entries of the contents.
// Before drawing a chapter's first footer the viewer looks for a saved
// PageCount for this layout. On a miss it counts after preparing the next
// page and saves the completed count in idle turns. Each turn can transfer
// one part of the index or sync the file. For a count or a missing start
// the viewer borrows the finder's pager, which
// lays the chapter out page by page from its first line, as Down shows the
// pages, a turn at a time. The count releases no face, so it holds every face
// that the chapter uses. If the image cannot hold them all, some text uses
// a different face than Down uses, so the viewer gives up the initial count.
// Once counted, a failure to recover a nearby start leaves the total intact.
// A press abandons the page being counted, and the count goes on from
// that page when the pager is free. The viewer limits the time it spends
// counting while each page is on the panel, then resumes on the next page.
// Once it knows the next page's number, it draws that page ahead again.
// It never refreshes the panel just to add a number. The finder then lays out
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
// On the X4 and X3, Start() tries to reserve about 172 KiB of heap for the
// finder, painter, picture buffers and EPUB check. The importer uses those
// same blocks between pages. The glyph list, the band, and the page's bitmaps
// stay separate. If the reservation fails or leaves too little room to
// start, the viewer uses individual heap allocations (docs/import-memory.md).
class BookViewer final : public ui::Screen, private BookMenu::Owner, private DeviceSettings::ClockListener {
 public:
  static constexpr std::string_view kFolder = BookShelf::kFolder;
  // The folder where the viewer saves the books' places, a file for each book,
  // named after its bundle. Its name begins with a dot, so the shelf skips it
  // when it lists the books.
  static constexpr std::string_view kPlaces = BookShelf::kPlaces;
  // Where the viewer keeps the pictures that it has made for the books' pages.
  static constexpr std::string_view kPictures = kPicturesFolder;

  enum class State : std::uint8_t {
    kNotStarted,
    kReady,
    kFailed,  // The viewer cannot use the fonts, panel, memory or card.
    kAsleep,
  };

  using Note = BookNote;

  // Why the viewer cannot open a book, or show its page.
  using NotOpened = reader::NotOpened;

  // Why the viewer could not import a chapter, or a book's bundle, now.
  using NotImported = ShelfImporter::NotImported;

  // What a bundle that the viewer makes records as its maker.
  static constexpr std::string_view kMadeBy = "book viewer";

  // The size in which the viewer first lays out text.
  static constexpr std::uint16_t kFirstSize = TextChoices::kFirstSize;
  // The most lines a page holds: the pager cuts a page short at this many.
  static constexpr std::size_t kMostLines = PageFinder::kMostLines;
  // When a page begins with more faces than this held, the finder releases them
  // all.
  static constexpr std::size_t kKeptFaces = PageFinder::kKeptFaces;
  // Bytes for a page's bitmaps (PageMemory::kBitmapBytes).
  static constexpr std::size_t kBitmapBytes = PageMemory::kBitmapBytes;
  // How long Tick() works before it returns.
  static constexpr std::uint64_t kSliceUs = WorkPolicy::kForegroundUs;
  // Total time across turns to look up saved counts for the other
  // documents in a section before drawing the first footer.
  static constexpr std::uint64_t kSectionRestoreUs = 30'000;
  // How long a turn of laying out the page after the one shown ahead works: a
  // press waits behind it for no longer than this and one step of the pager.
  static constexpr std::uint64_t kAheadSliceUs = WorkPolicy::kBackgroundUs;
  // How long the viewer shows a page before it saves the page's place: it does
  // not save each of the pages turned one after another, only the page where
  // the turning stops.
  static constexpr std::uint64_t kSaveAfterUs = ReadingProgress::kSaveAfterUs;
  // How long after the last press or touch the application puts the device
  // to sleep by itself (SleepAfterUs()), unless SleepAfter() says otherwise.
  static constexpr std::uint64_t kSleepAfterUs = 600'000'000;
  // How long the importer imports a chapter before the viewer shows a note that
  // it is doing so.
  static constexpr std::uint64_t kImportNoteAfterUs = 1'000'000;
  // How far the viewer imports ahead while the reader reads the page shown.
  using ImportReach = reader::ImportAhead::Reach;
  static constexpr ImportReach kImportAheadReach = ImportReach::kRestOfBook;
  // How long the viewer waits after a press, and after a page is shown, before
  // it imports ahead, so that a reader who turns pages quickly sets off no
  // import that the next press would abandon. A tour waits for nothing: it
  // presses nothing until the import is over.
  static constexpr std::uint64_t kImportAheadAfterUs = 2'000'000;
  // Check the count's budget between turns so a long chapter leaves
  // time for imports and light sleep while the reader stays on a page.
  static constexpr std::uint64_t kCountPerPageUs = kImportAheadAfterUs;
  // How many of the pages shown the viewer keeps, so that Up shows the page
  // before as it was shown.
  static constexpr std::size_t kPagesRemembered = PageHistory::kCapacity;
  // The most presses that wait to be taken.
  static constexpr std::size_t kMostWaiting = ui::ScreenInput::kCapacity;
  // The most pages that the route from the page shown holds: the pending page
  // and the pages skipped before it.
  static constexpr std::size_t kMostLegs = PageRoute::kCapacity;

  using Placed = ui::GlyphPanel::Placed;

  // `desk` holds the panel and the fonts that the viewer draws with
  // (ui/desk.h). The viewer starts it in Start(). The desk, shelf,
  // settings session and default language must outlast the viewer. The viewer
  // uses `defaultLanguage` for a book that names none. `margin` is the space
  // around the page's text, in pixels, on every side, which Start() limits to
  // TextChoices::MostMargin(). `budget` is the memory budget that the importer
  // imports a chapter with: the device's (epub/memory_budget.h).
  BookViewer(ui::Desk& desk, BookShelf& shelf, SettingsSession& settings, core::Clock& clock, core::Storage& storage,
             core::TraceStream& stream, std::string_view defaultLanguage, std::uint16_t margin,
             const epub::MemoryBudget& budget = epub::kBudgetWithoutPsram);
  ~BookViewer() override;
  BookViewer(const BookViewer&) = delete;
  BookViewer& operator=(const BookViewer&) = delete;

  // Makes the viewer move through the books by itself (books/book_tour.h). The
  // viewer times each page from when the tour requested it, as it times a page
  // that a button requests from the press. Once the tour is done, the buttons
  // work as usual. Call before Start().
  void Tour() noexcept { tour_.Begin(); }
  // How the viewer justifies lines to begin with (layout::Justification),
  // whatever the settings keep; without this, as the settings keep, or
  // ragged where they keep none. The settings go on keeping their own
  // alignment until the reader chooses one in the menu. Call before
  // Start().
  void Justify(layout::Justification justification) noexcept { text_.Give(justification); }
  layout::Justification Justification() const noexcept { return text_.Current().justification; }
  // What the screen shows while the device sleeps.
  SleepScreen SleepScreenChosen() const noexcept { return settings_.Device().SleepScreenChosen(); }
  bool TourDone() const noexcept { return tour_.Done(); }
  // Makes the viewer free its pages' memory for every chapter or book that
  // it imports, and all the memory it can where the importer does not fit
  // even so, after it shows its note. The application calls it on a device
  // without PSRAM, where the importer does not fit beside all the viewer's
  // memory; tests call it on a computer. Without it, the viewer allocates
  // the importer beside its own memory, and frees its memory only if that
  // allocation fails. Call it before Start().
  void GiveUpMemoryToImport() noexcept { memory_.GiveUpToImport(); }
#ifdef BN_TEST_PAGE_RESTORE
  void FailDrawerRestore() noexcept { memory_.FailDrawerRestore(); }
#endif
  // Sample the device's heaps at page memory transitions in profiling builds.
  // The probe outlives the viewer.
  void ObserveMemory(core::MemoryProbe& probe) noexcept { diagnostics_.ObserveMemory(probe); }
  // Whether the viewer draws and writes the page after the one shown ahead: it
  // does unless this turns it off. Call before Start(). This is for tests that
  // inspect the list (Glyphs(), Lines()) as the page shown has it, which
  // drawing ahead fills with the page after.
  void DrawAhead(bool on) noexcept { drawAhead_ = on; }
#ifdef BN_PICTURE_JOBS
  // Set before Start. The executor must outlive the viewer.
  void UseJobs(core::JobExecutor& jobs) noexcept { jobs_ = &jobs; }
#endif
#ifdef BN_IMPORT_JOBS
  void UseImportJobs(core::JobExecutor& jobs) noexcept { importer_.UseJobs(jobs); }
#endif
  // Test hook checked only while showing a page. A null callback allows
  // layout throughout the refresh. Idle preparation is always unchanged.
  using LayoutReady = bool (*)() noexcept;
  void LayoutDuringRefresh(LayoutReady ready) noexcept { layoutDuringRefresh_ = ready; }
  // How far the viewer imports ahead while the page shown is read: as far as
  // kImportAheadReach unless this says otherwise. Call before Start(). This is
  // for tests, most of which count what an import at the press does, which an
  // import ahead would have done already.
  void ImportAhead(ImportReach reach) noexcept { background_.SetReach(reach); }
  // Whether the viewer draws a line above each page of a book, with the
  // book's title and battery level, and one below with the chapter's
  // title, page number and book percentage. Call before
  // Start(). This is for tests that place a page's text from the margin.
  void ShowPageChrome(bool on) noexcept { chrome_.Show(on); }
  // Where the application receives presses. While the viewer opens a book, finds
  // or draws a page, or imports a chapter that the reader waits for, a press
  // that waits there ends the turn's work early, between two steps, so that the
  // application can pass the press on. `input` must outlive the viewer.
  void WatchInput(const core::Input& input) noexcept { pendingInput_ = &input; }
  // The battery's level that the line above each page shows; none without
  // this, or while the level has no percentage. `level` must outlive the
  // viewer.
  void ShowBattery(const BatteryLevel* level) noexcept { chrome_.UseBattery(level); }
  // Whether a direct book switch can use the menu refresh policy.
  void UseFastBookSelection(bool allow) noexcept { fastBookSelection_ = allow; }
  // Whether a turn from a page of one chapter to a page of another is shown as
  // a page turned within a chapter is, with a fast refresh as a rule.
  void UseFastChapters(bool allow) noexcept { fastChapters_ = allow; }
  // Whether to label the physical buttons under the panel.
  void UseButtonRow(bool has) noexcept { menu_.UseButtonRow(has); }
  // Sets the device's name and serial number, which the menu's About list shows
  // (AboutDevice).
  void NameDevice(std::string_view name, std::string_view serialNumber) noexcept {
    menu_.DescribeDevice({.name = name, .serialNumber = serialNumber, .fonts = &desk_.fonts});
  }
  // The same for the settings beside the library, which show About too.
  AboutDevice DeviceNamed() const noexcept { return menu_.DeviceDescribed(); }
  void SetPowerControls(core::PowerControls controls) noexcept {
    menu_.OfferSleep(controls.key == core::PowerKey::kWakeOnly);
    desk_.wake = controls.wake;
  }
  bool TakeSleepRequest() noexcept override { return menu_.TakeSleepRequest(); }
  bool ButtonRow() const noexcept { return menu_.ButtonRow(); }
  // How long after the last press or touch the application puts the device
  // to sleep by itself, in microseconds: kSleepAfterUs without this, and 0
  // for never. Call before Start().
  void SleepAfter(std::uint64_t us) noexcept { sleepAfterUs_ = us; }
  // How far the line above a book's page and the line below it each take
  // from the page's text (MenuDrawer::PageChromeRoom()); 0 where the page has
  // no such lines.
  std::uint16_t PageChromeRoom() const noexcept { return chrome_.Room(); }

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
  // The panel has shown a page, or a note in place of one, or has failed. The
  // note that a chapter is being prepared does not count: the page after it has
  // still to come.
  bool ReadyForTouch() const noexcept override { return shown_ != 0 || recovery_.Down(); }
  // The device may sleep lightly while the viewer waits for a press
  // (docs/power.md, Light sleep while reading).
  bool WantsLightSleep() const noexcept override { return true; }
  // Never on a tour, which shows its pages with nobody at the buttons, until
  // the tour is done.
  std::uint64_t SleepAfterUs() const noexcept override { return tour_.Running() ? 0 : sleepAfterUs_; }

  // The statistics, for a screen that shows them while the viewer is paused, even
  // before any book has opened. Null while no screen may load them from the card
  // or change them: on a tour, and while the importer commits a chapter.
  ReadingStats* SharedStatistics() noexcept { return tour_.On() || importer_.Committing() ? nullptr : &stats_; }
  ReadingStats::Snapshot Statistics() const noexcept { return stats_.Read(clock_.NowUs()); }
  State CurrentState() const noexcept { return state_; }
  // The name of the book that is open, or was last chosen.
  const std::string& BookName() const noexcept { return shelf_.Name(); }
  // Whether a page of the book is shown or pending; and then its chapter, the
  // place of its first line, and the place of the line after its last.
  bool HasPage() const noexcept { return page_.Exists(); }
  std::size_t Chapter() const noexcept { return page_.Chapter(); }
  layout::ChapterPlace First() const noexcept { return page_.First(); }
  layout::ChapterPlace Next() const noexcept { return page_.Next(); }
  // Whether that page is a note, and the title and text of the last note
  // drawn.
  Note PageNote() const noexcept { return page_.Note(); }
  const std::string& NoteTitle() const noexcept { return noteWords_.title; }
  std::string_view NoteText() const noexcept { return noteWords_.text; }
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
  bool ImportingAhead() const noexcept { return background_.Active(); }
  std::size_t ChaptersImportedAhead() const noexcept { return background_.Imported(); }
  std::size_t ImportsAheadAbandoned() const noexcept { return background_.Abandoned(); }
  // Whether the viewer is counting the pages of the chapter shown now, for
  // the line below a page.
  bool Counting() const noexcept {
    Goal before;
    return NextPageWork(before) == RestWork::kCount;
  }
  // Why the viewer cannot open the book, or show its page, where that page is
  // the note that states it (Note::kBookNotOpened).
  NotOpened WhyNotOpened() const noexcept { return page_.Reason().notOpened; }
  // How many pages the panel has fully shown, and how many places the shelf has
  // saved.
  std::size_t Shown() const noexcept { return shown_; }
  std::size_t PlacesSaved() const noexcept { return shelf_.PlacesSaved(); }
  // The size in which text is laid out, and whether in the serif or the sans.
  std::uint16_t Size() const noexcept { return setting_.Size(); }
  draw::FaceRole Role() const noexcept { return text_.Current().kind; }
  // Whether the page last shown had its gray pass.
  bool GrayShown() const noexcept { return panel_.GrayShown(); }
  // The page last drawn, or being drawn: its lines, until the viewer begins to
  // draw another page, its glyphs, and its size.
  std::span<const layout::ChapterLine> Lines() const noexcept { return finder_.Lines(); }
  std::span<const Placed> Glyphs() const noexcept { return panel_.Glyphs(); }
  std::uint16_t PageWidth() const noexcept { return panel_.PageWidth(); }
  std::uint16_t PageHeight() const noexcept { return panel_.PageHeight(); }
  // Apply the application's margin for this run until the reader changes it.
  void UseGivenMargin() noexcept { settings_.UseGivenMargin(); }
  std::uint16_t Margin() const noexcept { return text_.Margin(); }
  // The reading margin never moves the menus or narrows their controls.
  std::uint16_t MenuMargin() const noexcept { return text_.DefaultMargin(); }
  // Install before the first page. The source outlives the viewer.
  // The returned measure supplies the installed faces for comparison.
  layout::FaceMeasure& UseParagraphSource(layout::ParagraphSource& source) noexcept {
    finder_.UseParagraphSource(source);
    return measure_;
  }

  void UseSizeDensity(std::uint16_t density) noexcept { settings_.UseSizeDensity(density); }

  // Attach before Start() so saved body sizes use the source range. Keep
  // both sources alive until the panel has discarded the last page.
  void UseRunFaces(layout::RunFaceSource& source, std::size_t pictureBytes = 0) noexcept {
    measure_.UseRunFaces(source);
    memory_.ReserveGlyphBytes(pictureBytes);
  }
  std::span<std::uint8_t> GlyphBytes() noexcept { return memory_.GlyphBytes(); }

  // Attach a scalable source before Start() so saved sizes use its range.
  // The corresponding panel glyph source must be in place before drawing.
  void UseParagraphFace(layout::ParagraphFace& face) noexcept { setting_.UseParagraphFace(face); }

  // The face setting, for its counts.
  const layout::FaceSetting& Setting() const noexcept { return setting_; }
  // The switcher calls LeaveForLibrary after a turn. Once it succeeds, only
  // the library draws until the switcher returns the desk with Resume().
  bool LeaveForLibrary() noexcept;
  // While the library has the desk, the switcher can finish a save without it.
  bool SavingCount() const noexcept { return preparation_.Saving(); }
  void SaveCountStep() noexcept;
  // The switcher starts the viewer once and then chooses a book, by its EPUB's
  // name.
  bool Touring() const noexcept { return tour_.On(); }
  void BeginReading(std::string_view name) noexcept { OpenBook(name); }
  // On a tour, once the viewer has shown its pages of a book: the switcher
  // lists the book after it, and opens it with BeginReading(), or ends the tour
  // with EndTour() where there is none. True once for each request.
  bool NextBookAsked() noexcept { return tour_.TakeBookAsked(); }
  // A failed listing stops the tour and logs the storage error.
  void EndTour(core::StorageStatus status) noexcept { tour_.End(status, stream_); }
  void ReleaseDesk() noexcept;
  // How much of the open book ends with the page last shown, if that is known.
  std::optional<BookProgress::Share> ShownShare() const noexcept {
    return displayed_.CanReturn(shelf_.Book()) ? displayed_.Share() : std::nullopt;
  }
  // The title of the part of the open book that the page last shown is in, as its
  // contents have it, or nothing where that is not known. The viewer reads the
  // contents as its menu opens, and so has them as it leaves for the library.
  std::string ShownPart() noexcept {
    const std::optional<std::size_t> entry = displayed_.CanReturn(shelf_.Book()) ? displayed_.Entry() : std::nullopt;
    return entry ? contents_.Label(*entry) : std::string();
  }
  // The pictures of the open book, and the memory for a page's bitmaps. While
  // the library shows, the viewer uses neither, and the library makes the covers
  // of its rows with them, whichever books those are of. Resume() gives the
  // pictures the open book again.
  PagePictures& Pictures() noexcept { return memory_.Pictures(); }
  std::span<std::uint8_t> BitmapBytes() noexcept { return memory_.BitmapBytes(); }
  bool CardBlocked() const noexcept { return storage_.Blocked(); }
  bool SleepPending() const noexcept { return sleep_.Requested(); }
  void StopForCard() noexcept;
  void RetryCard() noexcept;
  void Resume(std::optional<std::string_view> chosen, const core::InputEvent& event) noexcept;
  std::optional<core::InputEvent> NextInput() noexcept { return input_.NextInput(); }

  // Whether the menu is open; and if it is, of the list or the page of controls
  // that it shows: its title, how many items or rows it has, each one's text,
  // and which is marked.
  bool MenuOpen() const noexcept { return menu_.IsOpen(); }
  const ui::Menu& TheMenu() const noexcept { return menu_.TheMenu(); }
  std::string ShownMenuTitle() const { return menu_.ShownTitle(); }
  std::size_t ShownMenuCount() const { return menu_.ShownCount(); }
  std::string ShownMenuLabel(std::size_t index) const { return menu_.ShownLabel(index); }
  ui::MenuText ShownMenuText(std::size_t index) const { return menu_.ShownText(index); }
  std::size_t ShownMenuMark() const noexcept { return menu_.ShownMark(); }
  // Where the menu last drawn has its parts, and where its page of controls
  // last drawn has its rows.
  const ui::MenuDrawer::Spots& ShownMenuSpots() const noexcept { return menu_.Spots(); }
  const ui::PartSpots& ShownPageSpots() const noexcept { return menu_.PageSpots(); }
  // Whether the menu shows the Text page, or the light's page; and the light's
  // position while it shows the light's.
  bool TextOpen() const noexcept { return menu_.TextOpen(); }
  bool LightOpen() const noexcept { return menu_.LightOpen(); }
  std::uint8_t LightShown() const noexcept { return menu_.LightAt(); }

 private:
  enum class Phase : std::uint8_t {
    kIdle,
    kOpeningBook,  // The viewer is opening the bundle.
    kSeeking,      // The finder is finding and opening a chapter.
    kPaging,       // The pager is choosing the page.
    kNoteEnd,      // The viewer is finding where the footnote on top ends.
    kDrawing,      // The drawer is reading the page's blocks again and placing its glyphs.
    kPicturing,    // The viewer is making the page's pictures that the cache does not have.
    kShowing,      // The panel is showing the page.
    kFootnote,     // A footnote covers the page until the next press.
    kMenu,         // The menu is on the panel, or on its way to it.
    kImporting,  // The importer is importing the chapter that the finder looked for (ForegroundImport records how far).
    kSleepScreen,  // ViewerSleep prepares the final screen and puts the panel to sleep.
  };

  // A press can show the page in the panel's spare plane only once.
  enum class KeptPage : std::uint8_t { kNone, kReady, kShown };

  using Asked = PageRoute::Asked;
  using Leg = PageRoute::Leg;
  using DrawnAhead = PagePreparation::DrawnAhead;

  using Goal = PageFinder::Goal;
  using Entry = PageFinder::Entry;

  PageRoute::Page CurrentPage() const noexcept {
    return {.chapter = page_.Chapter(),
            .first = page_.First(),
            .next = page_.Next(),
            .note = page_.Note() != Note::kNone,
            .sameLayout = !text_.TryingBody(),
            .line = preparation_.LineToKeep(page_.Chapter(), page_.Layout())};
  }

  void ReclaimDesk() noexcept;
  // Apply this card's settings or the startup defaults.
  void StartCard() noexcept;
  void OpenBook(std::string_view name, bool fastSelection = false) noexcept;
  // The bundle is open, or failed to open.
  void BookOpened(std::uint64_t until) noexcept;
  // Saves where the book was left and the settings, and begins showing the
  // screen that the reader chose for sleep (SleepScreenChosen()), once the
  // panel is at rest. For the band, where the list does not hold the page
  // shown, it first draws that page again.
  void BeginSleep() noexcept;
  // A step of showing that screen, until `until`.
  void SleepStep(std::uint64_t until) noexcept;
  // What the sleep drawer draws from and with.
  SleepDrawer::Page SleepPage() noexcept;
  // Save the place and settings first. A forced save also writes changed
  // statistics even before the next checkpoint.
  void SaveWhereLeft(bool force = true) noexcept;
  // Saves them once the place of the page shown is due, while a page, the menu
  // or a chapter's import is up. It waits for a panel that is busy, unless the
  // panel is down, and for a commit. Returns true if it ran the save.
  bool SaveWhenDue(std::uint64_t now) noexcept;
  // On retry, return whether the viewer recovered settings it could not
  // read at startup and should open the book they name.
  bool RetrySettings() noexcept;
  // What a press of `action` requests on a page: nothing for Back.
  static Asked AskedOf(ui::Action action) noexcept;
  // The id that a page requested by `asked` is at in its chapter: the chosen
  // entry's, or none.
  std::string_view IdOf(Asked asked) const noexcept;
  // Moves the oldest press that waits into `asked_`, if no request is pending
  // and the menu is not open.
  void TakeWaiting() noexcept;
  // Adds a press to those that wait, and handles it if nothing is pending.
  void AddWaiting(const ui::ScreenPress& waiting) noexcept;
  // Passes every press that waits to the menu, in order, and shows the menu
  // once after them, unless one of them closed it.
  void TakeMenuPresses() noexcept;
  // Footnotes. FootnoteStack (books/footnote_stack.h) decides which page of a
  // note to find, and where a press leads. The viewer finds, draws, and shows
  // that page.
  void BeginFootnote(std::size_t index) noexcept;
  // Handles the page that the finder found for the note on top, as the stack
  // decides (FootnoteStack::Next).
  void FootnoteFound() noexcept;
  // Goes back to the page that the note on top showed last, after the menu or a
  // note over it closes.
  void ResumeFootnote() noexcept;
  void MissingFootnote() noexcept;
  void TakeFootnotePress() noexcept;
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
  // The work that the viewer does ahead of a press, for the page shown, in the
  // order in which it does it: laying out the page after, drawing it, counting
  // the chapter's pages, laying out the first page of the next chapter, which
  // it then draws as the page after, and laying out the page before. Each kind
  // waits until the kinds before it are done or not wanted, and importing a
  // chapter ahead waits until all of them are (ImportAheadWanted()).
  // NextPageWork() returns the kind that is next, with the page before's goal
  // in `before` for kLayOutBefore, and is the only place that puts them in that
  // order.
  enum class RestWork : std::uint8_t {
    kNone,
    kLayOutAfter,
    kDrawAfter,
    kSaveCount,
    kCount,
    kFindNextChapter,
    kLayOutBefore,
    kImport,
    kTour
  };
  // An active job keeps the device awake. The loop can still pause
  // between turns when the worker will wake it on completion.
  bool HasWork(bool includeWaiting) const noexcept;
  RestWork NextPageWork(Goal& before) const noexcept;
  // After handling input and a due save, the same choice drives Tick and the
  // loop's decision to pause. A pending panel write keeps its place in line.
  RestWork NextRestWork(Goal& before, bool busy) const noexcept;

  // Imports update the bundle totals. Keep the layout and count of the
  // current page until a turn can change faces without splitting a block.
  bool CanChangeBody(Asked asked) const noexcept;
  // Only the finder tries the new class. Accept it for pagination once the
  // page meets the old one at the requested place.
  void SetBodyClass(layout::BodyClass body) noexcept;
  void AcceptBodyClass() noexcept;

  // Whether the finder should lay out the page after the one shown ahead now.
  bool AheadWanted() const noexcept;
  // Whether the finder should lay out the page before the one shown ahead,
  // and that page's goal; whatever the work before it, which NextPageWork()
  // puts first.
  bool BeforeWanted(Goal& goal) const noexcept;
  bool CountWanted() const noexcept;
  // Whether the finder should look ahead for the first page of the next
  // chapter, once the work before it in NextPageWork() is done.
  bool NextChapterWanted() const noexcept;
  // Loads the saved count of `chapter`, which holds `page`, unless the viewer
  // has the chapter's count. False once there is nothing to load.
  bool LoadCountStep(std::size_t chapter, const layout::ChapterPage& page) noexcept;
  // The goal of the counted page for a goal that no page shown before gives,
  // or the same goal (PagePreparation::CountedGoal()).
  Goal CountedGoal(const Leg& leg) const noexcept;
  // A turn of the same before the pager lays out the page. Returns false once
  // the pager can.
  bool AlignStep(std::uint64_t until) noexcept;
  bool DrawAheadWanted() const noexcept;
  void DrawAheadStep(std::uint64_t until) noexcept;
  // Continue the requested page at the point its preparation reached.
  void TakeDrawnAhead(DrawnAhead drawn) noexcept;
  // Go() has the finder look for the page of `goal`, at `id` in its chapter
  // where there is one. Looked() acts on the result of one of the finder's
  // steps.
  void Go(const Goal& goal, std::string_view id = {}) noexcept;
  void Looked(PageFinder::Found found) noexcept;
  // The viewer begins to look for another page, which the card may fail once
  // (CardFailed()), whatever it failed before.
  void BeginAttempts() noexcept;
  // The finder has found the page: begins drawing it.
  void PageFound() noexcept;
  // There is nothing new to show.
  void Stay() noexcept;
  // The card failed to read the book as the viewer searched for a page or drew
  // it. The viewer opens the bundle's file again and searches for the same page
  // once more. If the card fails again, the viewer keeps the
  // page that is on the panel. Where the panel shows no page to keep (the book
  // is being opened, or the panel shows the menu or a note in place of the
  // page), the viewer shows a note that it could not read the card.
  void CardFailed() noexcept;
  // Shows the note that the viewer cannot open the book, or show its page, for
  // the reason `plain`, which the note states; the log states `why`.
  void NotOpenedNote(NotOpened plain, std::string_view why) noexcept;
  // Starts storage again, which finds a card that someone has put in, or taken
  // out and put back, and changes nothing while the card that was there still
  // answers. On a device, finding no card takes an attempt to start one, and a
  // second attempt where the first fails within half a second, as it does for
  // an empty slot (docs/storage.md).
  void LookForCard() noexcept;
  // Shows the note `note` of the chapter that the finder looked for, whose
  // record is `record`, as its page.
  void ShowNote(Note note, const epub::BundleChapter& record) noexcept;
  // Makes the words of the note that the page is, draws them into the panel,
  // and shows it.
  void DrawAndShowNote() noexcept;

  // ForegroundImport coordinates an import at a press or a new bundle.
  // The viewer allocates its memory, closes the finder before the shelf
  // lends its file, and chooses the page or note once the file is usable.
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
  ImportMemory ImportBuffers() noexcept;
  void ImportStep() noexcept;
  void HandleImport(ForegroundImport::Work work) noexcept;
  void AfterImport() noexcept;
  void GiveUpImport() noexcept;
  // Draws and shows the note that the viewer is preparing a chapter or a
  // book: after the import has taken a while, or at once, before the viewer
  // frees its memory.
  void ShowImportNote(bool atOnce) noexcept;
  void ShowNotImported() noexcept;

  // The viewer schedules turns around the page shown. ImportAhead owns
  // the run and decides what each interruption allows. The viewer supplies
  // memory, handles page turns and reconnects the finder after a run.
  bool ImportAheadWanted(std::uint64_t now, bool busy) const noexcept;
  void ImportAheadStep(std::uint64_t until) noexcept;
  void BeginImportAhead() noexcept;
  bool TakeAskedAhead() noexcept;
  void ShowKeptAhead() noexcept;
  void ContinueAheadAtPress() noexcept;
  void GoOnAtPress() noexcept;
  void DropImportAhead() noexcept;
  void EndImportAhead(bool abandon) noexcept;
  void AfterImportAhead() noexcept;
  // Continues opening the chapter shown again after an import ahead for which
  // the viewer freed the finder's memory.
  void ReseatStep(std::uint64_t until) noexcept;
  void BeginDrawing(std::size_t chapter, layout::ChapterPlace first) noexcept;
  // Find the titles and book position, then draw the text and place the
  // header and footer, which a page that is not whole does not get.
  PagePreparation::Drawing DrawStep(std::size_t chapter, const layout::ChapterPage& page) noexcept;
  // Places the lines above and below the page.
  void PlaceChrome(std::size_t chapter, const layout::ChapterPage& page) noexcept;
  // The viewer has made the page's pictures, or abandoned them: logs what
  // happened to each.
  void SayPictures() noexcept;
  // The drawer has placed the page's glyphs: the viewer makes its pictures, if
  // it has any, and then shows it.
  void Drawn() noexcept;
  void ShowDrawn() noexcept;
  void Finished() noexcept;
  // The viewer cannot go on: it does nothing more, and rests.
  void Fail() noexcept;
  // The panel failed after the viewer started: the viewer abandons what was on
  // its way to the panel, closes the menu, drops the presses that waited, and
  // waits for a press, which StartPanelAgain() handles. An import continues.
  void PanelFailed() noexcept;
  // While the panel is down: puts the device to sleep where sleep was asked,
  // or starts the panel again where a press asked, and requests the page that
  // the press shows.
  void StartPanelAgain(std::uint64_t now) noexcept;

  // The menu. OpenMenu() opens it from the page shown, and begins reading the
  // entries of the table of contents. ShowMenu() draws the menu as it is and
  // passes it to the panel. CloseMenu() closes it, and requests the page shown
  // before it again, unless the reader chose a book or an entry in it.
  void OpenMenu() noexcept;
  void ShowMenu() noexcept;
  // Begins to read where the entries of the table of contents are in the bundle,
  // for a menu that is about to open. Tick() continues in turns while the panel
  // shows the menu.
  void BeginContents() noexcept;
  // Returns whether the viewer opens the end of the book after a search that
  // found no page. A press for the next page or the next chapter must have begun
  // the search. A skipped page, another kind of press, a request for sleep, and a
  // tour each prevent it.
  bool AtEndOfBook() const noexcept;
  // Opens the end of the book over the page shown (BookMenu::OpenEnd()).
  void ShowEnd() noexcept;
  void CloseMenu() noexcept;
  // What the menu shows, and what choosing in it does (BookMenu::Owner).
  BookMenu::Statistics MenuStatistics() const noexcept override {
    return {.totals = Statistics(), .progress = displayed_.Progress()};
  }
  ReadingStats::Day MenuDay(std::size_t daysAgo) const noexcept override {
    return stats_.DayAt(clock_.NowUs(), daysAgo);
  }
  bool MenuResetStats(ReadingStats::Scope scope) noexcept override {
    return !tour_.On() && !importer_.Committing() && shelf_.ResetStats(stats_, scope);
  }
  void ClockSet(const core::DateTime& local) noexcept override;
  ReadingStats::Week MenuWeek() const noexcept override { return stats_.LastWeek(clock_.NowUs()); }
  void MenuChooseGoal(std::uint8_t minutes) noexcept override { stats_.ChooseGoal(minutes); }
  BookMenu::Chosen MenuChosen() const noexcept override;
  std::uint8_t MenuFamilies(draw::FaceRole kind) const noexcept override;
  std::string_view MenuFamilyName(draw::FamilyId family) const noexcept override;
  void MenuChooseSize(std::uint16_t size) noexcept override;
  void MenuChooseMargin(std::uint16_t margin) noexcept override;
  bool MenuChooseFamily(draw::FamilyId family) noexcept override;
  void MenuChooseJustification(layout::Justification justification) noexcept override;
  void MenuBooks() noexcept override;
  std::string MenuEntryLabel(std::size_t index) noexcept override { return contents_.Label(index); }
  std::size_t MenuEntryDepth(std::size_t index) noexcept override { return contents_.Depth(index); }
  bool MenuChooseEntry(std::size_t index) noexcept override;
  // Handles the result of a choice in the menu. If the choice changed the
  // layout, discards the pages laid out ahead, the page history, and the
  // chapter's page count.
  void TextChosen(TextChoices::Change change) noexcept;

  // What the viewer draws with. The references below to the faces, the panel
  // and the menu's drawer are to the desk's.
  ui::Desk& desk_;
  core::Display& display_;
  core::Clock& clock_;
  core::Storage& storage_;
  core::TraceStream& stream_;
  std::string_view defaultLanguage_;

  BookTour tour_;

  bool drawAhead_ = true;
  LayoutReady layoutDuringRefresh_ = nullptr;

  State state_ = State::kNotStarted;
  Phase phase_ = Phase::kIdle;
  Asked asked_ = Asked::kNothing;
  MenuContents::Destination entryAsked_;  // The place that Asked::kEntry goes to.
  std::uint64_t sleepAfterUs_ = kSleepAfterUs;
  ui::GlyphPanel::Press pressAsked_;  // The press that `asked_` came from, if any.

  ui::ScreenInput input_;
  const core::Input* pendingInput_ = nullptr;
  PageRoute route_;

  // The menu, whether the panel has shown it as it is, and whether a choice in
  // it has changed how pages are laid out since the page shown was.
  SettingsSession& settings_;
  BookMenu menu_{*this, settings_.Device(), stream_};
  bool libraryAsked_ = false;
  bool menuShown_ = false;
  bool menuChanged_ = false;
  // The open book's table of contents, which the menu lists.
  MenuContents contents_{clock_, stream_};

  // The footnotes open over the page, and the references of the page or the note
  // on the panel.
  FootnoteStack footnotes_;

  // The faces, and the reading choices.
  draw::FontImage& fonts_;
  layout::FaceMeasure& measure_;
  layout::FaceSetting& setting_;
  // A hyphenator for each built-in table.
  std::unique_ptr<layout::Hyphenator[]> hyphenators_;
  std::size_t hyphenatorCount_ = 0;
  // A reversal can abandon a page even after the viewer starts drawing it.
  layout::BodyClass displayedBody_ = layout::BodyClass::kUndetermined;

  BookShelf& shelf_;
  // The lines above and below the text of a book's page, and the reader's
  // choices for the text between them.
  PageChrome chrome_{shelf_, storage_, desk_.drawer};
  TextChoices text_;
  ReadingStats stats_;
  ReadingProgress progress_{shelf_, settings_, clock_};
  PanelRecovery recovery_;

  BookPage page_;                // The page that is shown or pending.
  bool needsShow_ = false;       // The viewer abandoned it, or skipped it, before the panel showed it.
  ui::GlyphPanel::Press press_;  // The press that requested it, if any.
  NoteWords noteWords_;          // The words of the last note drawn.
  DisplayedPage displayed_;
  std::size_t shown_ = 0;

  // Whether the pending page was requested as it was shown.
  bool asShown_ = false;

  // The memory that the viewer lays out and draws pages in, the page's
  // pictures and the memory for its bitmaps among it, which it lends to an
  // import where the device has no PSRAM.
#ifdef BN_PICTURE_JOBS
  core::JobExecutor* jobs_ = nullptr;
#endif
  PageMemory memory_;

  // What finds and lays out the pages.
  PageFinder finder_;

  // The page's glyphs and the panel, and what draws a page, or the menu,
  // into them.
  ui::GlyphPanel& panel_;
  PageDrawer drawer_;
  ui::MenuDrawer& menuDrawer_;
  ViewerSleep sleep_{desk_, finder_, stream_};
  bool lastDrawn_ = false;
  // Whether the line below the page drawn ahead shows an estimate of how much of
  // the book has been read.
  bool estimatedAhead_ = false;
  PagePreparation preparation_{finder_, setting_, clock_, stream_, storage_};

  // How long each part of making the page that is shown or pending took; and,
  // where the viewer drew the page ahead, the work it did on the page then.
  // The page's log lines report them. BeginTimes() clears them for a new page,
  // and for the page shown when the viewer shows it again.
  ViewerDiagnostics::PageTimes times_;
  ViewerDiagnostics diagnostics_{stream_};

  // The foreground and background take turns using the same importer.
  ShelfImporter importer_;
  ForegroundImport foreground_{shelf_, importer_};
  bool importNoteOn_ = false;
  bool cardRetried_ = false;  // The page being found or drawn is the second attempt after the card failed.
  // The search under way began where the book was left, and no other search
  // has begun since.
  bool fromWhereLeft_ = false;
  std::string notOpenedWhy_;  // What the log states about a book that the viewer cannot open.
  std::string importTitle_;
  reader::ImportAhead background_{shelf_, importer_, clock_, stream_, kImportAheadReach};
  std::uint64_t restSinceUs_ = 0;  // When the viewer last received a press or showed a page.
  // While the importer uses the finder's memory, the viewer can still show
  // one page without picture boxes and recognize the end of a whole chapter.
  KeptPage keptAhead_ = KeptPage::kNone;
  BookPage keptPage_;
  std::optional<layout::ChapterPlace> aheadEnd_;
  // Do not attempt to remake a bundle twice on the same open.
  bool madeBook_ = false;
  bool fastBookSelection_ = false;
  bool fastChapters_ = false;
  bool fastSelectionPending_ = false;
};

}  // namespace bn::reader
