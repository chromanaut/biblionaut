#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

// Classes that choose which lines go on a page. PageFromTop fills a page down
// from its first line, PageFromBottom fills a page up from its last line, and
// PageHolding finds where the page that shows a given line begins. They do not
// see any text: the caller describes each line with a PageLine. All three apply
// the same rules about gaps, lines kept together, and lines that must begin a
// page. docs/page-chooser.md explains the rules.

namespace bn::layout {

// The result of Begin().
enum class PageStatus : std::uint8_t {
  kOk = 0,
  kNotStarted,  // Begin() has not been called.
  kNoMemory,    // Fewer entries than PageFromBottom::kMinEntries.
  kBadHeight,   // A page of no height.
};

// The name of a status, for diagnostics: "ok", "not started", ...
const char* PageStatusName(PageStatus status) noexcept;

// A line, as the caller describes it to the page chooser. Heights and gaps are
// in the unit of the page's height.
struct PageLine {
  std::uint16_t height = 0;
  // The space between this line and the previous line. It counts only if the
  // previous line is on the same page, or if startsPage is true.
  std::uint16_t gapBefore = 0;
  // No page ends between the previous line and this line, unless the lines kept
  // together need more than a page.
  bool keepWithPrevious = false;
  // This line always begins a page, even if it is also kept with the previous
  // line.
  bool startsPage = false;
  // A number by which the caller recognizes the line, such as the place where
  // its text begins. PageFromBottom and PageHolding return the tag of the
  // page's first line.
  std::uint32_t tag = 0;
};

// Fills a page down from its first line.
//
// Call Begin(), and then Add() for each line from the page's first line on,
// until Add() returns false or no line is left. The page is then the first
// Lines() of those lines. That can be fewer than Add() accepted, because lines
// that are kept together and do not all fit move to the next page together.
//
// Each call does a fixed amount of work. Used by one task.
class PageFromTop final {
 public:
  // Starts a page `height` high, and discards the previous page.
  [[nodiscard]] PageStatus Begin(std::uint16_t height) noexcept;

  // Offers the next line. Returns false if the page is over, and then rejects
  // every further line. Also returns false before Begin().
  [[nodiscard]] bool Add(const PageLine& line) noexcept;

  // The result of the last Begin().
  PageStatus Status() const noexcept { return status_; }
  // How many of the lines offered are on the page.
  std::uint32_t Lines() const noexcept { return lines_; }
  // The distance from the top of the page to the bottom of its last line.
  std::uint32_t Height() const noexcept { return height_; }
  // The distance from the top of the page to the top of the line that Add()
  // accepted last.
  std::uint32_t Top() const noexcept { return top_; }
  // Returns whether Add() has rejected a line. The page is then final.
  bool Over() const noexcept { return over_; }
  // Returns whether the page's first line is taller than the page, counting the
  // gap above a line that starts a page. The page then holds only that line.
  bool TooTall() const noexcept { return tooTall_; }

 private:
  PageStatus status_ = PageStatus::kNotStarted;
  bool over_ = false;
  bool tooTall_ = false;
  std::uint16_t pageHeight_ = 0;
  std::uint32_t lines_ = 0;
  std::uint32_t height_ = 0;
  std::uint32_t top_ = 0;
  // The last place among the accepted lines where the page may end: the number
  // of lines above it, and their height. 0 lines if there is no such place.
  std::uint32_t endLines_ = 0;
  std::uint32_t endHeight_ = 0;
};

// Fills a page up from its last line.
//
// The caller passes lines a block at a time, where a block is the unit in which
// the caller lays out lines, usually a paragraph. First comes the block that
// holds the page's last line, only down to that line. Then comes each block
// above it, until EndBlock() returns true or no block is left. For each block,
// call BeginBlock(), then Add() for its lines from the first to the last, and
// then EndBlock().
//
// The page begins with the highest line from which everything down to the last
// line fits. If that line may not begin a page, the page begins with the first
// line below it that may.
//
// PageFromBottom stores one entry for each line of the current block with which
// the page could still begin. If the entries run out, the page may begin lower
// than it could, and CutShort() returns true.
//
// A call visits at most as many entries as the caller provided. Used by one
// task.
class PageFromBottom final {
 public:
  // A line with which the page could still begin. The caller only provides an
  // array of entries, and does not use their fields.
  struct Entry {
    // The distance from the top of the block to the top of the line, or to the
    // top of the gap above the line if the line starts a page.
    std::uint32_t top = 0;
    std::uint32_t tag = 0;
    std::uint16_t gap = 0;  // The gap above it.
    std::uint8_t flags = 0;
  };

