#include "reader/page_pictures.h"

#include <new>

#include "core/inflate.h"
#include "epub/book_bundle.h"
#include "epub/package.h"
#include "reader/gray_rows.h"

namespace bn::reader {

namespace {

// The cache gathers its sectors into reads and writes of this size.
constexpr std::size_t kGatherBytes = 4096;
// PagePictures reads the EPUB through a block of this size.
constexpr std::size_t kBlockBytes = 4096;
// The glyph panel makes a page with pictures a band of its rows at a time:
// returning to a picture beside another, it reads this many rows of it before
// it leaves the picture again.
constexpr std::uint32_t kBandRows = GlyphPanel::kBandRows;

}  // namespace

PagePictures::PagePictures(core::Storage& storage, core::Clock& clock, std::string_view cacheFolder,
                           std::uint32_t levels, std::uint16_t pageWidth) noexcept
    : storage_(storage),
      clock_(clock),
      levels_(levels),
      pageWidth_(pageWidth),
      cache_(storage, cacheFolder),
      scansPath_(std::string(cacheFolder) + "/scans.tmp"),
      keptSink_(*this) {
  // A panel of one level shows no ink at all.
  const std::uint32_t top = levels_ > 1 ? levels_ - 1 : 0;
  for (std::uint32_t level = 0; level < inkOf_.size() && top != 0; ++level) {
    inkOf_.at(level) = static_cast<std::uint8_t>((((top - std::min(level, top)) * 3U) + (top / 2)) / top);
  }
}

void PagePictures::Book(epub::Bundle& bundle, std::string_view epubPath) {
  Clear();
  bundle_ = &bundle;
  bookEpub_ = epubPath;
  epub_ = Epub::kUnknown;
  epubPath_.clear();
  epubNote_ = nullptr;
  if (epubFile_) {
    epubFile_->Close();
  }
}

void PagePictures::NoBook() noexcept {
  Clear();
  bundle_ = nullptr;
  epub_ = Epub::kUnknown;
  if (epubFile_) {
    epubFile_->Close();
  }
}

void PagePictures::Clear() noexcept {
  // Closing the cache leaves a partly written picture without its header,
  // and PagePictures makes it again when it next needs it.
  cache_.Close();
  CloseScans();
  reading_ = kNone;
  count_ = 0;
  at_ = 0;
  makingOn_ = false;
}

void PagePictures::GiveBackMemory() noexcept {
  Clear();
  epub_ = Epub::kUnknown;
  if (epubFile_) {
    epubFile_->Close();
  }
  cache_.GatherIn({});
  // Frees the objects that work in the other memory first.
  maker_.reset();
  entry_.reset();
  sum_.reset();
  archive_.reset();
  epubFile_.reset();
  errors_.reset();
  row_.reset();
  scaled_.reset();
  sums_.reset();
  block_.reset();
  rows_.reset();
  pictureWindow_.reset();
  zipWindow_.reset();
  gather_.reset();
  kept_.reset();
}

std::uint32_t PagePictures::Add(std::uint16_t number, std::uint16_t width, std::uint16_t height) noexcept {
  if (count_ == kMostPictures || width == 0 || height == 0 || width > pageWidth_) {
    return kNone;
  }
  Picture& picture = pictures_[count_];
  picture = Picture{};
  picture.number = number;
  picture.width = width;
  picture.height = height;
  return static_cast<std::uint32_t>(count_++);
}

std::uint32_t PagePictures::AddFitted(std::uint16_t number, std::uint16_t width, std::uint16_t height) noexcept {
  const std::uint32_t index = Add(number, width, height);
  if (index != kNone) {
    pictures_[index].fitted = true;
  }
  return index;
}

bool PagePictures::ReadingMemory() noexcept {
  if (gather_) {
    return true;
  }
  kept_.reset(new (std::nothrow) std::uint8_t[pageWidth_]);
  gather_.reset(new (std::nothrow) std::uint8_t[kGatherBytes]);
  if (!kept_ || !gather_) {
    kept_.reset();
    gather_.reset();
    return false;
  }
  cache_.GatherIn({gather_.get(), kGatherBytes});
  return true;
}

bool PagePictures::MakingMemory() noexcept {
  if (maker_) {
    return true;
  }
  // Allocates the largest first, while the heap has the most room in one block.
  zipWindow_.reset(new (std::nothrow) std::uint8_t[core::Inflater::kWindowBytes]);
  pictureWindow_.reset(new (std::nothrow) std::uint8_t[draw::PngReader::kWindowBytes]);
  const std::size_t rowBytes = RowBytesFor(pageWidth_);
  rows_.reset(new (std::nothrow) std::uint8_t[rowBytes]);
  block_.reset(new (std::nothrow) std::uint8_t[kBlockBytes]);
  const std::size_t sums = draw::Scaler::SumsFor(pageWidth_);
  const std::size_t errors = draw::Ditherer::ErrorsFor(pageWidth_);
  sums_.reset(new (std::nothrow) std::uint32_t[sums]);
  scaled_.reset(new (std::nothrow) std::uint8_t[pageWidth_]);
  row_.reset(new (std::nothrow) std::uint8_t[pageWidth_]);
  errors_.reset(new (std::nothrow) std::int16_t[errors]);
  if (zipWindow_ && pictureWindow_ && rows_ && block_ && sums_ && scaled_ && row_ && errors_) {
    epubFile_.reset(new (std::nothrow) core::BlockFile({block_.get(), kBlockBytes}));
    archive_.reset(new (std::nothrow) epub::ZipArchive());
    sum_.reset(new (std::nothrow) epub::ZipDirectorySum());
    entry_.reset(new (std::nothrow) epub::ZipEntryReader({zipWindow_.get(), core::Inflater::kWindowBytes}));
    const draw::PictureMaker::Memory memory{
        .window = {pictureWindow_.get(), draw::PngReader::kWindowBytes},
        .rows = {rows_.get(), rowBytes},
        .sums = {sums_.get(), sums},
        .scaled = {scaled_.get(), pageWidth_},
        .row = {row_.get(), pageWidth_},
        .errors = {errors_.get(), errors},
    };
    maker_.reset(new (std::nothrow) draw::PictureMaker(memory, &clock_));
  }
  if (!epubFile_ || !archive_ || !sum_ || !entry_ || !maker_) {
    // All of it, or none: frees whatever was allocated.
    maker_.reset();
    entry_.reset();
    sum_.reset();
    archive_.reset();
    epubFile_.reset();
    zipWindow_.reset();
    pictureWindow_.reset();
    rows_.reset();
    block_.reset();
    sums_.reset();
    scaled_.reset();
    row_.reset();
    errors_.reset();
    return false;
  }
  return true;
}

void PagePictures::BeginMaking() noexcept {
  at_ = 0;
  making_ = Making::kRecord;
  makingOn_ = count_ != 0;
}

bool PagePictures::Step() noexcept {
  if (!makingOn_) {
    return false;
  }
  if (at_ >= count_) {
    makingOn_ = false;
    return false;
  }
  MakeStep();
  return true;
}

void PagePictures::Done(const char* why) noexcept {
  cache_.Close();
  CloseScans();
  Picture& picture = pictures_[at_];
  picture.state = why == nullptr ? State::kKept : State::kNotShown;
  picture.note = why;
  ++at_;
  making_ = Making::kRecord;
}

void PagePictures::Fit(Picture& picture, std::uint32_t width, std::uint32_t height) noexcept {
  // The box's width over the picture's, or its height over the picture's,
  // whichever is less, so that a picture smaller than the box is enlarged.
  const std::uint32_t boxWidth = picture.width;
  const std::uint32_t boxHeight = picture.height;
  std::uint32_t fitWidth = boxWidth;
  std::uint32_t fitHeight =
      static_cast<std::uint32_t>((std::uint64_t{height} * fitWidth) / std::max<std::uint32_t>(width, 1));
  if (fitHeight > boxHeight) {
    fitHeight = boxHeight;
    fitWidth = static_cast<std::uint32_t>((std::uint64_t{width} * fitHeight) / std::max<std::uint32_t>(height, 1));
  }
  picture.width = static_cast<std::uint16_t>(std::max<std::uint32_t>(fitWidth, 1));
  picture.height = static_cast<std::uint16_t>(std::max<std::uint32_t>(fitHeight, 1));
  picture.key.width = picture.width;
  picture.key.height = picture.height;
}

bool PagePictures::OpenEntry() noexcept {
  return entry_->Open(*epubFile_, pictures_[at_].entry) == epub::ZipStatus::kOk;
}

void PagePictures::MakeStep() noexcept {
  Picture& picture = pictures_[at_];
  const std::uint64_t started = clock_.NowUs();
  switch (making_) {
    case Making::kRecord: {
      if (bundle_ == nullptr || !ReadingMemory()) {
        Done(bundle_ == nullptr ? "no book" : "no memory to read it in");
        return;
      }
      epub::BundleFile file;
      if (picture.number >= bundle_->Book().pictures ||
          bundle_->ReadPicture(picture.number, file) != epub::BundleStatus::kOk ||
          (file.flags & epub::kBundleFilePresent) == 0) {
        Done("its file is not in the book");
        return;
      }
      switch (static_cast<epub::MediaType>(file.kind)) {
        case epub::MediaType::kJpeg:
          picture.fileKind = core::PictureKind::kJpeg;
          break;
        case epub::MediaType::kPng:
          picture.fileKind = core::PictureKind::kPng;
          break;
        case epub::MediaType::kGif:
          picture.fileKind = core::PictureKind::kGif;
          break;
        case epub::MediaType::kSvg:
          Done("a drawing, which the viewer does not draw in a page yet");
          return;
        default:
          Done("not a kind of picture that the viewer reads");
          return;
      }
      picture.entry = file.entry;
      picture.key = draw::PictureKey{
          .source = (std::uint64_t{bundle_->Book().epubDirectoryChecksum} << 32U) | file.entry.headerOffset,
          .sourceSize = file.entry.size,
          .sourceModified = file.entry.crc32,
          .width = picture.width,
          .height = picture.height,
          .levels = static_cast<std::uint16_t>(levels_),
          .turn = 0,
      };
      // A fitted picture's size is known only once its header is read.
      if (!picture.fitted && cache_.BeginRead(picture.key) == draw::PictureCacheStatus::kOk) {
        Done(nullptr);
        return;
      }
      if (!MakingMemory()) {
        Done("no memory to make it in");
        return;
      }
      picture.made = !picture.fitted;
      making_ = Making::kEpub;
      break;
    }

    case Making::kEpub:
      if (epub_ == Epub::kUnknown) {
        epub_ = Epub::kLooking;
        epubPath_.clear();
      }
      if (epub_ == Epub::kLooking || epub_ == Epub::kSumming) {
        LookStep();
        break;
      }
      if (epub_ == Epub::kAbsent) {
        Done(epubNote_);
        return;
      }
      if (!OpenEntry()) {
        Done("the viewer cannot open its entry in the EPUB");
        return;
      }
      maker_->BeginHeader(*entry_, picture.fileKind);
      making_ = Making::kHeader;
      break;

    case Making::kHeader:
      if (maker_->Step()) {
        break;
      }
      if (!maker_->HeaderKnown() || maker_->Status() != draw::PictureMakeStatus::kOk) {
        Done(maker_->Status() == draw::PictureMakeStatus::kUnreadable ? maker_->ReaderStatusName()
                                                                      : draw::PictureMakeStatusName(maker_->Status()));
        return;
      }
      picture.kind = maker_->KindName();
      if (picture.fitted) {
        Fit(picture, maker_->Width(), maker_->Height());
        if (cache_.BeginRead(picture.key) == draw::PictureCacheStatus::kOk) {
          Done(nullptr);
          return;
        }
        picture.made = true;
      }
      if (!OpenEntry()) {
        Done("the viewer cannot open its entry in the EPUB");
        return;
      }
      // Reserve the cache's file first. If it takes the last handle, the
      // picture maker can still read the first scan straight from the EPUB.
      if (cache_.BeginWrite(picture.key) != draw::PictureCacheStatus::kOk) {
        Done("the cache failed to store it");
        return;
      }
      if (maker_->WantsFile() && picture.entry.size <= kMostCopyBytes && BeginCopy()) {
        making_ = Making::kCopy;
        break;
      }
      BeginRows();
      if (making_ != Making::kRows) {
        return;
      }
      break;

    case Making::kCopy:
      CopyStep();
      picture.copyingUs += clock_.NowUs() - started;
      if (making_ == Making::kRecord) {
        return;  // The picture is done with: its rows could not be begun.
      }
      break;

    case Making::kRows: {
      if (maker_->Step()) {
        break;
      }
      picture.times = maker_->Timing();
      picture.scans = maker_->ScansDecoded();
      picture.scansLeftOut = maker_->ScansLeftOut();
      picture.makingUs += clock_.NowUs() - started;
      if (!maker_->Finished()) {
        // The maker did not read the whole picture: the card may have
        // failed, so the cache stores nothing.
        Done(maker_->Status() == draw::PictureMakeStatus::kUnreadable ? maker_->ReaderStatusName()
                                                                      : draw::PictureMakeStatusName(maker_->Status()));
        return;
      }
      if (keptWell_ && !picture.copied) {
        // Made from the EPUB, whose entry may go on past what the picture's
        // reader took of it. A copy was checked as it was written.
        making_ = Making::kCheck;
        return;
      }
      Keep();
      return;
    }

    case Making::kCheck:
      if (!RestOfEntryRead()) {
        break;
      }
      picture.makingUs += clock_.NowUs() - started;
      if (entry_->Finished()) {
        Keep();
      } else {
        // Not the bytes that the cache would know the picture by.
        Done(epub::ZipStatusName(entry_->Status()));
      }
      return;
  }
  picture.makingUs += clock_.NowUs() - started;
}

bool PagePictures::BeginCopy() noexcept {
  if (storage_.Open(scansPath_, core::OpenMode::kCreate, scansFile_) != core::StorageStatus::kOk) {
    scansFile_ = core::kNoFile;
    return false;
  }
  copied_ = 0;
  copyHeld_ = 0;
  return true;
}

void PagePictures::CopyStep() noexcept {
  // BeginWrite has written the empty header. The cache needs its buffer
  // again only when the first row arrives.
  const std::span<std::uint8_t> block(gather_.get(), kGatherBytes);
  const std::ptrdiff_t read = entry_->Read(block.subspan(copyHeld_));
  // The ZIP reader can report a bad checksum alongside the last bytes.
  // Never cache a first scan from an entry known to be damaged.
  if (read < 0 || entry_->Status() != epub::ZipStatus::kOk) {
    Done(epub::ZipStatusName(entry_->Status()));
    return;
  }
  copyHeld_ += static_cast<std::size_t>(read);
  if (copyHeld_ < kGatherBytes && !entry_->Finished()) {
    return;
  }
  if (copyHeld_ > kMostCopyBytes - copied_ ||
      storage_.WriteAt(scansFile_, copied_, block.first(copyHeld_)) != core::StorageStatus::kOk) {
    // Only the copy failed. Start the entry again for the first scan.
    CloseScans();
    if (!OpenEntry()) {
      Done("the viewer cannot open its entry in the EPUB");
      return;
    }
    BeginRows();
    return;
  }
  copied_ += static_cast<std::uint32_t>(copyHeld_);
  copyHeld_ = 0;
  if (entry_->Finished()) {
    scansStore_.emplace(storage_, scansFile_);
    BeginRows();
  }
}

bool PagePictures::RestOfEntryRead() noexcept {
  // The picture maker is done with the room for the picture's rows. A read
  // returns nothing at the entry's end, and an error once reading has failed.
  static_assert(kLeastRowBytes >= kGatherBytes);
  return entry_->Read({rows_.get(), kGatherBytes}) <= 0 || entry_->Finished();
}

void PagePictures::Keep() noexcept {
  Picture& picture = pictures_[at_];
  const std::uint64_t finishing = clock_.NowUs();
  const bool kept = keptWell_ && cache_.FinishWrite() == draw::PictureCacheStatus::kOk;
  picture.keepingUs += clock_.NowUs() - finishing;
  Done(kept ? nullptr : "the cache failed to store it");
}

void PagePictures::CloseScans() noexcept {
  if (scansFile_ == core::kNoFile) {
    return;
  }
  scansStore_.reset();
  storage_.Close(scansFile_);
  scansFile_ = core::kNoFile;
  static_cast<void>(storage_.Remove(scansPath_));
}

void PagePictures::BeginRows() noexcept {
  Picture& picture = pictures_[at_];
  picture.copied = scansStore_.has_value();
  const bool begun = scansStore_ ? maker_->Make(*scansStore_, picture.width, picture.height, levels_, keptSink_)
                                 : maker_->Make(*entry_, picture.width, picture.height, levels_, keptSink_);
  if (!begun) {
    Done(draw::PictureMakeStatusName(maker_->Status()));
    return;
  }
  picture.readWidth = maker_->ReadWidth();
  picture.readHeight = maker_->ReadHeight();
  keptWell_ = true;
  making_ = Making::kRows;
}

void PagePictures::Kept::Row(std::uint32_t /*y*/, std::span<const std::uint8_t> gray) noexcept { owner_.KeepRow(gray); }

void PagePictures::KeepRow(std::span<const std::uint8_t> gray) noexcept {
  if (!keptWell_) {
    return;
  }
  const std::uint64_t started = clock_.NowUs();
  Picture& picture = pictures_[at_];
  const std::size_t bytes = draw::PictureCache::RowBytesFor(picture.key);
  const std::span<std::uint8_t> kept(kept_.get(), bytes);
  PackLevels(gray, draw::PictureCache::BitsFor(levels_), levels_ - 1, kept);
  keptWell_ = cache_.WriteRows(kept) == draw::PictureCacheStatus::kOk;
  picture.keepingUs += clock_.NowUs() - started;
}

void PagePictures::LookStep() noexcept {
  const epub::BundleBook& book = bundle_->Book();
  if (epub_ == Epub::kSumming) {
    if (sum_->Step()) {
      return;
    }
    if (sum_->Status() == epub::ZipStatus::kOk && sum_->Checksum() == book.epubDirectoryChecksum) {
      epub_ = Epub::kFound;
      return;
    }
    archive_->Close();
    epubFile_->Close();
    epub_ = Epub::kLooking;
    return;
  }
  // The EPUB is checked once: a second look means that the file was not it.
  core::FileInfo info;
  if (!epubPath_.empty() || bookEpub_.empty() || storage_.Stat(bookEpub_, info) != core::StorageStatus::kOk ||
      info.isDirectory || info.size != book.epubBytes ||
      epubFile_->Open(storage_, bookEpub_, core::OpenMode::kRead) != core::StorageStatus::kOk) {
    epub_ = Epub::kAbsent;
    epubNote_ = "the viewer did not find its EPUB";
    epubPath_.clear();
    return;
  }
  epubPath_ = bookEpub_;
  if (archive_->Open(*epubFile_) != epub::ZipStatus::kOk) {
    epubFile_->Close();
    return;
  }
  // Computes the checksum in the memory where the cache gathers sectors:
  // nothing reads or writes the cache while PagePictures looks for the EPUB.
  sum_->Begin(*archive_, *epubFile_, {gather_.get(), kGatherBytes});
  epub_ = Epub::kSumming;
}

bool PagePictures::Row(std::uint32_t index, std::uint32_t y, std::span<std::uint8_t> ink) noexcept {
  if (index >= count_ || pictures_[index].state != State::kKept || ink.size() != pictures_[index].width) {
    return false;
  }
  Picture& picture = pictures_[index];
  const std::size_t bytes = draw::PictureCache::RowBytesFor(picture.key);
  const std::span<std::uint8_t> kept(kept_.get(), bytes);
  if (reading_ != index || y < nextRow_) {
    // The glyph panel leaves the picture being read for another, as it does
    // for pictures side by side, or begins another pass from the top. The
    // picture it leaves continues later where it stands.
    if (reading_ != kNone && reading_ != index) {
      pictures_[reading_].mark = cache_.Where();
    }
    cache_.Close();
    reading_ = kNone;
    const std::optional<draw::PictureCache::Mark> mark = picture.mark;
    picture.mark.reset();
    const draw::PictureCacheStatus began =
        mark && y >= mark->rows ? cache_.Resume(picture.key, *mark, kBandRows) : cache_.BeginRead(picture.key);
    if (began != draw::PictureCacheStatus::kOk) {
      picture.state = State::kNotShown;
      picture.note = "the cache did not hold it when the panel showed the page";
      return false;
    }
    reading_ = index;
    nextRow_ = cache_.Rows();
  }
  // Reads and discards the rows before row `y`.
  while (nextRow_ <= y) {
    if (cache_.ReadRows(kept) != draw::PictureCacheStatus::kOk) {
      cache_.Close();
      reading_ = kNone;
      picture.state = State::kNotShown;
      picture.note = "the cache's copy of it is damaged";
      return false;
    }
    ++nextRow_;
  }
  if (nextRow_ == picture.height) {
    reading_ = kNone;  // The cache closes the file with its last row.
  }
  const unsigned bits = draw::PictureCache::BitsFor(levels_);
  const unsigned mask = (1U << bits) - 1U;
  for (std::size_t x = 0; x < ink.size(); ++x) {
    const std::size_t bit = x * bits;
    const unsigned level = (std::uint32_t{kept[bit / 8]} >> (8U - bits - (bit % 8))) & mask;
    ink[x] = inkOf_.at(level);
  }
  return true;
}

}  // namespace bn::reader
