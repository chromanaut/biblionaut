#include "reader/page_pictures.h"

#include <new>

#include "core/inflate.h"
#include "epub/book_bundle.h"
#include "epub/package.h"
#include "reader/gray_rows.h"

namespace bn::reader {

namespace {

// The cache's sectors gathered into reads and writes of this much.
constexpr std::size_t kGatherBytes = 4096;
// The EPUB is read through a block of this much.
constexpr std::size_t kBlockBytes = 4096;

constexpr std::string_view kBundleEnding = ".bundle";
constexpr std::string_view kBookEnding = ".epub";
constexpr std::string_view kBooks = "/books";

}  // namespace

PagePictures::PagePictures(core::Storage& storage, core::Clock& clock, std::string_view cacheFolder,
                           std::uint32_t levels, std::uint16_t pageWidth) noexcept
    : storage_(storage),
      clock_(clock),
      levels_(levels),
      pageWidth_(pageWidth),
      cache_(storage, cacheFolder),
      keptSink_(*this) {
  // A panel of one level shows no ink at all.
  const std::uint32_t top = levels_ > 1 ? levels_ - 1 : 0;
  for (std::uint32_t level = 0; level < inkOf_.size() && top != 0; ++level) {
    inkOf_.at(level) = static_cast<std::uint8_t>((((top - std::min(level, top)) * 3U) + (top / 2)) / top);
  }
}

void PagePictures::Book(epub::Bundle& bundle, std::string_view bundlePath) {
  Clear();
  bundle_ = &bundle;
  bundlePath_ = bundlePath;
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
  // A picture part of the way written is left without its header, and is
  // made again when it is next wanted.
  cache_.Close();
  reading_ = kNone;
  count_ = 0;
  at_ = 0;
  makingOn_ = false;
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
  // The largest first, while the heap has the most room in one piece.
  zipWindow_.reset(new (std::nothrow) std::uint8_t[core::Inflater::kWindowBytes]);
  pictureWindow_.reset(new (std::nothrow) std::uint8_t[draw::PngReader::kWindowBytes]);
  rows_.reset(new (std::nothrow) std::uint8_t[kRowBytes]);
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
        .rows = {rows_.get(), kRowBytes},
        .sums = {sums_.get(), sums},
        .scaled = {scaled_.get(), pageWidth_},
        .row = {row_.get(), pageWidth_},
        .errors = {errors_.get(), errors},
    };
    maker_.reset(new (std::nothrow) draw::PictureMaker(memory, &clock_));
  }
  if (!epubFile_ || !archive_ || !sum_ || !entry_ || !maker_) {
    // All of it, or none: what was had is given back.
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
  Picture& picture = pictures_[at_];
  picture.state = why == nullptr ? State::kKept : State::kNotShown;
  picture.note = why;
  ++at_;
  making_ = Making::kRecord;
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
          Done("a drawing, which is not drawn in a page yet");
          return;
        default:
          Done("not a picture that is read");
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
      if (cache_.BeginRead(picture.key) == draw::PictureCacheStatus::kOk) {
        cache_.Close();
        Done(nullptr);
        return;
      }
      if (!MakingMemory()) {
        Done("no memory to make it in");
        return;
      }
      picture.made = true;
      making_ = Making::kEpub;
      break;
    }

    case Making::kEpub:
      if (epub_ == Epub::kUnknown) {
        epub_ = Epub::kLooking;
        nameAt_ = 0;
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
        Done("its entry in the EPUB cannot be read");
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
      if (!OpenEntry()) {
        Done("its entry in the EPUB cannot be read");
        return;
      }
      if (cache_.BeginWrite(picture.key) != draw::PictureCacheStatus::kOk) {
        Done("the cache would not keep it");
        return;
      }
      if (!maker_->Make(*entry_, picture.width, picture.height, levels_, keptSink_)) {
        cache_.Close();
        Done(draw::PictureMakeStatusName(maker_->Status()));
        return;
      }
      picture.readWidth = maker_->ReadWidth();
      picture.readHeight = maker_->ReadHeight();
      keptWell_ = true;
      making_ = Making::kRows;
      break;

    case Making::kRows: {
      if (maker_->Step()) {
        break;
      }
      picture.times = maker_->Timing();
      picture.makingUs += clock_.NowUs() - started;
      if (!maker_->Finished()) {
        // Not read whole: the card may have failed, and nothing is kept.
        cache_.Close();
        Done(maker_->Status() == draw::PictureMakeStatus::kUnreadable ? maker_->ReaderStatusName()
                                                                      : draw::PictureMakeStatusName(maker_->Status()));
        return;
      }
      const std::uint64_t finishing = clock_.NowUs();
      const bool kept = keptWell_ && cache_.FinishWrite() == draw::PictureCacheStatus::kOk;
      picture.keepingUs += clock_.NowUs() - finishing;
      cache_.Close();
      Done(kept ? nullptr : "the cache would not keep it");
      return;
    }
  }
  picture.makingUs += clock_.NowUs() - started;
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