  // The fewest entries that Begin() accepts, and enough for any ordinary page,
  // which needs at most one for each of its lines.
  static constexpr std::size_t kMinEntries = 8;
  static constexpr std::size_t kUsualEntries = 128;

  // `entries` is working memory, which must outlast this object.
  explicit PageFromBottom(std::span<Entry> entries) noexcept;

  PageFromBottom(const PageFromBottom&) = delete;
  PageFromBottom& operator=(const PageFromBottom&) = delete;
  ~PageFromBottom() = default;

  // Starts a page `height` high, which ends with the last line of the first
  // block passed. Discards the previous page.
  [[nodiscard]] PageStatus Begin(std::uint16_t height) noexcept;

  // These do nothing before Begin(), and after EndBlock() has returned true.
  void BeginBlock() noexcept;
  void Add(const PageLine& line) noexcept;
  // Ends the block. Returns false if the page needs the block above, and true
  // if the page is final. If there is no block above, the page is what the
  // functions below return.
  [[nodiscard]] bool EndBlock() noexcept;

  // The result of the last Begin().
  PageStatus Status() const noexcept { return status_; }

  // The functions below describe the page as of the last block that ended.

  // Returns whether the page holds a line.
  bool Found() const noexcept { return Chosen().lines != 0; }
  // The tag of the page's first line.
  std::uint32_t FirstTag() const noexcept { return Chosen().tag; }
  // The block that holds the page's first line: 0 for the first block passed, 1
  // for the second, and so on. Blocks with no lines count too.
  std::uint32_t FirstBlock() const noexcept { return Chosen().block; }
  std::uint32_t Lines() const noexcept { return Chosen().lines; }
  // The distance from the top of the page to the bottom of its last line.
  std::uint32_t Height() const noexcept { return Chosen().height; }
  // Returns whether the page begins with a line that starts a page. The page
  // may then have room left below its last line. To get a full page, fill one
  // down from that line.
  bool AtPageStart() const noexcept { return Chosen().starts; }
  // Returns whether the page's last line is taller than the page, counting the
  // gap above a line that starts a page. The page then holds only that line.
  bool TooTall() const noexcept { return tooTall_; }
  // Returns whether the entries ran out. The page may then hold fewer lines
  // than would fit.
  bool CutShort() const noexcept { return cutShort_; }

 private:
  // A line with which the page could begin, and the page from it down.
  struct Start {
    std::uint32_t tag = 0;
    std::uint32_t block = 0;  // As FirstBlock() counts.
    std::uint32_t lines = 0;  // 0 if there is no such line.
    std::uint32_t height = 0;
    bool starts = false;
  };

  const Start& Chosen() const noexcept { return mayBegin_.lines != 0 ? mayBegin_ : highest_; }
  Entry& At(std::size_t n) noexcept { return entries_[(head_ + n) % entries_.size()]; }
  void DropOldest() noexcept;

  std::span<Entry> entries_;
  PageStatus status_ = PageStatus::kNotStarted;
  bool done_ = false;
  bool tooTall_ = false;
  bool cutShort_ = false;
  std::uint16_t pageHeight_ = 0;
  std::uint32_t blocksEnded_ = 0;

  // The lines accepted from the blocks that have ended.
  Start highest_;             // The highest line that fits.
  Start mayBegin_;            // The highest line that fits and may begin a page.
  std::uint16_t topGap_ = 0;  // The gap above the highest line.

