#include "checks/book_check.h"

#include <algorithm>
#include <cstring>
#include <expected>
#include <new>

#include "added.h"
#include "app/app.h"
#include "books/trace_ids.h"
#include "checks/setup.h"
#include "core/checksum.h"
#include "core/fixed_text.h"
#include "core/log_line.h"
#include "core/metrics.h"
#include "core/trace.h"
#include "epub/book_files.h"
#include "epub/book_path.h"
#include "epub/css.h"
#include "epub/css_rules.h"
#include "epub/sheets_digest.h"

namespace bn::checks {

namespace {

using core::StorageStatus;
using epub::ZipStatus;

// 1 if the last run passed, 0 if it failed.
core::Gauge bookCheck{"book_check"};
// The number of books that the last run found.
core::Gauge bookCheckBooks{"book_check_books"};
// The processor's speed in the last run, in KB (1024 bytes) per second, without
// storage's time. The first is for inflating and checksumming together, counted
// in the bytes that the inflater produced, and the second is for the checksum
// alone.
core::Gauge inflateKbPerSecond{"inflate_kb_per_s"};
core::Gauge checksumKbPerSecond{"checksum_kb_per_s"};
// The speed of parsing XML, counted in the bytes that the check gave the
// parser. The time includes the check's own counting and checksumming of the
// events.
core::Gauge xmlKbPerSecond{"xml_kb_per_s"};
// The most memory that one book's table of rules used in the last run, in
// bytes.
core::Gauge cssTableBytes{"css_table_bytes"};

// The number of times that each step checksums the chunk.
constexpr std::size_t kChecksumRoundsPerStep = 16;
constexpr std::size_t kChecksumRounds = BookCheck::kChecksumBytes / BookCheck::kChunkBytes;

// Adds "card ... ; inflating ... ; total ... ms." to `line`.
void AddTimes(core::LogLine& line, const BookCheck::Figures& figures) noexcept {
  line.Text("card ")
      .Number(figures.storageUs / 1000)
      .Text(" ms for ")
      .Count(figures.reads, " read of ", " reads of ")
      .Number(figures.readBytes)
      .Text(" bytes (")
      .Number(core::KbPerSecond(figures.readBytes, figures.storageUs))
      .Text(" KB/s); inflating ")
      .Number(figures.inflateUs / 1000)
      .Text(" ms: ")
      .Number(figures.inflatedIn)
      .Text(" bytes in (")
      .Number(core::KbPerSecond(figures.inflatedIn, figures.inflateUs))
      .Text(" KB/s), ")
      .Number(figures.inflatedOut)
      .Text(" out (")
      .Number(core::KbPerSecond(figures.inflatedOut, figures.inflateUs))
      .Text(" KB/s); total ")
      .Number(figures.workUs / 1000)
      .Text(" ms.");
}

// Adds "XML: ... documents, ..." to `line`. For one book, pass the checksum of
// what the parser found. For all books, pass null: the line then reports how
// many bytes the check checksummed, and AddXmlMemory() reports the memory.
void AddXml(core::LogLine& line, const BookCheck::Figures& figures, const std::uint32_t* checksum) noexcept {
  line.Text("XML: ")
      .Count(figures.xmlDocuments, " document, ", " documents, ")
      .Number(figures.xmlBytes)
      .Text(" bytes, ")
      .Count(figures.xmlEvents, " event", " events");
  if (checksum != nullptr) {
    line.Text(", checksum ").Hex8(*checksum);
  }
  line.Text("; parsing ")
      .Number(figures.xmlUs / 1000)
      .Text(" ms (")
      .Number(core::KbPerSecond(figures.xmlBytes, figures.xmlUs))
      .Text(" KB/s); ");
  if (checksum != nullptr) {
    line.Text("most memory ").Number(figures.xmlMostMemory);
  } else {
    line.Number(figures.xmlEventBytes).Text(" bytes of events checksummed");
  }
  line.Text(".");
  if (figures.xmlNotXml != 0) {
    line.Text(" Not XML: ").Number(figures.xmlNotXml).Text(".");
  }
  if (figures.xmlRefused != 0) {
    line.Text(" Out of memory: ").Number(figures.xmlRefused).Text(".");
  }
}

// Adds "XML: ... tokens shortened to ...", the count that `bn-xml` also prints.
void AddShortened(core::LogLine& line, const BookCheck::Figures& figures) noexcept {
  line.Text("XML: ")
      .Count(figures.xmlShortened, " token", " tokens")
      .Text(" shortened to the ")
      .Number(epub::XmlParser::MostTokenBytesFor(BookCheck::kXmlMemoryBytes))
      .Text(" bytes that the parser's memory has room for.");
}

// Adds how much of its memory the parser used for the documents.
void AddXmlMemory(core::LogLine& line, const BookCheck::Figures& figures) noexcept {
  line.Text("XML memory: the most a document used ")
      .Number(figures.xmlMostMemory)
      .Text(" bytes; documents over 8 KB: ")
      .Number(figures.xmlOver8K)
      .Text(", over 12 KB: ")
      .Number(figures.xmlOver12K)
      .Text(", over 16 KB: ")
      .Number(figures.xmlOver16K)
      .Text(".");
}

// Adds "... ms: card ... ms for ... reads of ... bytes" to `line`.
void AddCost(core::LogLine& line, std::uint64_t allUs, std::uint64_t storageUs, std::uint32_t reads,
             std::uint64_t readBytes) noexcept {
  line.Number(allUs / 1000)
      .Text(" ms: card ")
      .Number(storageUs / 1000)
      .Text(" ms for ")
      .Count(reads, " read of ", " reads of ")
      .Number(readBytes)
      .Text(" bytes");
}

void AddPackageCost(core::LogLine& line, const BookCheck::Figures& figures) noexcept {
  AddCost(line, figures.packageUs, figures.packageStorageUs, figures.packageReads, figures.packageReadBytes);
}

void AddTocCost(core::LogLine& line, const BookCheck::Figures& figures) noexcept {
  AddCost(line, figures.tocUs, figures.tocStorageUs, figures.tocReads, figures.tocReadBytes);
}

void AddStylesCost(core::LogLine& line, const BookCheck::Figures& figures) noexcept {
  AddCost(line, figures.stylesUs, figures.stylesStorageUs, figures.stylesReads, figures.stylesReadBytes);
}

// Adds "... sheets given, ... read, ... with rules of their own" to `line`.
void AddStylesCounts(core::LogLine& line, const BookCheck::Figures& figures) noexcept {
  line.Count(figures.stylesGiven, " sheet given, ", " sheets given, ")
      .Number(figures.stylesRead)
      .Text(" read, ")
      .Number(figures.stylesOwn)
      .Text(figures.stylesOwn == 1 ? " with rules of its own" : " with rules of their own");
}

// Adds the problems with the documents and with the table of rules, if there
// are any.
void AddStylesAmiss(core::LogLine& line, const BookCheck::Figures& figures) noexcept {
  if (figures.stylesUnopened != 0) {
    line.Text(" Not opened: ").Number(figures.stylesUnopened).Text(".");
  }
  if (figures.stylesAbsent != 0) {
    line.Text(" Not in the book: ").Number(figures.stylesAbsent).Text(".");
  }
  if (figures.stylesRulesLeftOut != 0) {
    line.Text(" Rules that did not fit in the table: ").Number(figures.stylesRulesLeftOut).Text(".");
  }
}

// Sends a line with the count for each kind of thing that the check left out
// while it found the sheets. `begin` writes the start of each line, which names
// the book or the whole run.
template <typename Begin>
void SendStylesLeftOut(core::TraceStream& stream, const BookCheck::Figures& figures, Begin begin) noexcept {
  for (std::size_t kind = 0; kind < figures.stylesLeftOut.size(); ++kind) {
    if (figures.stylesLeftOut[kind] == 0) {
      continue;
    }
    core::LogLine line;
    begin(line);
    line.Text("styles: left out ")
        .Number(figures.stylesLeftOut[kind])
        .Text(": ")
        .Text(epub::SheetLeftOutName(static_cast<epub::SheetLeftOut>(kind)))
        .Text(".");
    (void)stream.SendText(line.View());
  }
}

// Adds a name from the book's package to `line`, in quotation marks. If the
// name is longer than `Room` bytes, cuts it after a whole character and adds
// "...". Adds "no title" or similar if the book has no such name.
template <std::size_t Room>
void AddName(core::LogLine& line, std::string_view what, std::string_view name) noexcept {
  if (name.empty()) {
    line.Text("no ").Text(what);
    return;
  }
  core::FixedText<Room> shown;
  shown.Append(name);
  line.Text(what).Text(" \"").Text(shown.View()).Text(shown.Truncated() ? "...\"" : "\"");
}

void Add(BookCheck::Figures& total, const BookCheck::Figures& book) noexcept {
  total.entries += book.entries;
  total.failedEntries += book.failedEntries;
  total.bytesOut += book.bytesOut;
  total.bytesIn += book.bytesIn;
  total.inflatedOut += book.inflatedOut;
  total.inflatedIn += book.inflatedIn;
  total.reads += book.reads;
  total.readBytes += book.readBytes;
  total.storageUs += book.storageUs;
  total.inflateUs += book.inflateUs;
  total.workUs += book.workUs;
  total.xmlDocuments += book.xmlDocuments;
  total.xmlNotXml += book.xmlNotXml;
  total.xmlRefused += book.xmlRefused;
  total.xmlShortened += book.xmlShortened;
  total.xmlBytes += book.xmlBytes;
  total.xmlEvents += book.xmlEvents;
  total.xmlEventBytes += book.xmlEventBytes;
  total.xmlUs += book.xmlUs;
  total.xmlMostMemory = std::max(total.xmlMostMemory, book.xmlMostMemory);
  total.xmlOver8K += book.xmlOver8K;
  total.xmlOver12K += book.xmlOver12K;
  total.xmlOver16K += book.xmlOver16K;
  total.packagesRead += book.packagesRead;
  total.packagesNotRead += book.packagesNotRead;
  total.packageReads += book.packageReads;
  total.packageReadBytes += book.packageReadBytes;
  total.packageStorageUs += book.packageStorageUs;
  total.packageUs += book.packageUs;
  total.packageLongestUs = std::max(total.packageLongestUs, book.packageLongestUs);
  total.opens += book.opens;
  total.openUs += book.openUs;
  total.openLongestUs = std::max(total.openLongestUs, book.openLongestUs);
  total.placeReads += book.placeReads;
  total.placeReadBytes += book.placeReadBytes;
  total.placeUs += book.placeUs;
  total.placeLongestUs = std::max(total.placeLongestUs, book.placeLongestUs);
  total.packageMostMemory = std::max(total.packageMostMemory, book.packageMostMemory);
  total.tocsRead += book.tocsRead;
  total.tocsNav += book.tocsNav;
  total.tocsNone += book.tocsNone;
  total.tocsNotRead += book.tocsNotRead;
  total.tocEntries += book.tocEntries;
  total.tocReads += book.tocReads;
  total.tocReadBytes += book.tocReadBytes;
  total.tocStorageUs += book.tocStorageUs;
  total.tocUs += book.tocUs;
  total.tocLongestUs = std::max(total.tocLongestUs, book.tocLongestUs);
  total.stylesBooks += book.stylesBooks;
  total.stylesDocuments += book.stylesDocuments;
  total.stylesUnopened += book.stylesUnopened;
  total.stylesAbsent += book.stylesAbsent;
  total.stylesGiven += book.stylesGiven;
  total.stylesRead += book.stylesRead;
  total.stylesOwn += book.stylesOwn;
  for (std::size_t kind = 0; kind < total.stylesLeftOut.size(); ++kind) {
    total.stylesLeftOut[kind] += book.stylesLeftOut[kind];
  }
  total.stylesRules += book.stylesRules;
  total.stylesRulesLeftOut += book.stylesRulesLeftOut;
  total.stylesTableBytes = std::max(total.stylesTableBytes, book.stylesTableBytes);
  total.stylesNamesBytes = std::max(total.stylesNamesBytes, book.stylesNamesBytes);
  total.stylesReads += book.stylesReads;
  total.stylesReadBytes += book.stylesReadBytes;
  total.stylesStorageUs += book.stylesStorageUs;
  total.stylesUs += book.stylesUs;
  total.stylesLongestUs = std::max(total.stylesLongestUs, book.stylesLongestUs);
}

}  // namespace

// ---- The check ----

// The application allocates the check in one block of the heap.
static_assert(sizeof(BookCheck) < 112640, "the book check has grown past 110 KB");

// ---- The XML parser's input ----

void BookCheck::Feeder::Start() noexcept {
  pending_ = {};
  ended_ = false;
  failed_ = false;
  given_ = 0;
}

std::ptrdiff_t BookCheck::Feeder::Read(std::span<std::uint8_t> dst) noexcept {
  if (pending_.empty() && !ended_) {
    const std::uint64_t began = owner_.clock_.NowUs();
    const std::ptrdiff_t read = owner_.PullChunk();
    sourceUs_ += owner_.clock_.NowUs() - began;
    if (read <= 0) {
      ended_ = true;
      failed_ = read < 0;
    } else {
      pending_ = std::span<const std::uint8_t>(owner_.chunk_).first(static_cast<std::size_t>(read));
    }
  }
  if (failed_) {
    return kError;
  }
  const std::size_t count = std::min(dst.size(), pending_.size());
  if (count != 0) {
    std::memcpy(dst.data(), pending_.data(), count);
    pending_ = pending_.subspan(count);
    given_ += count;
  }
  return static_cast<std::ptrdiff_t>(count);
}

// Everything that finding the style sheets needs, except what the check has
// anyway: the open book, its entry reader, and the XML parser.
struct BookCheck::Styles {
  Styles(epub::ZipArchive& archive, core::BlockFile& entries, epub::ZipEntryReader& entryReader,
         epub::XmlParser& xml) noexcept
      : rules(tableMemory), files(archive, entries, entryReader), sheets(files, xml, reader, rules, names, styleText) {}

