#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

// Choosing which lines go on a page.
//
// Breaking a paragraph into lines does not depend on where a page ends, so a
// chapter is one run of lines whatever pages they fall on. A page is then
// identified by its first line, and choosing pages is only a matter of how
// many lines fit. That can be done from either end. Going forward,
// PageFromTop fills a page down from its first line. Going back to a page
// that has not been laid out before, PageFromBottom fills it up from its
// last line, which is the line above the first line of the page being left.
// And where a chapter is entered at some line in the middle of it,
// PageHolding begins the page that shows that line with the line itself, or
// a little above it.
//
// Nothing here knows what a line holds. A line is a height, the gap that
// belongs between it and the line before, and whether a page may end
// between those two lines, may not, or has to.
//
//   - The gap before a line counts only while the line before is on the
//     same page. The chooser leaves it out above the first line of a page.
//     The one exception is a line that starts a page whatever comes before
//     it (the first line of a chapter, or one after a break that the book
//     requests): there the gap is the space that the book specifies above that
//     line, and the chooser keeps it.
//   - A line kept with the one before it does not begin a page, and the line
//     before it does not end one. Where the lines kept together are more
//     than a page can hold, the chooser cannot keep them together, and the
//     page ends, or begins, where it is full.
//   - A line that starts a page always begins one. Nothing above it is on
//     its page, whether or not the line is kept with the one above it.
//   - A line taller than the page has a page to itself.
//
// Both ways of filling follow the same rules. So a page filled up to where a
// page filled down ends holds that page's lines, and perhaps more lines
// above them. The exception is where the first of those lines should not
// have begun a page: then the page filled up may begin lower.

namespace bn::layout {

// How starting a page has gone.
enum class PageStatus : std::uint8_t {
  kOk = 0,
  kNotStarted,  // Begin() has not been called.
  kNoMemory,    // Fewer entries than PageFromBottom::kMinEntries.
  kBadHeight,   // A page of no height.
};

// The name of a status, for diagnostics: "ok", "not started", ...
const char* PageStatusName(PageStatus status) noexcept;

// One line, as far as choosing pages goes. Heights and gaps are whole
// numbers in whatever unit the page's height is in.
struct PageLine {
  std::uint16_t height = 0;
  // The space between this line and the one before it.
  std::uint16_t gapBefore = 0;
  // No page ends between the line before and this one, unless the chooser
  // cannot avoid it.
  bool keepWithPrevious = false;
  // This line begins a page, whatever is above it.
  bool startsPage = false;
  // Whatever the caller identifies the line by, such as where its text
  // begins. The chooser returns it for the line that a page filled up
  // begins with.
  std::uint32_t tag = 0;
};

// Fills a page down from its first line.
//
// The caller offers lines in order, starting with the page's first line,
// until PageFromTop rejects one. The page is then the first Lines() of the
// lines offered, which can be fewer than it accepted: lines that are kept
// together and do not all fit move to the next page together. The next page
// begins with the line after the last one on this page.
//
// Each call does a fixed amount of work. Used by one task.
class PageFromTop final {
 public:
  // Starts a page `height` high.
  [[nodiscard]] PageStatus Begin(std::uint16_t height) noexcept;

  // Offers the next line. Returns true if the line goes on the page, as far
  // as is known so far, and false if the page is over, after which it
  // accepts no more lines. Returns false before Begin().
  [[nodiscard]] bool Add(const PageLine& line) noexcept;

  // How the last Begin() went.
  PageStatus Status() const noexcept { return status_; }
  // How many of the lines offered are on the page.
  std::uint32_t Lines() const noexcept { return lines_; }
  // How far down those lines reach: from the top of the page to the bottom
  // of the last of them.
  std::uint32_t Height() const noexcept { return height_; }
  // Where the line last accepted begins, measured down from the top of the
  // page.
  std::uint32_t Top() const noexcept { return top_; }
  // A line has been rejected, so the page is settled.
  bool Over() const noexcept { return over_; }
  // The page holds one line, and that line is taller than the page.
  bool TooTall() const noexcept { return tooTall_; }