  // The current block. Its entries are a ring buffer of the lines that fit so
  // far, in order.
  bool inBlock_ = false;
  bool cut_ = false;      // Whether the page leaves out a line of the block. The page is then final.
  std::size_t head_ = 0;  // The oldest entry.
  std::size_t size_ = 0;  // The number of entries.
  std::uint32_t blockLines_ = 0;
  std::uint32_t bottom_ = 0;  // The distance from the top of the block to the bottom of its last line so far.
  std::int32_t room_ = 0;     // The height that the lines of this block may occupy. Negative if there is no room.
  PageLine last_;             // The last line passed.
};

// Finds where the page that shows a requested line begins, when the reader
// enters a chapter at that line.
//
// The page begins with the requested line if a page may begin there, and
// otherwise with the nearest line above it that may begin a page. If the
// requested line would then not fit on the page, the page begins with the
// requested line.
//
// The caller passes blocks as it does to PageFromBottom. First comes the block
// that holds the requested line, only down to that line. Then comes each block
// above it, until EndBlock() returns true or no block is left. The first block
// is nearly always enough.
//
// Each call does a fixed amount of work. Used by one task.
class PageHolding final {
 public:
  // Starts a search for a page `height` high, and discards the previous result.
  [[nodiscard]] PageStatus Begin(std::uint16_t height) noexcept;

  // These do nothing before Begin(), and after EndBlock() has returned true.
  void BeginBlock() noexcept;
  void Add(const PageLine& line) noexcept;
  // Ends the block. Returns true if the page's first line is found, and false
  // if the block above is needed. If there is no block above, the page begins
  // with the highest line passed.
  [[nodiscard]] bool EndBlock() noexcept;

  // The result of the last Begin().
  PageStatus Status() const noexcept { return status_; }
  // Returns whether a block that has a line has ended.
  bool Found() const noexcept { return Chosen().lines != 0; }
  // The tag of the page's first line, and the block that holds it, counted as
  // PageFromBottom::FirstBlock() counts.
  std::uint32_t FirstTag() const noexcept { return Chosen().tag; }
  std::uint32_t FirstBlock() const noexcept { return Chosen().block; }
  // The number of lines from the page's first line to the requested line, both
  // included, and their height.
  std::uint32_t Lines() const noexcept { return Chosen().lines; }
  std::uint32_t Height() const noexcept { return Chosen().height; }

 private:
  // A line with which the page could begin, and the lines from it down to the
  // requested line.
  struct Start {
    std::uint32_t tag = 0;
    std::uint32_t block = 0;  // As FirstBlock() counts.
    std::uint32_t lines = 0;  // 0 if there is no such line.
    std::uint32_t height = 0;
  };

  const Start& Chosen() const noexcept { return done_ ? chosen_ : highest_; }

  PageStatus status_ = PageStatus::kNotStarted;
  bool done_ = false;
  std::uint16_t pageHeight_ = 0;
  std::uint32_t blocksEnded_ = 0;
  Start asked_;    // The requested line alone.
  Start highest_;  // The highest line of the blocks that have ended.
  Start chosen_;
  std::uint16_t topGap_ = 0;  // The gap above the highest line.

  // The current block. The sums of its heights stop at kFarTooHigh.
  bool inBlock_ = false;
  std::uint32_t blockLines_ = 0;
  std::uint32_t blockHeight_ = 0;
  std::uint32_t firstTag_ = 0;  // The tag of its first line.
  std::uint16_t firstGap_ = 0;  // The gap above its first line.
  // Whether a page may begin with one of its lines. The next three describe the
  // lowest such line.
  bool mayBegin_ = false;
  std::uint32_t beginTag_ = 0;
  std::uint32_t beginLine_ = 0;   // The number of lines of the block above it.
  std::uint32_t sinceBegin_ = 0;  // The height of the lines from it down.
  PageLine last_;                 // The last line passed.
};

}  // namespace bn::layout