  alignas(8) std::array<std::uint8_t, kTableBytes> tableMemory{};
  std::array<char, epub::DocumentSheets::kNamesBytes> names{};
  std::array<std::uint8_t, epub::DocumentSheets::kStyleBytes> styleText{};
  epub::CssReader reader;
  epub::CssRules rules;
  epub::ZipBookFiles files;
  epub::DocumentSheets sheets;
  epub::SheetsDigest digest;
  // The current document: its position in the spine, its path in the book, and
  // whether the check is finding its sheets.
  std::size_t next = 0;
  std::array<char, epub::kMaxBookPath> path{};
  std::size_t pathLength = 0;
  bool finding = false;
};

BookCheck::BookCheck(core::Storage& storage, core::Clock& clock, core::TraceStream& stream, bool brief) noexcept
    : clock_(clock),
      stream_(stream),
      meter_(storage, clock),
      brief_(brief),
      directoryFile_(directoryBuffer_),
      entriesFile_(entriesBuffer_),
      entryReader_(window_),
      xml_(xmlMemory_),
      feeder_(*this),
      package_(packageMemory_) {
  if (!brief_) {
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory): owned until the check is destroyed, like the check itself.
    styles_ = new (std::nothrow) Styles(archive_, entriesFile_, entryReader_, xml_);
  }
}