 private:
  PageStatus status_ = PageStatus::kNotStarted;
  bool over_ = false;
  bool tooTall_ = false;
  std::uint16_t pageHeight_ = 0;
  std::uint32_t lines_ = 0;
  std::uint32_t height_ = 0;
  std::uint32_t top_ = 0;
  // The latest place among the accepted lines where the page could end: how
  // many lines are above it, and how far down they reach. Zero lines if
  // there is no such place.
  std::uint32_t endLines_ = 0;
  std::uint32_t endHeight_ = 0;
};

// Fills a page up from its last line.
//
// The caller can find the lines above a page only by breaking their
// paragraphs from the start, so it cannot offer them from the bottom up one
// at a time. It offers them a block at a time instead: first the block whose
// last line is the page's last, then the block above it, and so on up, with
// the lines of each block in their own order from its first. EndBlock()
// reports when no more are wanted. A block here is whatever unit the caller
// reads lines in, usually a paragraph. Where the page's last line is in the
// middle of a block, the caller passes only the lines down to it.
//
// The page ends where the caller specifies. PageFromBottom does not fill it
// from below: the page begins with the highest line that lets everything down
// to its last line fit, or, where that line may not begin a page, with the
// first line below it that may.
//
// PageFromBottom does not hold a long block. It remembers only the lines
// that could still be the page's first, in entries that the caller
// provides, twelve bytes each: one for each line of the current block that
// would fit on the page as things stand. With fewer entries than a page has
// lines, the page holds only the lines that there were entries for, and
// reports that (CutShort()).
//
// One call visits no more entries than the caller provided. Used by one task.
class PageFromBottom final {
 public:
  // A line that could still be the page's first. Only PageFromBottom uses
  // its fields: the caller only provides an array of them.
  struct Entry {
    std::uint32_t top = 0;  // Where it begins, counted down its block.
    std::uint32_t tag = 0;
    std::uint16_t gap = 0;  // The gap before it.
    std::uint8_t flags = 0;
  };

  // The fewest entries it will work with, and enough for any ordinary page:
  // one for each line that could be on a page.
  static constexpr std::size_t kMinEntries = 8;
  static constexpr std::size_t kUsualEntries = 128;

  // `entries` is this class's working memory, which the caller provides.
  explicit PageFromBottom(std::span<Entry> entries) noexcept;

  PageFromBottom(const PageFromBottom&) = delete;
  PageFromBottom& operator=(const PageFromBottom&) = delete;
  ~PageFromBottom() = default;

  // Starts a page `height` high, which ends where the first block given
  // ends.
  [[nodiscard]] PageStatus Begin(std::uint16_t height) noexcept;

  // The caller passes a block's lines with these, in order. These three do
  // nothing before Begin() and after the page's first line is found.
  void BeginBlock() noexcept;
  void Add(const PageLine& line) noexcept;
  // Ends the block. Returns true if the page's first line is found and no
  // more blocks are wanted, and false if the block above is wanted. If there
  // is no block above, the page is what has been found so far.
  [[nodiscard]] bool EndBlock() noexcept;

  // How the last Begin() went.
  PageStatus Status() const noexcept { return status_; }

  // What has been found, as of the last block that ended.

  // The page holds a line.
  bool Found() const noexcept { return Chosen().lines != 0; }
  // The tag of the page's first line, and which of the blocks passed holds
  // that line: 0 for the first block passed, 1 for the block passed after
  // it, which is the block above it, and so on. A block with no lines
  // counts like any other.
  std::uint32_t FirstTag() const noexcept { return Chosen().tag; }
  std::uint32_t FirstBlock() const noexcept { return Chosen().block; }
  // How many lines are on the page, and how far down they reach: from the
  // top of the page to the bottom of the last.
  std::uint32_t Lines() const noexcept { return Chosen().lines; }
  std::uint32_t Height() const noexcept { return Chosen().height; }
  // The page begins with a line that starts a page, where filling stopped, so
  // the page may have room to spare below its last line. A caller that wants
  // such a page full fills it down from that line instead.
  bool AtPageStart() const noexcept { return Chosen().starts; }
  // The page holds one line, and that line is taller than the page.
  bool TooTall() const noexcept { return tooTall_; }
  // The entries ran out, so the page may hold fewer lines than would fit.
  bool CutShort() const noexcept { return cutShort_; }

 private:
  // A line the page could begin with, and what the page would then be.
  struct Start {
    std::uint32_t tag = 0;
    std::uint32_t block = 0;  // Which of the blocks given it is in.
    std::uint32_t lines = 0;  // None if there is no such line.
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
  Start highest_;             // The highest line that fits, and the page from it down.
  Start mayBegin_;            // The highest that fits and may begin a page.
  std::uint16_t topGap_ = 0;  // The gap before the highest line.

