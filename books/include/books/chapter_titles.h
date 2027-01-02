#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "books/workspace.h"
#include "core/block_file.h"
#include "core/storage.h"
#include "epub/bundle.h"
#include "layout/chapter_lines.h"

namespace bn::reader {

class BookShelf;
class ContentsPlaces;

// Finds the entry of the table of contents that titles a page, and the section
// of the book that the page belongs to. docs/page-chrome.md explains the rules
// for titles, and docs/section-pages.md explains sections.
//
// Call Begin() with a page's place, optionally UsePlaces(), and then Step()
// until it returns false. A chapter can have any number of entries, so the
// result covers only the pages around that place. Call Serves() before you use
// the result for another page, and Begin() again if it returns false.
//
// A step reads at most kEntriesPerStep entries of the contents, looks up or
// saves the place of one entry, or does one step of a segment reader. The
// search allocates the reader only if it needs a place that is not saved, and
// frees the reader at the end of the pass over the contents.
//
// If the chapter does not have an entry's id, the entry counts as an entry at
// the chapter's start. If only the start of the chapter is imported, that entry
// titles no page. If a read or the allocation of the reader fails, the search
// still ends, and Serves() then returns false for every page.
//
// Used by one task.
class ChapterTitles {
 public:
  // The most entries kept at or before the page's start, and after it.
  static constexpr std::size_t kEntriesBefore = 8;
  static constexpr std::size_t kEntriesAfter = 24;
  // The most entries of the contents that a step reads.
  static constexpr std::size_t kEntriesPerStep = 16;
  // The most ids to look for in one pass over the anchor pages, and the most
  // bytes of those ids. An id of the greatest length fits.
  static constexpr std::size_t kMostGathered = 48;
  static constexpr std::size_t kMostGatheredIdBytes = 640;
  // The most bytes of a title that TitleAt() reads. PageChrome checks that this
  // equals the size of the footer drawer's buffer for a title.
  static constexpr std::size_t kMostTitleBytes = 161;

  explicit ChapterTitles(WorkspaceRegion* scratch = nullptr) noexcept;
  ~ChapterTitles();
  ChapterTitles(const ChapterTitles&) = delete;
  ChapterTitles& operator=(const ChapterTitles&) = delete;

  // Begins the search for the entries around the page that begins at `place` in
  // `chapter`, whose record is `record`. `bundle` must stay open, and do no
  // other work, until Step() returns false or you call Forget(). `file` is the
  // bundle's file.
  //
  // A page before the chapter's first entry has the title of an entry in an
  // earlier document. To find the right entry there, the search may need the
  // ids of that document. Pass false for `inherit` if you need only the entries
  // of this chapter.
  void Begin(epub::Bundle& bundle, core::BlockFile& file, std::size_t chapter, const epub::BundleChapter& record,
             layout::ChapterPlace place, bool inherit = true) noexcept;
  // Uses the saved places of this search's entries (books/contents_places.h).
  // With `update`, the search finds every id in the chapter instead, and saves
  // the places. Only the importer does this. Call this after Begin().
  void UsePlaces(core::Storage& storage, const BookShelf& shelf, bool update = false) noexcept;
  // Does one step of the search. Returns false once the search is over.
  bool Step() noexcept;
  // Stops the search, frees the segment reader, and forgets the result.
  void Forget() noexcept;

  // Returns whether only the start of the chapter was imported when the search
  // began. Once the whole chapter is imported, call Begin() again.
  bool OfStart() const noexcept { return ofStart_; }
  // Returns whether the result covers the page that begins at `place` in
  // `chapter`. During the search, returns whether that page is the page passed
  // to Begin().
  bool Serves(std::size_t chapter, layout::ChapterPlace place) const noexcept;
  // Returns the title of the page that begins at `place`, or its first
  // kMostTitleBytes bytes. Returns an empty text if the page has no title, or
  // if the title cannot be read. Call Serves() first. The text is valid until
  // the next call. Reads the bundle unless the last call returned the same
  // entry's title.
  std::string_view TitleAt(layout::ChapterPlace place) noexcept;
  // Returns the number of that page's entry in the order of the contents, or
  // nothing if the page has no title.
  std::optional<std::size_t> EntryAt(layout::ChapterPlace place) const noexcept;

  // A section: the pages that one entry titles, or the untitled pages of one
  // document before its first entry. It extends from `from` in document `first`
  // to `until` in document `last`.
  //
  // `from` and `until` are places in the chapter of the search, and {} means
  // that the section reaches the document's start or end. `fromEntry` and
  // `untilEntry` are the entries at those places. If the section can begin or
  // end within another document, `trimFirst` or `trimLast` is true, and the
  // caller must find the place there with Edge().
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
  // Returns the section of the page that begins at `place`, or nothing if the
  // result does not cover that page.
  std::optional<Section> SectionAt(layout::ChapterPlace place) const noexcept;
  // The first or the last entry of the chapter in reading order. It is the
  // place where a section begins or ends in another document. To find it, begin
  // the search at the same end of that document.
  struct Boundary {
    layout::ChapterPlace place;
    std::uint16_t index = UINT16_MAX;
  };
  // Returns the last entry, or the first if `last` is false. Returns nothing if
  // the document has no entries or the search failed.
  std::optional<Boundary> Edge(bool last) const noexcept;