BookCheck::~BookCheck() {
  CloseBook();
  // NOLINTNEXTLINE(cppcoreguidelines-owning-memory): the constructor explains
  // it.
  delete styles_;
}

void BookCheck::Begin() noexcept {
  if (state_ == State::kRunning) {
    return;
  }
  state_ = State::kRunning;
  books_ = 0;
  failedBooks_ = 0;
  totals_ = {};
  checksum_ = 0;
  checksumUs_ = 0;
  longestStepUs_ = 0;
  longestStep_ = Step::kNone;
  beganTrace_ = BN_TRACE_NOW();
  MoveTo(Step::kChecksum);
}

const char* BookCheck::LongestStepName() const noexcept {
  switch (longestStep_) {
    case Step::kNone:
      return "none";
    case Step::kChecksum:
      return "timing the checksum";
    case Step::kOpenDirectory:
      return "opening the directory";
    case Step::kOpenFolder:
      return "opening a folder";
    case Step::kNextBook:
      return "listing a directory";
    case Step::kReadPackage:
      return "reading a package";
    case Step::kSumPackage:
      return "checksumming a package";
    case Step::kReadToc:
      return "reading a table of contents";
    case Step::kReadStyles:
      return "finding a document's sheets";
    case Step::kReadPlaces:
      return "seeking to a place in a book";
    case Step::kOpenBook:
      return "opening a book";
    case Step::kNextEntry:
      return "opening the next entry";
    case Step::kParseEntry:
      return "parsing an entry";
    case Step::kReadEntry:
      return "reading an entry";
    case Step::kFindEntry:
      return "finding an entry by name";
    case Step::kEndBook:
      return "ending a book";
  }
  return "unknown";
}

void BookCheck::Tick() noexcept {
  if (state_ != State::kRunning) {
    return;
  }
  std::uint64_t now = clock_.NowUs();
  const std::uint64_t sliceEnds = now + kSliceUs;
  do {
    const Step step = step_;
    const Meter::Counts before = meter_.Now();
    const std::uint64_t inSourceBefore = feeder_.SourceUs();
    DoStep();
    const std::uint64_t after = clock_.NowUs();
    if (after - now > longestStepUs_) {
      longestStepUs_ = after - now;
      longestStep_ = step;
    }
    // These steps read the entries. The others count their own costs.
    if (step == Step::kOpenBook || step == Step::kNextEntry || step == Step::kParseEntry || step == Step::kReadEntry ||
        step == Step::kFindEntry) {
      const Meter::Counts& counts = meter_.Now();
      const std::uint64_t took = after - now;
      const std::uint64_t inStorage = counts.timeUs - before.timeUs;
      book_.workUs += took;
      book_.storageUs += inStorage;
      book_.reads += counts.reads - before.reads;
      book_.readBytes += counts.readBytes - before.readBytes;
      if (step == Step::kReadEntry && entry_.method == epub::kZipDeflated) {
        book_.inflateUs += took > inStorage ? took - inStorage : 0;
      }
      if (step == Step::kParseEntry) {
        // The Feeder measured the time reading the entry, which splits into
        // storage and inflating as for any other entry. The rest of the step's
        // time is parsing.
        const std::uint64_t inSource = feeder_.SourceUs() - inSourceBefore;
        book_.xmlUs += took > inSource ? took - inSource : 0;
        if (entry_.method == epub::kZipDeflated) {
          book_.inflateUs += inSource > inStorage ? inSource - inStorage : 0;
        }
      }
      if (step == Step::kOpenBook) {
        openReads_ = book_.reads;
        openUs_ = book_.workUs;
      }
    }
    now = after;
  } while (state_ == State::kRunning && now < sliceEnds);
}