bool PagePictures::NextName() noexcept {
  const std::size_t slash = bundlePath_.rfind('/');
  const std::string_view folder =
      slash == std::string::npos ? std::string_view() : std::string_view(bundlePath_).substr(0, slash);
  std::string_view stem =
      slash == std::string::npos ? std::string_view(bundlePath_) : std::string_view(bundlePath_).substr(slash + 1);
  if (stem.ends_with(kBundleEnding)) {
    stem.remove_suffix(kBundleEnding.size());
  }
  if (stem.empty()) {
    return false;
  }
  std::size_t dashes = 0;
  for (const char ch : stem) {
    dashes += ch == '-' ? 1 : 0;
  }
  std::string beside(folder);
  beside.append("/").append(stem).append(kBookEnding);
  // Beside the bundle; then in /books and at the top, each with the whole
  // name and then with each '-' in turn taken for where a folder's name
  // ended.
  const std::size_t ways = 1 + dashes;
  const std::size_t names = 1 + (2 * ways);
  while (nameAt_ < names) {
    const std::size_t at = nameAt_++;
    if (at == 0) {
      epubPath_ = beside;
    } else {
      const std::size_t within = (at - 1) % ways;
      epubPath_ = (at - 1) < ways ? kBooks : std::string_view();
      epubPath_.push_back('/');
      std::size_t seen = 0;
      for (const char ch : stem) {
        const bool ends = ch == '-' && ++seen == within;
        epubPath_.push_back(ends ? '/' : ch);
      }
      epubPath_.append(kBookEnding);
      if (epubPath_ == beside) {
        continue;  // Looked at already.
      }
    }
    if (core::IsStoragePath(epubPath_)) {
      return true;
    }
  }
  epubPath_.clear();
  return false;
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
  if (!NextName()) {
    epub_ = Epub::kAbsent;
    epubNote_ = "its EPUB was not found";
    return;
  }
  core::FileInfo info;
  if (storage_.Stat(epubPath_, info) != core::StorageStatus::kOk || info.isDirectory || info.size != book.epubBytes) {
    return;
  }
  if (epubFile_->Open(storage_, epubPath_, core::OpenMode::kRead) != core::StorageStatus::kOk) {
    return;
  }
  if (archive_->Open(*epubFile_) != epub::ZipStatus::kOk) {
    epubFile_->Close();
    return;
  }
  // Summed through the memory the cache gathers in, which nothing is
  // reading or writing while the EPUB is looked for.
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
    cache_.Close();
    reading_ = kNone;
    if (cache_.BeginRead(picture.key) != draw::PictureCacheStatus::kOk) {
      picture.state = State::kNotShown;
      picture.note = "the cache did not have it when it was shown";
      return false;
    }
    reading_ = index;
    nextRow_ = 0;
  }
  // Rows passed over are read and left.
  while (nextRow_ <= y) {
    if (cache_.ReadRows(kept) != draw::PictureCacheStatus::kOk) {
      cache_.Close();
      reading_ = kNone;
      picture.state = State::kNotShown;
      picture.note = "what the cache kept of it is damaged";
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