 private:
  enum class State : std::uint8_t {
    kNone,
    kReading,   // Read the contents.
    kLookup,    // Look up the saved place or collect the entry for a search.
    kOpening,   // Open the segment.
    kPlacing,   // Read an anchor page.
    kSaving,    // Save the places of the collected entries.
    kFlushing,  // Write the last group of places.
    kClosing,   // Close the cache before the importer returns the bundle.
    kFound,     // The search is complete.
  };

  // An entry of the contents: where its label is in the contents, the label's
  // length, its number, the length of its id, and its place. `placed` is false
  // if its id was not found, and `place` is then the chapter's start.
  struct Entry {
    std::uint32_t labelAt = 0;
    std::uint16_t labelBytes = 0;
    std::uint16_t index = 0;
    std::uint8_t idBytes = 0;
    bool placed = false;
    layout::ChapterPlace place;
  };
  struct Placer;

  // Returns whether `other` titles a page that begins at or after both entries.
  static bool Earlier(const Entry& one, const Entry& other) noexcept;

  void ReadStep() noexcept;
  void LookupStep() noexcept;
  void OpenStep() noexcept;
  void PlaceStep() noexcept;
  void SaveStep() noexcept;
  void OpenPlaces() noexcept;
  // Adds `pending_` to the entries whose ids to look for. Returns false if
  // there is no room. The caller must then find the gathered ids first.
  bool Gather() noexcept;
  // Begins looking for the gathered ids. Opens the segment if it is not open.
  void BeginPlacing() noexcept;
  // Begins reading the next anchor page. Ends the pass if every id is found, or
  // if there is no other page.
  void NextPage() noexcept;
  // Compares the ids of the anchor page with the gathered ids.
  void PlaceFromPage() noexcept;
  // Ends the pass, and begins saving the places if UsePlaces() requested it.
  void EndPlacing() noexcept;
  // Adds the gathered entries to the window, and returns to reading the
  // contents.
  void KeepGathered() noexcept;
  // Records that the segment cannot be opened, so no id can be found.
  void CannotPlace() noexcept;
  // Adds `entry` to the window if it is near enough to the page.
  void Keep(const Entry& entry) noexcept;
  // Returns whether the window decides the title of the page at `place`.
  bool Covers(layout::ChapterPlace place) const noexcept;
  void Finish() noexcept;
  // Returns the entry that titles the page at `place`, or null.
  const Entry* TitleEntry(layout::ChapterPlace place) const noexcept;
  // Reads the label of `entry`. Returns an empty text for null.
  std::string_view Label(const Entry* entry) noexcept;

  // The members are in an order that needs little padding.
  epub::Bundle* bundle_ = nullptr;
  core::BlockFile* file_ = nullptr;
  std::size_t chapter_ = 0;
  std::size_t entry_ = 0;  // The next entry of the contents to read.
  WorkspaceRegion* scratch_;
  core::Storage* storage_ = nullptr;
  const BookShelf* shelf_ = nullptr;
  WorkspacePtr<ContentsPlaces> places_;
  bool update_ = false;
  std::uint32_t key_ = 0;
  WorkspacePtr<Placer> placer_;  // Exists only while there are ids to find.
  // The number of entries in atOrBefore_ and after_.
  std::size_t atOrBeforeCount_ = 0;
  std::size_t afterCount_ = 0;
  // The entry whose title label_ holds, and the title's length.
  const Entry* labelOf_ = nullptr;
  std::size_t labelBytes_ = 0;
  std::uint32_t at_ = 0;  // The offset of the next entry in the contents table.
  // The start of the page that the search is for, and the earliest entry after
  // that page that is not in the window.
  layout::ChapterPlace target_;
  layout::ChapterPlace firstLeftOut_;
  std::uint16_t firstLeftOutIndex_ = UINT16_MAX;
  Entry previous_;  // Titles a page before the chapter's first entry.
  Entry pending_;   // The entry that LookupStep() works on.
  epub::BundleChapter record_{};
  // The window: the last entries at or before the page, and the first after it.
  std::array<Entry, kEntriesBefore> atOrBefore_{};
  std::array<Entry, kEntriesAfter> after_{};
  std::uint16_t previousDocument_ = 0;  // The document that previous_ points into.
  // The next document with entries, or the number of documents if there is
  // none, and whether one of its entries has no id.
  std::size_t nextDocument_ = 0;
  bool nextHasStart_ = false;
  // Whether an entry of the previous document has an id, and whether that
  // document has more than one entry.
  bool previousHasIds_ = false;
  bool previousHasSeveral_ = false;
  bool inherit_ = false;
  bool ofStart_ = false;
  bool readingPrevious_ = false;  // Whether this is the second pass, over the previous document.
  bool hasStart_ = false;         // Whether an entry is at the chapter's start.
  bool complete_ = false;         // Whether every read has succeeded.
  State state_ = State::kNone;
  bool hasPrevious_ = false;
  bool cannotPlace_ = false;  // Whether allocating the placer or opening the segment failed.
  // Whether the chapter has entries before the window, and after it.
  bool leftOutBefore_ = false;
  bool leftOutAfter_ = false;
  std::array<char, kMostTitleBytes> label_{};
};

}  // namespace bn::reader