void BookCheck::DoStep() noexcept {
  switch (step_) {
    case Step::kNone:
      break;
    case Step::kChecksum:
      TimeChecksum();
      break;
    case Step::kOpenDirectory:
    case Step::kOpenFolder:
    case Step::kNextBook:
      NextBook();
      break;
    case Step::kReadPackage:
      ReadPackage();
      break;
    case Step::kSumPackage:
      SumPackage();
      break;
    case Step::kReadToc:
      ReadToc();
      break;
    case Step::kReadStyles:
      ReadStyles();
      break;
    case Step::kReadPlaces:
      ReadPlaces();
      break;
    case Step::kOpenBook:
      OpenBook();
      break;
    case Step::kNextEntry:
      NextEntry();
      break;
    case Step::kParseEntry:
      ParseEntry();
      break;
    case Step::kReadEntry:
      ReadEntry();
      break;
    case Step::kFindEntry:
      FindEntry();
      break;
    case Step::kEndBook:
      EndBook();
      break;
  }
}

void BookCheck::TimeChecksum() noexcept {
  if (count_ == 0) {
    // The checksum takes equally long for any bytes, so their pattern does not
    // matter.
    for (std::size_t i = 0; i < chunk_.size(); ++i) {
      chunk_[i] = static_cast<std::uint8_t>((static_cast<std::uint32_t>(i) * 2654435761U) >> 24U);
    }
  }
  const std::uint64_t began = clock_.NowUs();
  for (std::size_t round = 0; round < kChecksumRoundsPerStep; ++round) {
    checksum_ = core::Crc32(chunk_, checksum_);
  }
  checksumUs_ += clock_.NowUs() - began;
  count_ += kChecksumRoundsPerStep;
  if (count_ < kChecksumRounds) {
    return;
  }
  const std::uint64_t rate = core::KbPerSecond(kChecksumBytes, checksumUs_);
  checksumKbPerSecond.Set(core::Clamped(rate));
  core::LogLine line;
  line.Text("book check: checksumming ")
      .Number(kChecksumBytes)
      .Text(" bytes in memory took ")
      .Number(checksumUs_)
      .Text(" us (")
      .Number(rate)
      .Text(" KB/s).");
  (void)stream_.SendText(line.View());
  walk_.Begin();
  LookForBook();
}

void BookCheck::LookForBook() noexcept {
  switch (walk_.Next()) {
    case BookWalk::Work::kOpenDirectory:
      MoveTo(Step::kOpenDirectory);
      break;
    case BookWalk::Work::kOpenFolder:
      MoveTo(Step::kOpenFolder);
      break;
    case BookWalk::Work::kList:
      MoveTo(Step::kNextBook);
      break;
  }
}

void BookCheck::NextBook() noexcept {
  switch (walk_.Step()) {
    case BookWalk::Found::kNothing:
      LookForBook();
      return;
    case BookWalk::Found::kNoMore:
      EndRun();
      return;
    case BookWalk::Found::kFailed: {
      core::LogLine line;
      line.Text("book check: FAILED. ");
      walk_.AddFailure(line);
      (void)stream_.SendText(line.View());
      Finish(false);
      return;
    }
    case BookWalk::Found::kBook:
      break;
  }
  ++books_;
  book_ = {};
  openReads_ = 0;
  openUs_ = 0;
  bookBegan_ = meter_.Now();
  (void)meter_.TakeLongestOpenUs();
  firstFailedEntry_ = 0;
  firstFailure_ = ZipStatus::kOk;
  digest_.Reset();
  packageChecksum_ = 0;
  tocChecksum_ = 0;
  stylesChecksum_ = 0;
  bookBeganTrace_ = BN_TRACE_NOW();
  core::LogLine line;
  line.Text("book ").Number(books_).Text(": ").Number(walk_.Size()).Text(" bytes, ").Text(Path());
  (void)stream_.SendText(line.View());
  MoveTo(Step::kReadPackage);
}

void BookCheck::EndRun() noexcept {
  if (books_ == 0) {
    (void)stream_.SendText("book check: FAILED. No book found: put a file ending in .epub in /books.");
    Finish(false);
    return;
  }
  core::LogLine line;
  line.Text("book check: ").Text(failedBooks_ == 0 ? "passed. " : "FAILED. ");
  if (failedBooks_ != 0) {
    line.Number(failedBooks_).Text(" of ");
  }
  if (brief_) {
    line.Count(books_, " book", " books").Text(" opened, none read through.");
    (void)stream_.SendText(line.View());
  } else {
    line.Count(books_, " book, ", " books, ");
    if (totals_.failedEntries != 0) {
      line.Number(totals_.failedEntries).Text(" of ");
    }
    line.Count(totals_.entries, " entry, ", " entries, ")
        .Number(totals_.bytesOut)
        .Text(" bytes read from ")
        .Number(totals_.bytesIn)
        .Text(" in the files.");
    (void)stream_.SendText(line.View());
    core::LogLine times;
    times.Text("book check: ");
    AddTimes(times, totals_);
    (void)stream_.SendText(times.View());
  }
  if (totals_.xmlDocuments != 0) {
    core::LogLine xml;
    xml.Text("book check: ");
    AddXml(xml, totals_, nullptr);
    (void)stream_.SendText(xml.View());
    if (totals_.xmlShortened != 0) {
      core::LogLine shortened;
      shortened.Text("book check: ");
      AddShortened(shortened, totals_);
      (void)stream_.SendText(shortened.View());
    }
    core::LogLine memory;
    memory.Text("book check: ");
    AddXmlMemory(memory, totals_);
    (void)stream_.SendText(memory.View());
  }
  if (totals_.packagesRead + totals_.packagesNotRead != 0) {
    core::LogLine packages;
    packages.Text("book check: packages: ").Number(totals_.packagesRead).Text(" read; ");
    AddPackageCost(packages, totals_);
    packages.Text("; the slowest book ")
        .Number(totals_.packageLongestUs / 1000)
        .Text(" ms; the most memory for one book ")
        .Number(totals_.packageMostMemory)
        .Text(".");
    if (totals_.packagesNotRead != 0) {
      packages.Text(" Not read: ").Number(totals_.packagesNotRead).Text(".");
    }
    (void)stream_.SendText(packages.View());
  }
  if (totals_.tocsRead + totals_.tocsNone + totals_.tocsNotRead != 0) {
    core::LogLine contents;
    contents.Text("book check: contents: ")
        .Number(totals_.tocsRead)
        .Text(" read (")
        .Number(totals_.tocsNav)
        .Text(" nav), ")
        .Count(totals_.tocEntries, " entry; ", " entries; ");
    AddTocCost(contents, totals_);
    contents.Text("; the slowest book ").Number(totals_.tocLongestUs / 1000).Text(" ms.");
    if (totals_.tocsNone != 0) {
      contents.Text(" No table of contents: ").Number(totals_.tocsNone).Text(".");
    }
    if (totals_.tocsNotRead != 0) {
      contents.Text(" Not read: ").Number(totals_.tocsNotRead).Text(".");
    }
    (void)stream_.SendText(contents.View());
  }
  if (totals_.stylesBooks != 0) {
    core::LogLine styles;
    styles.Text("book check: styles: ")
        .Count(totals_.stylesDocuments, " document of ", " documents of ")
        .Count(totals_.stylesBooks, " book, ", " books, ");
    AddStylesCounts(styles, totals_);
    styles.Text(".");
    AddStylesAmiss(styles, totals_);
    (void)stream_.SendText(styles.View());
    styles.Clear();
    styles.Text("book check: styles: ");
    AddStylesCost(styles, totals_);
    styles.Text("; the slowest book ")
        .Number(totals_.stylesLongestUs / 1000)
        .Text(" ms; the most memory for one book: table ")
        .Number(totals_.stylesTableBytes)
        .Text(" bytes, names ")
        .Number(totals_.stylesNamesBytes)
        .Text(" bytes.");
    (void)stream_.SendText(styles.View());
    SendStylesLeftOut(stream_, totals_, [](core::LogLine& begun) { begun.Text("book check: "); });
  } else if (!brief_ && styles_ == nullptr) {
    (void)stream_.SendText("book check: styles: NOT READ: no memory for them.");
  }
  core::LogLine opening;
  opening.Text("book check: files opened ")
      .Count(totals_.opens, " time in ", " times in ")
      .Number(totals_.openUs / 1000)
      .Text(" ms; the longest ")
      .Number(totals_.openLongestUs)
      .Text(" us.");
  (void)stream_.SendText(opening.View());
  core::LogLine places;
  places.Text("book check: places: ")
      .Count(totals_.placeReads, " read in ", " reads in ")
      .Number(totals_.placeUs / 1000)
      .Text(" ms; the slowest place ")
      .Number(totals_.placeLongestUs)
      .Text(" us.");
  (void)stream_.SendText(places.View());
  core::LogLine longest;
  longest.Text("book check: the longest step: ").Number(longestStepUs_).Text(" us, ").Text(LongestStepName()).Text(".");
  (void)stream_.SendText(longest.View());
  Finish(failedBooks_ == 0);
}