  // The block being passed. Its entries are the lines that fit so far, in
  // order, in a ring buffer.
  bool inBlock_ = false;
  bool cut_ = false;      // A line of it does not fit, or may not be on the page, so the block above is not wanted.
  std::size_t head_ = 0;  // The oldest entry.
  std::size_t size_ = 0;  // How many there are.
  std::uint32_t blockLines_ = 0;
  std::uint32_t bottom_ = 0;  // Where the last line passed ends, counted down the block.
  std::int32_t room_ = 0;     // How much height the lines of this block may occupy. Negative if there is no room.
  PageLine last_;             // The last line passed.
};

// Finds where the page that shows a given line begins, when a chapter is
// entered at that line and not at a page already known.
//
// That is the line itself, if a page may begin with it. If it is kept with
// the line before, the page begins with the nearest line above it that a
// page may begin with, so that lines kept together are shown together. If
// that line is so far up that the requested line would not be on its page,
// the page begins with the requested line after all.
//
// The caller passes lines as it does to PageFromBottom: the block that holds
// the line, from its first line down to the line itself, then the block
// above, and so on up, until EndBlock() reports that no more are wanted. The
// first block is nearly always enough.
//
// Each call does a fixed amount of work. Used by one task.
class PageHolding final {
 public:
  // The page is `height` high.
  [[nodiscard]] PageStatus Begin(std::uint16_t height) noexcept;

  // The caller passes a block's lines with these, in order. These three do
  // nothing before Begin() and after the page's first line is found.
  void BeginBlock() noexcept;
  void Add(const PageLine& line) noexcept;
  // Ends the block. Returns true if the page's first line is found and no
  // more blocks are wanted, and false if the block above is wanted. If there
  // is no block above, the page begins with the highest line passed.
  [[nodiscard]] bool EndBlock() noexcept;

  // How the last Begin() went.
  PageStatus Status() const noexcept { return status_; }
  // The caller has passed a line.
  bool Found() const noexcept { return Chosen().lines != 0; }
  // The tag of the page's first line, and which of the blocks passed holds
  // that line, counted as PageFromBottom counts them.
  std::uint32_t FirstTag() const noexcept { return Chosen().tag; }
  std::uint32_t FirstBlock() const noexcept { return Chosen().block; }
  // How many lines there are from that one to the requested line, counting
  // both, and how far down they reach.
  std::uint32_t Lines() const noexcept { return Chosen().lines; }
  std::uint32_t Height() const noexcept { return Chosen().height; }

 private:
  // A line the page could begin with, and what is on the page from it down
  // to the requested line.
  struct Start {
    std::uint32_t tag = 0;
    std::uint32_t block = 0;  // Which of the blocks given it is in.
    std::uint32_t lines = 0;  // None if there is no such line.
    std::uint32_t height = 0;
  };

  const Start& Chosen() const noexcept { return done_ ? chosen_ : highest_; }

  PageStatus status_ = PageStatus::kNotStarted;
  bool done_ = false;
  std::uint16_t pageHeight_ = 0;
  std::uint32_t blocksEnded_ = 0;
  Start asked_;    // The requested line, by itself.
  Start highest_;  // The highest line passed in the blocks that have ended.
  Start chosen_;
  std::uint16_t topGap_ = 0;  // The gap before the highest line.

  // The block being passed. PageHolding stops adding up its heights at a
  // height far greater than any page's: past that, it only matters that the
  // sum is too much.
  bool inBlock_ = false;
  std::uint32_t blockLines_ = 0;
  std::uint32_t blockHeight_ = 0;  // The height of its lines so far.
  std::uint32_t firstTag_ = 0;     // Its first line,
  std::uint16_t firstGap_ = 0;     // and the gap before that.
  bool mayBegin_ = false;          // A page may begin with one of its lines. For the lowest such line:
  std::uint32_t beginTag_ = 0;     // its tag,
  std::uint32_t beginLine_ = 0;    // how many lines of the block are above it,
  std::uint32_t sinceBegin_ = 0;   // and the height of the lines from it down.
  PageLine last_;                  // The last line passed.
};

}  // namespace bn::layout
