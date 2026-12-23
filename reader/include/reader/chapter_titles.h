#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "core/block_file.h"
#include "core/storage.h"
#include "epub/bundle.h"
#include "layout/chapter_lines.h"
#include "reader/menu_drawer.h"
#include "reader/workspace.h"

namespace bn::reader {

class BookShelf;
class ContentsPlaces;

// Finds the title of the part of a book that a page is in, from the entries
// of the book's table of contents that its bundle keeps
// (epub/book_bundle.h), for the line below the page.
//
// A page's title is the label of the entry of the chapter's document that is
// placed latest at or before the page's first line. Among entries placed at
// the same line, it is the last in the contents' order, because a nested
// entry that begins where its parent does is the more specific. Where none of
// the chapter's entries is placed at or before the page, the title is the
// label of the last entry in reading order in the latest earlier
// document with entries, where there is one.
//
// To find the titles around a page, it reads the contents once, and finds
// where in the chapter the id that each entry of the chapter's document
// points to is, with a segment reader of its own. It allocates the reader
// and its page for that, about 5.6 KB on the device, and frees them
// afterward. An entry with no id is placed at the chapter's start. So is an
// entry that it cannot place: one whose id the chapter does not have, whose
// search fails, or any entry with an id where the memory is not free. At the
// chapter's start, an entry that it placed there comes after every entry
// that it could not place, so it titles the page; and among the entries that
// it could not place, the first in the contents' order comes last, so that
// it titles the page where none was placed there.
//
// A document can have any number of entries, so it keeps a window of them
// around the page: of the entries placed at or before the page, the
// kEntriesBefore placed latest, and of those placed after it, the
// kEntriesAfter placed earliest. The titles found serve each page whose title
// the window decides (Serves()): a page before the earliest entry after the
// page that the window left out, and, where it left out entries at or before
// the page, at or after the earliest entry that it kept there. For any other
// page, the caller begins again, around that page. Each time, it reads the
// contents and searches for the id of every entry of the chapter's document,
// so reading a document of more entries than the window holds from its start
// to its end costs those searches about once more for each kEntriesAfter
// entries.
//
// The work goes a step at a time. A step reads at most kEntriesPerStep
// entries of the contents, or takes one step of the segment reader.
//
// Used by one task.
class ChapterTitles {
 public:
  // The most entries of a chapter that it keeps: placed at or before the
  // page, and placed after it.
  static constexpr std::size_t kEntriesBefore = 8;
  static constexpr std::size_t kEntriesAfter = 24;
  // The most entries of the contents that a step reads.
  static constexpr std::size_t kEntriesPerStep = 16;
  // The most bytes of a title that it reads: the room that the drawer of the
  // line below the page asks for, so that the drawer cuts a longer title
  // short at a whole character.
  static constexpr std::size_t kMostTitleBytes = MenuDrawer::kLinePartRoom;

  explicit ChapterTitles(WorkspaceRegion* scratch = nullptr) noexcept;
  ~ChapterTitles();
  ChapterTitles(const ChapterTitles&) = delete;
  ChapterTitles& operator=(const ChapterTitles&) = delete;

  // Begins finding the titles around the page that begins at `place` in
  // `chapter`, whose record is `record`, in the open `bundle`, whose file is
  // `file`; then Step(). The bundle must stay open, with nothing else in
  // progress in it, until the work is over or Forget(). Forgets the titles
  // found before. With inherit off, find just the local boundaries for
  // a neighbouring file without looking up its predecessor's anchors.
  void Begin(epub::Bundle& bundle, core::BlockFile& file, std::size_t chapter, const epub::BundleChapter& record,
             layout::ChapterPlace place, bool inherit = true) noexcept;
  // Optional cache for this scan. Only import writes positions.
  void UsePlaces(core::Storage& storage, const BookShelf& shelf, bool update = false) noexcept;
  // Does one step of the work. Returns false once the work is over.
  bool Step() noexcept;
  // Stops the work, frees the segment reader and forgets the titles.
  void Forget() noexcept;

  // Whether the titles found serve the page that begins at `place` in
  // `chapter`, or the titles being found are those around that page.
  bool Serves(std::size_t chapter, layout::ChapterPlace place) const noexcept;
  // The title of the page that begins at `place` in the chapter whose titles
  // were found, as much of it as kMostTitleBytes holds. Empty where there is
  // none, or it cannot be read. For a page that the titles found do not
  // serve, it may be another part's title. The text stays valid until the
  // next call, and it reads the bundle only when the title is another
  // entry's.
  std::string_view TitleAt(layout::ChapterPlace place) noexcept;
  // The entry that gives that page its title, by its number in the contents'
  // order, or none where the page has no title.
  std::optional<std::size_t> EntryAt(layout::ChapterPlace place) const noexcept;