void BookCheck::ReadPackage() noexcept {
  // The first step opens the file, finds the ZIP directory, and prepares to
  // read the package. Each later step is one step of the package reader. The
  // book then stays open for the steps that follow, even if the check cannot
  // read the package.
  const Meter::Counts before = meter_.Now();
  const std::uint64_t began = clock_.NowUs();
  bool more = false;
  if (count_ == 0) {
    StorageStatus status = directoryFile_.Open(meter_, Path(), core::OpenMode::kRead);
    if (status == StorageStatus::kOk) {
      status = entriesFile_.Open(meter_, Path(), core::OpenMode::kRead);
    }
    if (status != StorageStatus::kOk || archive_.Open(directoryFile_) != ZipStatus::kOk) {
      // The file is not a readable ZIP file. OpenBook() fails on it too, and
      // logs the reason.
      CloseBook();
      MoveTo(Step::kOpenBook);
      return;
    }
    more = package_.Begin(archive_, entriesFile_, entryReader_, xml_) == epub::PackageStatus::kOk;
  } else {
    more = package_.Step();
  }
  ++count_;
  const Meter::Counts& counts = meter_.Now();
  book_.packageReads += counts.reads - before.reads;
  book_.packageReadBytes += counts.readBytes - before.readBytes;
  book_.packageStorageUs += counts.timeUs - before.timeUs;
  book_.packageUs += clock_.NowUs() - began;
  if (more) {
    return;
  }
  const epub::PackageStatus read = package_.Status();
  book_.packageLongestUs = book_.packageUs;
  if (read != epub::PackageStatus::kOk) {
    PackageNotRead(epub::PackageStatusName(read));
    return;
  }
  packageDigest_.Begin(package_);
  MoveTo(Step::kSumPackage);
}

void BookCheck::PackageNotRead(std::string_view why) noexcept {
  MoveTo(Step::kReadPlaces);
  book_.packagesNotRead = 1;
  core::LogLine line;
  line.Text("book ").Number(books_).Text(": package: NOT READ: ").Text(why).Text(". ");
  AddPackageCost(line, book_);
  line.Text(".");
  (void)stream_.SendText(line.View());
}

void BookCheck::SumPackage() noexcept {
  // The package records where each document's entry is in the ZIP directory,
  // not the entry itself. If the directory is in another order than the spine,
  // each entry can need a read of storage, so a step reads only one. The check
  // leaves these reads out of the package's cost, because an application that
  // opens a book computes no checksum.
  const std::span<const epub::SpineItem> spine = package_.Spine();
  if (count_ < spine.size()) {
    const epub::SpineItem& document = spine[count_];
    epub::ZipEntry entry;
    if (document.present) {
      const std::expected<epub::ZipEntry, ZipStatus> read = archive_.ReadEntry(document.record);
      if (!read) {
        PackageNotRead(epub::ZipStatusName(read.error()));
        return;
      }
      entry = *read;
    }
    packageDigest_.Add(document, entry);
    ++count_;
    return;
  }
  packageChecksum_ = packageDigest_.Finish(package_);
  MoveTo(Step::kReadToc);
  book_.packagesRead = 1;
  book_.packageMostMemory = static_cast<std::uint32_t>(package_.MemoryUsed());
  // The function reuses one line for everything that it logs, to keep its stack
  // frame small.
  core::LogLine line;

  // The names that the book states.
  line.Text("book ").Number(books_).Text(": package: ");
  AddName<80>(line, "title", package_.Title());
  line.Text(", ");
  AddName<40>(line, "author", package_.Author());
  line.Text(", ");
  AddName<16>(line, "language", package_.Language());
  line.Text(".");
  (void)stream_.SendText(line.View());

  // The files that the package lists.
  std::uint32_t notInTheBook = 0;
  for (const epub::SpineItem& item : package_.Spine()) {
    notInTheBook += item.present ? 0 : 1;
  }
  line.Clear();
  line.Text("book ")
      .Number(books_)
      .Text(": package: ")
      .Count(package_.ManifestItems(), " file, ", " files, ")
      .Count(package_.Spine().size(), " document, ", " documents, ");
  if (package_.Cover() != nullptr) {
    line.Text("cover ").Text(epub::MediaTypeName(package_.CoverType()));
  } else {
    line.Text("no cover");
  }
  line.Text(package_.Nav() != nullptr ? ", nav" : ", no nav")
      .Text(package_.Ncx() != nullptr ? ", ncx" : ", no ncx")
      .Text("; memory ")
      .Number(book_.packageMostMemory)
      .Text("; checksum ")
      .Hex8(packageChecksum_)
      .Text(".");
  if (notInTheBook != 0) {
    line.Text(" Not in the book: ").Number(notInTheBook).Text(".");
  }
  if (package_.UnknownSpineItems() != 0) {
    line.Text(" Not in the manifest: ").Number(package_.UnknownSpineItems()).Text(".");
  }
  if (package_.CutShort()) {
    line.Text(" Cut short.");
  }
  (void)stream_.SendText(line.View());

  // The cost of reading the package.
  line.Clear();
  line.Text("book ").Number(books_).Text(": package: ");
  AddPackageCost(line, book_);
  line.Text(".");
  (void)stream_.SendText(line.View());
}

void BookCheck::ReadToc() noexcept {
  // The book is still open. The first step finds the file and opens it, and
  // each later step parses a piece of it.
  const Meter::Counts before = meter_.Now();
  const std::uint64_t began = clock_.NowUs();
  bool more = false;
  if (count_ == 0) {
    tocDigest_.Reset();
    more = toc_.Begin(package_, entriesFile_, entryReader_, xml_, tocDigest_) == epub::TocStatus::kOk;
  } else {
    more = toc_.Step();
  }
  ++count_;
  const Meter::Counts& counts = meter_.Now();
  book_.tocReads += counts.reads - before.reads;
  book_.tocReadBytes += counts.readBytes - before.readBytes;
  book_.tocStorageUs += counts.timeUs - before.timeUs;
  book_.tocUs += clock_.NowUs() - began;
  if (more) {
    return;
  }

  // The book stays open for the next step.
  MoveTo(styles_ != nullptr ? Step::kReadStyles : Step::kReadPlaces);
  book_.tocLongestUs = book_.tocUs;
  const epub::TocStatus status = toc_.Status();
  core::LogLine line;
  line.Text("book ").Number(books_).Text(": contents: ");
  if (status == epub::TocStatus::kNoToc) {
    book_.tocsNone = 1;
    line.Text("none.");
    (void)stream_.SendText(line.View());
    return;
  }
  if (status != epub::TocStatus::kOk) {
    book_.tocsNotRead = 1;
    line.Text("NOT READ: ").Text(epub::TocStatusName(status)).Text(". ");
    AddTocCost(line, book_);
    line.Text(".");
    (void)stream_.SendText(line.View());
    return;
  }
  book_.tocsRead = 1;
  book_.tocsNav = toc_.Kind() == epub::TocKind::kNav ? 1 : 0;
  book_.tocEntries = tocDigest_.Entries();
  tocChecksum_ = tocDigest_.Checksum();
  line.Text(epub::TocKindName(toc_.Kind()))
      .Text(", ")
      .Count(tocDigest_.Entries(), " entry, ", " entries, ")
      .Count(tocDigest_.Levels(), " level", " levels")
      .Text("; checksum ")
      .Hex8(tocChecksum_)
      .Text("; ");
  AddTocCost(line, book_);
  line.Text(".");
  if (tocDigest_.WithoutDocument() != 0) {
    line.Text(" Entries with no document: ").Number(tocDigest_.WithoutDocument()).Text(".");
  }
  if (toc_.CutShort()) {
    line.Text(" Cut short.");
  }
  (void)stream_.SendText(line.View());
}

void BookCheck::ReadStyles() noexcept {
  // The book is still open. A step either opens the next document at the
  // position that the package records for it, or does one step of finding its
  // sheets.
  Styles& styles = *styles_;
  const Meter::Counts before = meter_.Now();
  const std::uint64_t began = clock_.NowUs();
  if (count_ == 0) {
    styles.sheets.BeginBook();
    styles.digest.Reset();
    styles.next = 0;
    styles.finding = false;
  }
  ++count_;
  bool more = true;
  const std::string_view path(styles.path.data(), styles.pathLength);
  if (styles.finding) {
    if (!styles.sheets.Step()) {
      styles.digest.Add(path, styles.sheets);
      styles.finding = false;
    }
  } else {
    const std::span<const epub::SpineItem> spine = package_.Spine();
    while (styles.next < spine.size() && !spine[styles.next].present) {
      ++book_.stylesAbsent;
      ++styles.next;
    }
    if (styles.next == spine.size()) {
      more = false;
    } else {
      // OpenAt() also reads the document's name, and does not open a document
      // whose name is too long for a path in a book. The digest identifies a
      // document that the check cannot open by as much of the name as OpenAt()
      // read.
      styles.pathLength = 0;
      const std::expected<epub::ZipEntry, ZipStatus> entry = archive_.ReadEntry(spine[styles.next++].record);
      core::ByteSource* const document = entry ? styles.files.OpenAt(*entry, styles.path, styles.pathLength) : nullptr;
      const std::string_view name(styles.path.data(), styles.pathLength);
      if (document == nullptr) {
        styles.digest.AddUnopened(name);
      } else {
        styles.sheets.Begin(name, *document);
        styles.finding = true;
      }
    }
  }
  const Meter::Counts& counts = meter_.Now();
  book_.stylesReads += counts.reads - before.reads;
  book_.stylesReadBytes += counts.readBytes - before.readBytes;
  book_.stylesStorageUs += counts.timeUs - before.timeUs;
  book_.stylesUs += clock_.NowUs() - began;
  if (more) {
    return;
  }

  // Removes the last document's own rules from the table, so that the table
  // holds only the rules from the book's sheets.
  styles.sheets.Begin({});
  book_.stylesBooks = 1;
  book_.stylesLongestUs = book_.stylesUs;
  book_.stylesDocuments = styles.digest.Documents();
  book_.stylesUnopened = styles.digest.Unopened();
  book_.stylesGiven = styles.digest.Given();
  book_.stylesRead = static_cast<std::uint32_t>(styles.sheets.SheetsRead());
  book_.stylesOwn = styles.digest.WithOwnStyle();
  for (std::size_t kind = 0; kind < book_.stylesLeftOut.size(); ++kind) {
    book_.stylesLeftOut[kind] = styles.sheets.LeftOut(static_cast<epub::SheetLeftOut>(kind));
  }
  book_.stylesRules = styles.rules.Rules();
  book_.stylesRulesLeftOut = styles.rules.LeftOutForRoom() + styles.rules.LeftOutForNodes();
  book_.stylesTableBytes = static_cast<std::uint32_t>(styles.rules.Bytes());
  book_.stylesNamesBytes = static_cast<std::uint32_t>(styles.sheets.NamesBytes());
  stylesChecksum_ = styles.digest.Checksum();
  SayStyles();
  MoveTo(Step::kReadPlaces);
}