  // The documents whose page starts belong to the entry at the first
  // line. Both document indices are inclusive. A cut in this document is
  // a place, with {} for an open end. Cuts in another document need its
  // anchors, which the counter resolves in the background.
  struct Section {
    std::size_t first = 0;
    std::size_t last = 0;
    layout::ChapterPlace from;
    layout::ChapterPlace until;
    std::uint16_t fromEntry = UINT16_MAX;
    std::uint16_t untilEntry = UINT16_MAX;
    bool trimFirst = false;
    bool trimLast = false;
    bool operator==(const Section&) const noexcept = default;
  };
  std::optional<Section> SectionAt(layout::ChapterPlace place) const noexcept;
  // First or last entry in this document, in reading order. Used at
  // either end of a section that crosses documents.
  struct Boundary {
    layout::ChapterPlace place;
    std::uint16_t index = UINT16_MAX;
  };
  std::optional<Boundary> Edge(bool last) const noexcept;

 private:
  enum class State : std::uint8_t { kNone, kReading, kLookup, kOpening, kPlacing, kFound };

  // An entry of the contents: where its label and its id are in the
  // contents, which it is in the contents' order, where it is placed in the
  // chapter, and whether it was placed there or could not be placed.
  struct Entry {
    std::uint32_t labelAt = 0;
    std::uint16_t labelBytes = 0;
    std::uint16_t index = 0;
    std::uint8_t idBytes = 0;
    bool placed = false;
    layout::ChapterPlace place;
  };
  struct Placer;

  // Whether `one` comes before `other` in the order in which the latest at or
  // before a page titles it: by place, and at the same place as the class
  // comment says.
  static bool Earlier(const Entry& one, const Entry& other) noexcept;

  void ReadStep() noexcept;
  void LookupStep() noexcept;
  void OpenStep() noexcept;
  void PlaceStep() noexcept;
  // Begins the search for the id of `pending_`. Returns false if it cannot.
  bool Search() noexcept;
  // Adds `entry`, placed, to the window, or leaves it out.
  void Keep(const Entry& entry) noexcept;
  // Whether the window serves the page that begins at `place`.
  bool Covers(layout::ChapterPlace place) const noexcept;
  void Finish() noexcept;
  // The entry that gives the page that begins at `place` its title, or null.
  const Entry* TitleEntry(layout::ChapterPlace place) const noexcept;
  // The label of `entry`, or none for null.
  std::string_view Label(const Entry* entry) noexcept;

  // The members are in the order that wastes the least room between them.
  epub::Bundle* bundle_ = nullptr;
  core::BlockFile* file_ = nullptr;
  std::size_t chapter_ = 0;
  std::size_t entry_ = 0;  // The next entry of the contents to read,
  WorkspaceRegion* scratch_;
  core::Storage* storage_ = nullptr;
  const BookShelf* shelf_ = nullptr;
  WorkspacePtr<ContentsPlaces> places_;
  bool update_ = false;
  std::uint32_t key_ = 0;
  WorkspacePtr<Placer> placer_;  // and the reader that places the entries.
  // How many entries the window keeps at or before the page, and after it.
  std::size_t atOrBeforeCount_ = 0;
  std::size_t afterCount_ = 0;
  // The entry whose label is the title last read, and the title's length.
  const Entry* labelOf_ = nullptr;
  std::size_t labelBytes_ = 0;
  std::uint32_t at_ = 0;  // Where the next entry of the contents is.
  // The page that it finds the titles around, and the earliest place of an
  // entry after the page that the window left out.
  layout::ChapterPlace target_;
  layout::ChapterPlace firstLeftOut_;
  std::uint16_t firstLeftOutIndex_ = UINT16_MAX;
  Entry previous_;  // The entry for a page before all of the chapter's,
  Entry pending_;   // and the entry whose id is being searched for.
  epub::BundleChapter record_{};
  // The entries that the window keeps at or before the page, and after it.
  std::array<Entry, kEntriesBefore> atOrBefore_{};
  std::array<Entry, kEntriesAfter> after_{};
  std::uint16_t previousDocument_ = 0;  // The document that previous_ points into.
  std::size_t nextDocument_ = 0;
  bool nextHasStart_ = false;
  bool previousHasIds_ = false;
  bool previousHasSeveral_ = false;
  bool inherit_ = false;
  bool readingPrevious_ = false;
  bool hasStart_ = false;
  bool complete_ = false;
  State state_ = State::kNone;
  bool hasPrevious_ = false;
  bool cannotPlace_ = false;  // The reader could not be allocated or opened.
  // Whether the window left out entries at or before the page, and after it.
  bool leftOutBefore_ = false;
  bool leftOutAfter_ = false;
  std::array<char, kMostTitleBytes> label_{};  // The title last read.
  std::array<char, 255> id_{};                 // The id being searched for.
};

}  // namespace bn::reader