void BookCheck::SayStyles() noexcept {
  core::LogLine line;
  line.Text("book ").Number(books_).Text(": styles: ").Count(book_.stylesDocuments, " document, ", " documents, ");
  AddStylesCounts(line, book_);
  line.Text("; checksum ").Hex8(stylesChecksum_).Text(".");
  AddStylesAmiss(line, book_);
  (void)stream_.SendText(line.View());

  line.Clear();
  line.Text("book ")
      .Number(books_)
      .Text(": styles: table ")
      .Number(book_.stylesTableBytes)
      .Text(" bytes, ")
      .Count(book_.stylesRules, " rule, names ", " rules, names ")
      .Number(book_.stylesNamesBytes)
      .Text(" bytes; ");
  AddStylesCost(line, book_);
  line.Text(".");
  (void)stream_.SendText(line.View());

  const std::uint32_t book = books_;
  SendStylesLeftOut(stream_, book_, [book](core::LogLine& begun) { begun.Text("book ").Number(book).Text(": "); });
}

void BookCheck::ReadPlaces() noexcept {
  // The check reads the start, the end, and the middle of the file, and then
  // places between those. This order puts each place far from the previous
  // place, and makes the check move back about as often as ahead. On a card,
  // each read moves to the place and reads the 4 KB block that holds it. In a
  // small file, a place can be in the same block as the previous place, and
  // then needs no read.
  constexpr std::array<std::uint8_t, kPlaces> kSixteenths = {0, 16, 8, 4, 12, 2, 14, 6, 10, 1, 15, 7, 9, 3, 13, 5};
  const std::uint32_t size = directoryFile_.Size();
  if (count_ < kPlaces && size != 0) {
    const auto place = static_cast<std::uint32_t>((static_cast<std::uint64_t>(size - 1) * kSixteenths[count_]) / 16);
    const Meter::Counts before = meter_.Now();
    const std::uint64_t began = clock_.NowUs();
    std::array<std::uint8_t, 1> byte{};
    (void)directoryFile_.ReadAt(place, byte);
    const std::uint64_t took = clock_.NowUs() - began;
    book_.placeReads += meter_.Now().reads - before.reads;
    book_.placeReadBytes += meter_.Now().readBytes - before.readBytes;
    book_.placeUs += took;
    book_.placeLongestUs = std::max(book_.placeLongestUs, took);
    ++count_;
    return;
  }
  core::LogLine line;
  line.Text("book ")
      .Number(books_)
      .Text(": places: ")
      .Number(kPlaces)
      .Text(" far apart, ")
      .Count(book_.placeReads, " read in ", " reads in ")
      .Number(book_.placeUs)
      .Text(" us, the slowest place ")
      .Number(book_.placeLongestUs)
      .Text(" us.");
  (void)stream_.SendText(line.View());
  // The check closes the book, so that opening it again to read the entries
  // costs the same as if the check had not read the package.
  CloseBook();
  MoveTo(brief_ ? Step::kEndBook : Step::kOpenBook);
}

void BookCheck::OpenBook() noexcept {
  StorageStatus status = directoryFile_.Open(meter_, Path(), core::OpenMode::kRead);
  if (status == StorageStatus::kOk) {
    status = entriesFile_.Open(meter_, Path(), core::OpenMode::kRead);
  }
  if (status != StorageStatus::kOk) {
    BookFailed(core::StorageStatusName(status));
    return;
  }
  const ZipStatus opened = archive_.Open(directoryFile_);
  if (opened != ZipStatus::kOk) {
    BookFailed(epub::ZipStatusName(opened));
    return;
  }
  cursor_ = {};
  MoveTo(Step::kNextEntry);
}

void BookCheck::NextEntry() noexcept {
  ZipStatus status = archive_.Next(cursor_, entry_, entryName_);
  if (status == ZipStatus::kEnd) {
    MoveTo(Step::kEndBook);
    return;
  }
  if (status != ZipStatus::kOk && status != ZipStatus::kUnsupported) {
    // The check cannot read the directory any further. The failed entry follows
    // the last entry that the directory returned.
    EntryFailed(book_.entries + 1, status);
    MoveTo(Step::kEndBook);
    return;
  }
  ++book_.entries;
  if (status == ZipStatus::kOk) {
    status = entryReader_.Open(entriesFile_, entry_);
  }
  if (status != ZipStatus::kOk) {
    EntryFailed(book_.entries, status);
    return;
  }
  // entryName_ holds only part of a name that is longer than it, so the check
  // cannot tell whether such a name ends like an XML file's.
  if (entry_.nameLength <= entryName_.size() &&
      epub::HasXmlFileEnding(std::string_view(entryName_.data(), entry_.nameLength))) {
    feeder_.Start();
    if (xml_.Begin(feeder_, digest_) == epub::XmlStatus::kOk) {
      MoveTo(Step::kParseEntry);
      return;
    }
    // The parser did not have enough memory to begin. The check still reads the
    // entry.
    ++book_.xmlDocuments;
    ++book_.xmlRefused;
  }
  MoveTo(Step::kReadEntry);
}

void BookCheck::ParseEntry() noexcept {
  if (xml_.Step()) {
    return;
  }
  digest_.EndDocument();
  ++book_.xmlDocuments;
  book_.xmlBytes += feeder_.Given();
  book_.xmlShortened += xml_.TokensShortened();
  switch (xml_.Status()) {
    case epub::XmlStatus::kOk:
    case epub::XmlStatus::kSourceFailed:  // EndEntryRead() counts it as the entry's own failure.
      break;
    case epub::XmlStatus::kNoMemory:
      ++book_.xmlRefused;
      break;
    default:
      ++book_.xmlNotXml;
      break;
  }
  const auto memory = static_cast<std::uint32_t>(xml_.Memory().HighWaterSinceReset());
  book_.xmlMostMemory = std::max(book_.xmlMostMemory, memory);
  book_.xmlOver8K += memory > 8U * 1024U ? 1 : 0;
  book_.xmlOver12K += memory > 12U * 1024U ? 1 : 0;
  book_.xmlOver16K += memory > 16U * 1024U ? 1 : 0;
  if (feeder_.Ended()) {
    EndEntryRead();
  } else {
    // The parser stopped early. The check still reads the rest, to check the
    // whole entry.
    MoveTo(Step::kReadEntry);
  }
}

std::ptrdiff_t BookCheck::PullChunk() noexcept {
  const std::ptrdiff_t read = entryReader_.Read(chunk_);
  if (read > 0) {
    const auto bytes = static_cast<std::uint64_t>(read);
    book_.bytesOut += bytes;
    if (entry_.method == epub::kZipDeflated) {
      book_.inflatedOut += bytes;
    }
  }
  return read;
}

void BookCheck::ReadEntry() noexcept {
  if (PullChunk() <= 0) {
    EndEntryRead();
  }
}

void BookCheck::EndEntryRead() noexcept {
  book_.bytesIn += entry_.compressedSize;
  if (entry_.method == epub::kZipDeflated) {
    book_.inflatedIn += entry_.compressedSize;
  }
  if (entryReader_.Status() != ZipStatus::kOk) {
    EntryFailed(book_.entries, entryReader_.Status());
    MoveTo(Step::kNextEntry);
    return;
  }
  MoveTo(Step::kFindEntry);
}

void BookCheck::FindEntry() noexcept {
  // Find() is the other way to reach an entry. The check skips a name that is
  // longer than entryName_, because entryName_ holds only part of such a name.
  if (entry_.nameLength <= entryName_.size()) {
    const std::expected<epub::ZipEntry, ZipStatus> found =
        archive_.Find(std::string_view(entryName_.data(), entry_.nameLength));
    if (!found) {
      EntryFailed(book_.entries, found.error());
    }
  }
  MoveTo(Step::kNextEntry);
}

void BookCheck::EndBook() noexcept {
  CloseBook();
  const bool sound = book_.failedEntries == 0;
  if (brief_) {
    core::LogLine line;
    line.Text("book ").Number(books_).Text(": ok. Not read through.");
    (void)stream_.SendText(line.View());
  } else {
    core::LogLine line;
    line.Text("book ").Number(books_).Text(sound ? ": ok. " : ": FAILED. ");
    if (!sound) {
      line.Number(book_.failedEntries).Text(" of ");
    }
    line.Count(book_.entries, " entry, ", " entries, ")
        .Number(book_.bytesOut)
        .Text(" bytes read from ")
        .Number(book_.bytesIn)
        .Text(" in the file. Finding the directory took ")
        .Count(openReads_, " read, ", " reads, ")
        .Number(openUs_ / 1000)
        .Text(" ms.");
    if (!sound) {
      line.Text(" First to fail: entry ").Number(firstFailedEntry_).Text(", ").Text(epub::ZipStatusName(firstFailure_));
    }
    (void)stream_.SendText(line.View());
    core::LogLine times;
    times.Text("book ").Number(books_).Text(": ");
    AddTimes(times, book_);
    (void)stream_.SendText(times.View());
  }
  // To open a file, the card's driver reads past the names listed before the
  // file in its folder, so the line also reports the file's position in that
  // listing.
  CountOpens();
  core::LogLine opening;
  opening.Text("book ")
      .Number(books_)
      .Text(": opened ")
      .Count(book_.opens, " time in ", " times in ")
      .Number(book_.openUs)
      .Text(" us, the longest ")
      .Number(book_.openLongestUs)
      .Text(" us; position ")
      .Number(walk_.Position())
      .Text(" in the listing of its folder.");
  (void)stream_.SendText(opening.View());
  book_.xmlEvents = digest_.Events();
  book_.xmlEventBytes = digest_.Bytes();
  xmlChecksum_ = digest_.Checksum();
  if (book_.xmlDocuments != 0) {
    core::LogLine xml;
    xml.Text("book ").Number(books_).Text(": ");
    AddXml(xml, book_, &xmlChecksum_);
    (void)stream_.SendText(xml.View());
    if (book_.xmlShortened != 0) {
      core::LogLine shortened;
      shortened.Text("book ").Number(books_).Text(": ");
      AddShortened(shortened, book_);
      (void)stream_.SendText(shortened.View());
    }
  }

  Add(totals_, book_);
  if (!sound) {
    ++failedBooks_;
  }
  BN_TRACE_TOP_SPAN_SINCE(reader::kSpanBookCheckBook, bookBeganTrace_, sound ? 1 : 0);
  MoveTo(Step::kNextBook);
}

void BookCheck::EntryFailed(std::uint32_t number, ZipStatus status) noexcept {
  ++book_.failedEntries;
  if (firstFailedEntry_ == 0) {
    firstFailedEntry_ = number;
    firstFailure_ = status;
  }
}

void BookCheck::BookFailed(std::string_view why) noexcept {
  CloseBook();
  core::LogLine line;
  line.Text("book ").Number(books_).Text(": FAILED. The check cannot read it: ").Text(why);
  (void)stream_.SendText(line.View());
  ++failedBooks_;
  BN_TRACE_TOP_SPAN_SINCE(reader::kSpanBookCheckBook, bookBeganTrace_, 0);
  // The check may have read the package before the card failed.
  CountOpens();
  Add(totals_, book_);
  MoveTo(Step::kNextBook);
}

void BookCheck::CountOpens() noexcept {
  const Meter::Counts& counts = meter_.Now();
  book_.opens = counts.opens - bookBegan_.opens;
  book_.openUs = counts.openUs - bookBegan_.openUs;
  book_.openLongestUs = meter_.TakeLongestOpenUs();
}

void BookCheck::CloseBook() noexcept {
  archive_.Close();
  directoryFile_.Close();
  entriesFile_.Close();
}

void BookCheck::MoveTo(Step step) noexcept {
  step_ = step;
  count_ = 0;
}

void BookCheck::Finish(bool passed) noexcept {
  CloseBook();
  walk_.Close();
  state_ = passed ? State::kPassed : State::kFailed;
  step_ = Step::kNone;
  bookCheck.Set(passed ? 1 : 0);
  bookCheckBooks.Set(books_);
  inflateKbPerSecond.Set(core::Clamped(core::KbPerSecond(totals_.inflatedOut, totals_.inflateUs)));
  xmlKbPerSecond.Set(core::Clamped(core::KbPerSecond(totals_.xmlBytes, totals_.xmlUs)));
  if (totals_.stylesBooks != 0) {
    cssTableBytes.Set(totals_.stylesTableBytes);
  }
  BN_TRACE_TOP_SPAN_SINCE(reader::kSpanBookCheck, beganTrace_, passed ? 1 : 0);
}

const BookCheck* CheckBooks(reader::App& app, bool brief) noexcept {
  const reader::Services& device = app.Device();
  return Added(app, new (std::nothrow) BookCheck(device.storage, device.clock, app.Stream(), brief));
}

}  // namespace bn::checks
