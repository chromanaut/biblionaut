#include "reader/page_pictures.h"

#include <algorithm>
#include <cstring>
#include <expected>
#include <type_traits>

#ifdef BN_PICTURE_JOBS
#include <new>
#endif

#include "core/inflate.h"
#include "core/work_slice.h"
#include "draw/font.h"
#include "epub/book_bundle.h"
#include "epub/package.h"
#include "reader/gray_rows.h"

namespace bn::reader {

namespace {

// PagePictures copies the record of an own picture in and out of the page's
// own bytes.
static_assert(std::is_trivially_copyable_v<PagePictures::OwnPicture>);
// The glyph panel makes a page with pictures a band of its rows at a time:
// returning to a picture beside another, it reads this many rows of it before
// it leaves the picture again.
constexpr std::uint32_t kBandRows = draw::kPageBandRows;

}  // namespace

PagePictures::PagePictures(core::Storage& storage, core::Clock& clock, std::string_view folder, std::uint32_t levels,
                           std::uint16_t pageWidth, ReaderWorkspace* workspace) noexcept
    : storage_(storage),
      clock_(clock),
      levels_(levels),
      pageWidth_(pageWidth),
      workspace_(workspace),
      cache_(storage),
      keptSink_(*this),
      recording_(*this) {
  if (folder.size() <= kLongestFolder) {
    const auto suffix = std::ranges::copy(folder, scansPathBytes_.begin()).out;
    std::ranges::copy(kScansSuffix, suffix);
    scansPath_ = {scansPathBytes_.data(), folder.size() + kScansSuffix.size()};
    folder_ = scansPath_.substr(0, folder.size());
  }
  // A panel of one level shows no ink at all.
  const std::uint32_t top = levels_ > 1 ? levels_ - 1 : 0;
  for (std::uint32_t level = 0; level < inkOf_.size() && top != 0; ++level) {
    inkOf_.at(level) = static_cast<std::uint8_t>((((top - std::min(level, top)) * 3U) + (top / 2)) / top);
  }
}

#ifdef BN_PICTURE_JOBS
void PagePictures::UseJobs(core::JobExecutor& jobs) noexcept {
  if (!jobs_) {
    jobs_.reset(new (std::nothrow) draw::DitherJobs(jobs, &clock_));
  }
}
#endif

void PagePictures::Book(epub::Bundle& bundle, std::string_view epubPath) { SetBook(&bundle, nullptr, epubPath); }

void PagePictures::Book(const EpubCover& cover, std::string_view epubPath) { SetBook(nullptr, &cover, epubPath); }

void PagePictures::SetBook(epub::Bundle* bundle, const EpubCover* cover, std::string_view epubPath) {
  Clear();
  cache_.Close();
  bundle_ = bundle;
  cover_ = cover;
  bookEpub_ = epubPath;
  picturesPath_ = PicturesPath(folder_, epubPath);
  epub_ = Epub::kUnknown;
  epubPath_.clear();
  epubNote_ = nullptr;
  if (epubFile_) {
    epubFile_->Close();
  }
}

void PagePictures::NoBook() noexcept {
  Clear();
  cache_.Close();
  bundle_ = nullptr;
  cover_ = nullptr;
  epub_ = Epub::kUnknown;
  if (epubFile_) {
    epubFile_->Close();
  }
}

PagePictures::Source PagePictures::BookSource() const noexcept {
  if (cover_ != nullptr) {
    return {.bytes = cover_->epubBytes, .directoryChecksum = cover_->directoryChecksum, .pictures = cover_->pictures};
  }
  const epub::BundleBook& book = bundle_->Book();
  return {.bytes = book.epubBytes, .directoryChecksum = book.epubDirectoryChecksum, .pictures = book.pictures};
}

bool PagePictures::FindFile(std::uint16_t number, epub::BundleFile& file) noexcept {
  if (cover_ != nullptr) {
    file = cover_->file;
    return number == cover_->number && cover_->Shown();
  }
  if (number >= bundle_->Book().pictures) {
    return false;
  }
  const std::expected<epub::BundleFile, epub::BundleStatus> read = bundle_->ReadPicture(number);
  if (!read) {
    return false;
  }
  file = *read;
  return (file.flags & epub::kBundleFilePresent) != 0;
}

void PagePictures::Clear() noexcept {
#ifdef BN_PICTURE_JOBS
  if (auto* maker = std::get_if<draw::PictureMaker>(maker_.get())) {
    maker->Stop();
  }
#endif
  // No search finds a partly written picture, so PagePictures makes it again
  // when it next needs it. The file stays open for the next page's pictures,
  // but not for writing: a card can jump about in a long file quickly only
  // while it is open for reading (hw/esp32/sd_storage.cpp).
  cache_.Settle();
  CloseScans();
  if (epub_ == Epub::kClosed) {
    epub_ = Epub::kUnknown;
  }
  reading_ = kNone;
  count_ = 0;
  ownCount_ = 0;
  ownBytes_ = {};
  at_ = 0;
  makingOn_ = false;
  ReleaseDecoder();
}

void PagePictures::GiveBackMemory(bool keepOwn) noexcept {
  if (!keepOwn || count_ != 0 || ownCount_ == 0 || at_ != ownCount_) {
    Clear();
    epub_ = Epub::kUnknown;
  } else {
    epub_ = EpubFound() ? Epub::kClosed : Epub::kUnknown;
  }
  cache_.GatherIn({});
  FreeDecoder();
  sums_.reset();
  gather_.reset();
  kept_.reset();
}

bool PagePictures::ReleaseDecoderMemory() noexcept {
  if (!workspace_ || makingOn_) {
    return false;
  }
  if (epubFile_) {
    epub_ = EpubFound() ? Epub::kClosed : Epub::kUnknown;
    FreeDecoder();
  }
  return workspace_->RejoinPrimary();
}

void PagePictures::FreeDecoder() noexcept {
  if (epubFile_) {
    epubFile_->Close();
  }
  maker_.reset();
  entry_.reset();
  sum_.reset();
  archive_.reset();
  epubFile_.reset();
  errors_.reset();
  row_.reset();
  scaled_.reset();
  block_.reset();
  rows_.reset();
  pictureWindow_.reset();
  zipWindow_.reset();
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

std::uint32_t PagePictures::AddOwn(std::uint16_t number, std::uint16_t width, std::uint16_t height,
                                   std::span<std::uint8_t>& own, std::uint32_t& used) noexcept {
  if (width == 0 || height == 0 || width > pageWidth_ || width > kLargestOwn || height > kLargestOwn) {
    return kNone;
  }
  for (std::size_t i = 0; i < ownCount_; ++i) {
    const OwnPicture kept = Own(i);
    if (kept.number == number && kept.width == width && kept.height == height) {
      return kept.at;
    }
  }
  const std::size_t bytes = draw::PictureBytes(width, height);
  constexpr std::size_t kRecord = sizeof(OwnPicture);
  if (ownCount_ == kMostOwn || used > UINT16_MAX || own.size() < kRecord || used > own.size() - kRecord ||
      bytes > own.size() - kRecord - used) {
    return kNone;
  }
  if (ownCount_ == 0) {
    ownBytes_ = own;
  }
  std::fill_n(own.data() + used, bytes, std::uint8_t{0});
  const std::uint32_t at = used;
  own = own.first(own.size() - kRecord);
  PutOwn(ownCount_, OwnPicture{.number = number,
                               .width = static_cast<std::uint8_t>(width),
                               .height = static_cast<std::uint8_t>(height),
                               .at = static_cast<std::uint16_t>(at)});
  ++ownCount_;
  used += static_cast<std::uint32_t>(bytes);
  return at;
}

PagePictures::OwnPicture PagePictures::Own(std::size_t index) const noexcept {
  // The first record is last in the bytes.
  OwnPicture picture;
  std::memcpy(&picture, ownBytes_.data() + ownBytes_.size() - ((index + 1) * sizeof(OwnPicture)), sizeof(OwnPicture));
  return picture;
}

void PagePictures::PutOwn(std::size_t index, const OwnPicture& picture) noexcept {
  std::memcpy(ownBytes_.data() + ownBytes_.size() - ((index + 1) * sizeof(OwnPicture)), &picture, sizeof(OwnPicture));
}

bool PagePictures::ReadingMemory() noexcept {
  if (gather_) {
    return true;
  }
  auto* buffers = workspace_ ? &workspace_->PictureBuffers() : nullptr;
  kept_ = ArrayIn<std::uint8_t>(buffers, pageWidth_);
  gather_ = ArrayIn<std::uint8_t, alignof(std::uint32_t)>(buffers, kGatherBytes);
  if (!kept_ || !gather_) {
    kept_.reset();
    gather_.reset();
    return false;
  }
  cache_.GatherIn({gather_.get(), kGatherBytes});
  return true;
}

void PagePictures::ReleaseDecoder() noexcept {
  if (workspace_) {
    // The SVG maker also holds the ZIP window after reading its source.
    maker_.reset();
    entry_.reset();
    zipWindow_.reset();
  }
}

bool PagePictures::MakingMemory() noexcept {
  if (maker_) {
    return true;
  }
  auto* region = workspace_ ? &workspace_->Primary() : nullptr;
  auto* buffers = workspace_ ? &workspace_->PictureBuffers() : nullptr;
  if (workspace_ && !workspace_->PrepareDecoder()) {
    return false;
  }
  auto* scratch = workspace_ ? &workspace_->Scratch() : nullptr;
  zipWindow_ = ArrayIn<std::uint8_t>(scratch, core::Inflater::kWindowBytes);
  if (!epubFile_) {
    pictureWindow_ = ArrayIn<std::uint8_t>(region, draw::PngReader::kWindowBytes);
    const std::size_t rowBytes = RowBytesFor(pageWidth_);
    rows_ = ArrayIn<std::uint8_t>(region, rowBytes);
    block_ =
        ArrayIn<std::uint8_t, alignof(std::uint32_t)>(workspace_ ? &workspace_->Auxiliary() : nullptr, kBlockBytes);
    const std::size_t sums = draw::Scaler::SumsFor(pageWidth_);
    const std::size_t errors = draw::Ditherer::ErrorsFor(pageWidth_);
    // The sums share a region with the cache buffers. Until both
    // buffers go away the region cannot reuse the space for the sums.
    if (!sums_) {
      sums_ = ArrayIn<std::uint32_t>(buffers, sums);
    }
    scaled_ = ArrayIn<std::uint8_t>(region, pageWidth_);
    row_ = ArrayIn<std::uint8_t>(region, pageWidth_);
    errors_ = ArrayIn<std::int16_t>(region, errors);
    if (zipWindow_ && pictureWindow_ && rows_ && block_ && sums_ && scaled_ && row_ && errors_) {
      epubFile_ = MakeIn<core::BlockFile>(region, std::span{block_.get(), kBlockBytes});
      archive_ = MakeIn<epub::ZipArchive>(region);
      sum_ = MakeIn<epub::ZipDirectorySum>(region);
    }
  }
  if (sum_ && zipWindow_) {
    entry_ = MakeIn<epub::ZipEntryReader>(scratch, std::span{zipWindow_.get(), core::Inflater::kWindowBytes});
    maker_ = MakeIn<Maker>(scratch, std::in_place_type<draw::PictureMaker>, PictureMemory(), &clock_);
  }
  if (!epubFile_ || !archive_ || !sum_ || !entry_ || !maker_) {
    FreeDecoder();
    if (!workspace_) {
      sums_.reset();
    }
    return false;
  }
  return true;
}

draw::PictureMaker::Memory PagePictures::PictureMemory() const noexcept {
  return {
      .window = {pictureWindow_.get(), draw::PngReader::kWindowBytes},
      .rows = {rows_.get(), RowBytesFor(pageWidth_)},
      .sums = {sums_.get(), draw::Scaler::SumsFor(pageWidth_)},
      .scaled = {scaled_.get(), pageWidth_},
      .row = {row_.get(), pageWidth_},
      .errors = {errors_.get(), draw::Ditherer::ErrorsFor(pageWidth_)},
  };
}

draw::PictureMaker& PagePictures::Pictures() noexcept {
  auto* const maker = std::get_if<draw::PictureMaker>(maker_.get());
  return maker != nullptr ? *maker : maker_->emplace<draw::PictureMaker>(PictureMemory(), &clock_);
}

draw::DrawingMaker& PagePictures::Drawings() noexcept {
  auto* const maker = std::get_if<draw::DrawingMaker>(maker_.get());
  if (maker != nullptr) {
    return *maker;
  }
  static_assert(draw::DrawingMaker::kWindowBytes <= draw::PngReader::kWindowBytes);
  // The scaler's sums hold the part of the file being read, since a drawing is
  // not scaled. The ZIP reader has finished with its window when the drawing
  // maker needs memory for cells.
  const draw::DrawingMaker::Memory memory{
      .window = {pictureWindow_.get(), draw::PngReader::kWindowBytes},
      .rows = {rows_.get(), RowBytesFor(pageWidth_)},
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the sums' memory, as bytes.
      .input = {reinterpret_cast<std::uint8_t*>(sums_.get()),
                draw::Scaler::SumsFor(pageWidth_) * sizeof(std::uint32_t)},
      .afterSource = {zipWindow_.get(), core::Inflater::kWindowBytes},
      .errors = {errors_.get(), draw::Ditherer::ErrorsFor(pageWidth_)},
  };
  return maker_->emplace<draw::DrawingMaker>(memory, &clock_);
}

void PagePictures::BeginMaking() noexcept {
  at_ = 0;
  making_ = Making::kRecord;
  makingOn_ = Any();
}

bool PagePictures::MakeUntil(std::uint64_t until) noexcept {
  (void)core::RunSlice({clock_, until}, true, [this] {
#ifdef BN_PICTURE_JOBS
    return Step() && !(jobs_ && jobs_->Waiting());
#else
    return Step();
#endif
  });
  return makingOn_;
}

bool PagePictures::Step() noexcept {
  if (!makingOn_) {
    return false;
  }
  if (at_ >= count_ + ownCount_) {
    makingOn_ = false;
    ReleaseDecoder();
    return false;
  }
  MakeStep();
  return true;
}

void PagePictures::Done(const char* why) noexcept {
  cache_.End();
  CloseScans();
  Picture& picture = Current();
  picture.state = why == nullptr ? State::kKept : State::kNotShown;
  picture.note = why;
  if (at_ < ownCount_) {
    OwnPicture own = Own(at_);
    own.state = picture.state;
    own.note = why;
    own.made = picture.made;
    own.fileKind = picture.fileKind;
    own.makingUs = static_cast<std::uint32_t>(std::min<std::uint64_t>(picture.makingUs, UINT32_MAX));
    PutOwn(at_, own);
    if (why != nullptr) {
      // Paper, whatever of its rows were read.
      std::fill_n(ownBytes_.data() + own.at, draw::PictureBytes(own.width, own.height), std::uint8_t{0});
    }
  }
  ++at_;
  making_ = Making::kRecord;
}

void PagePictures::Stored(bool open) noexcept {
  CloseScans();
  Picture& picture = Current();
  if (at_ >= ownCount_) {
    picture.mark = open ? cache_.Where().value_or(draw::PictureCache::Mark{}) : cache_.Stored();
    Done(nullptr);
    return;
  }
  if (!open && cache_.Resume(picture.key, cache_.Stored(), 0) != draw::PictureCacheStatus::kOk) {
    Done("the cache did not hold it once it was stored");
    return;
  }
  ownRow_ = 0;
  making_ = Making::kOwnRows;
}

void PagePictures::OwnRowStep() noexcept {
  const std::span<std::uint8_t> kept(kept_.get(), draw::PictureCache::RowBytesFor(ownMaking_.key));
  const draw::PictureCacheStatus read = cache_.ReadRows(kept);
  if (read == draw::PictureCacheStatus::kDamaged && !ownMaking_.made) {
    // Makes it again at once, over the rows read so far. One that it has just
    // made and that reads back damaged, it leaves for the page's next visit.
    BeginEpub();
    return;
  }
  if (read != draw::PictureCacheStatus::kOk) {
    Done("the cache's copy of it is damaged");
    return;
  }
  const OwnPicture own = Own(at_);
  const unsigned bits = draw::PictureCache::BitsFor(levels_);
  const unsigned mask = (1U << bits) - 1U;
  std::uint8_t* const bytes = ownBytes_.data() + own.at;
  for (std::size_t x = 0; x < own.width; ++x) {
    const std::size_t bit = x * bits;
    const unsigned level = (std::uint32_t{kept[bit / 8]} >> (8U - bits - (bit % 8))) & mask;
    // As a glyph's picture holds it: two bits a pixel, the first in a byte's
    // top bits.
    const std::size_t to = ((std::size_t{ownRow_} * own.width) + x) * 2;
    const unsigned shift = 6U - (to % 8);
    bytes[to / 8] =
        static_cast<std::uint8_t>((bytes[to / 8] & ~(3U << shift)) | (std::uint32_t{inkOf_.at(level)} << shift));
  }
  ++ownRow_;
  if (ownRow_ == own.height) {
    Done(nullptr);
  }
}

void PagePictures::Fit(Picture& picture, draw::PictureSize size) noexcept {
  // Neither side is longer than the box's.
  picture.width = static_cast<std::uint16_t>(size.width);
  picture.height = static_cast<std::uint16_t>(size.height);
  picture.key.width = picture.width;
  picture.key.height = picture.height;
}

void PagePictures::BeginEpub() noexcept {
  if (!MakingMemory()) {
    Done("no memory to make it in");
    return;
  }
  Current().made = true;
  making_ = Making::kEpub;
}

bool PagePictures::OpenEntry() noexcept {
  // The EPUB stays open for all the pictures of the book. After a read that the
  // card failed, open it again before the next.
  if (epubFile_->Failed() && epubFile_->Reopen(storage_, epubPath_) != core::StorageStatus::kOk) {
    return false;
  }
  return entry_->Open(*epubFile_, Current().entry) == epub::ZipStatus::kOk;
}

bool PagePictures::BeginWrite() noexcept {
  // The panel reads the boxes later, so the cache must not write this picture
  // over an unlisted copy that an earlier box shows.
  std::array<std::uint32_t, kMostPictures> keep{};
  std::size_t needed = 0;
  for (std::size_t i = 0; ownCount_ + i < at_; ++i) {
    if (pictures_[i].state == State::kKept) {
      keep[needed++] = pictures_[i].mark.at;
    }
  }
  // A drawing has no size of its own that the cache could find it by.
  draw::PictureSize original;
  if (Current().fileKind != core::PictureKind::kSvg) {
    original = {.width = Pictures().Width(), .height = Pictures().Height()};
  }
  return cache_.BeginWrite(Current().key, {keep.data(), needed}, original) == draw::PictureCacheStatus::kOk;
}

void PagePictures::MakeStep() noexcept {
  if (making_ == Making::kRecord && at_ < ownCount_) {
    // One of the page's own pictures, made in the record that they share.
    const OwnPicture own = Own(at_);
    ownMaking_ = Picture{};
    ownMaking_.number = own.number;
    ownMaking_.width = own.width;
    ownMaking_.height = own.height;
  }
  Picture& picture = Current();
  const std::uint64_t started = clock_.NowUs();
  switch (making_) {
    case Making::kRecord: {
      const bool noBook = bundle_ == nullptr && cover_ == nullptr;
      if (noBook || !ReadingMemory()) {
        Done(noBook ? "no book" : "no memory to read it in");
        return;
      }
      epub::BundleFile file;
      if (!FindFile(picture.number, file)) {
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
          if (picture.fitted) {
            Done("a drawing, which the viewer does not fit to a box");
            return;
          }
          picture.fileKind = core::PictureKind::kSvg;
          break;
        default:
          Done("not a kind of picture that the viewer reads");
          return;
      }
      const Source source = BookSource();
      picture.entry = file.entry;
      picture.key = draw::PictureKey{
          .source = (std::uint64_t{source.directoryChecksum} << 32U) | file.entry.headerOffset,
          .sourceSize = file.entry.size,
          .sourceModified = file.entry.crc32,
          .width = picture.width,
          .height = picture.height,
          .levels = static_cast<std::uint16_t>(levels_),
          .turn = 0,
          .list = picture.number,
      };
      cache_.Use(picturesPath_, source.pictures, (std::uint64_t{source.directoryChecksum} << 32U) | source.bytes);
      if (picture.fitted) {
        if (cache_.BeginReadFitted(picture.key) == draw::PictureCacheStatus::kOk) {
          Fit(picture, {.width = picture.key.width, .height = picture.key.height});
          Stored(true);
          return;
        }
      } else if (cache_.BeginRead(picture.key) == draw::PictureCacheStatus::kOk) {
        Stored(true);
        return;
      }
      BeginEpub();
      if (making_ != Making::kEpub) {
        return;
      }
      break;
    }

    case Making::kEpub:
      if (epub_ == Epub::kUnknown || epub_ == Epub::kClosed) {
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
      if (picture.fileKind == core::PictureKind::kSvg) {
        BeginDrawing();
        if (making_ != Making::kDrawing) {
          return;
        }
        break;
      }
      Pictures().BeginHeader(*entry_, picture.fileKind);
      making_ = Making::kHeader;
      break;

    case Making::kHeader: {
      draw::PictureMaker& maker = Pictures();
      if (maker.Step()) {
        break;
      }
      if (!maker.HeaderKnown() || maker.Status() != draw::PictureMakeStatus::kOk) {
        Done(maker.Status() == draw::PictureMakeStatus::kUnreadable ? maker.ReaderStatusName()
                                                                    : draw::PictureMakeStatusName(maker.Status()));
        return;
      }
      picture.kind = maker.KindName();
      if (picture.fitted) {
        const draw::PictureSize original{.width = maker.Width(), .height = maker.Height()};
        Fit(picture, original.FittedTo({.width = picture.width, .height = picture.height}));
      }
      if (!OpenEntry()) {
        Done("the viewer cannot open its entry in the EPUB");
        return;
      }
      // Open the cache's file first. If it takes the last handle, the picture
      // maker can still read the first scan straight from the EPUB.
      if (!BeginWrite()) {
        Done("the cache failed to store it");
        return;
      }
      if (maker.WantsFile() && picture.entry.size <= kMostCopyBytes) {
        if (OpenScans()) {
          making_ = Making::kCopy;
          break;
        }
        picture.copyFailed = true;
      }
      BeginRows();
      if (making_ != Making::kRows) {
        return;
      }
      break;
    }

    case Making::kCopy:
      CopyStep();
      picture.copyingUs += clock_.NowUs() - started;
      if (making_ == Making::kRecord) {
        return;  // The picture is done with: its rows could not be begun.
      }
      break;

    case Making::kRows: {
      draw::PictureMaker& maker = Pictures();
      if (maker.Step()) {
        break;
      }
      picture.times = maker.Timing();
      picture.scans = maker.ScansDecoded();
      picture.scansLeftOut = maker.ScansLeftOut();
      picture.makingUs += clock_.NowUs() - started;
      if (!maker.Finished()) {
        // The maker did not read the whole picture: the card may have
        // failed, so the cache stores nothing.
        Done(maker.Status() == draw::PictureMakeStatus::kUnreadable ? maker.ReaderStatusName()
                                                                    : draw::PictureMakeStatusName(maker.Status()));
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

    case Making::kDrawing:
      if (Drawings().Step()) {
        break;
      }
      picture.makingUs += clock_.NowUs() - started;
      DrawingMade();
      return;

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

    case Making::kOwnRows:
      OwnRowStep();
      return;
  }
  picture.makingUs += clock_.NowUs() - started;
}

void PagePictures::BeginDrawing() noexcept {
  const Picture& picture = Current();
  // The cache's file first: it is the one that the picture cannot do without.
  if (!BeginWrite()) {
    Done("the cache failed to store it");
    return;
  }
  copyHeld_ = 0;  // An abandoned copy may have left some.
  draw::DrawingMaker& maker = Drawings();
  const bool recorded = maker.NeedsStore(picture.width, picture.height);
  if (recorded && !OpenScans()) {
    Done("the card failed to record it");
    return;
  }
  if (!maker.Make(*entry_, picture.width, picture.height, levels_, keptSink_, recorded ? &recording_ : nullptr)) {
    Done(draw::DrawingMakeStatusName(maker.Status()));
    return;
  }
  keptWell_ = true;
  making_ = Making::kDrawing;
}

void PagePictures::DrawingMade() noexcept {
  Picture& picture = Current();
  const draw::DrawingMaker& maker = Drawings();
  const draw::SvgReport& report = maker.Report();
  const draw::DrawingMaker::Times& times = maker.Timing();
  picture.times = {.reading = times.reading, .scaling = times.drawing, .dithering = times.dithering};
  picture.drawn = {.shapes = report.shapes, .strokes = report.strokes, .leftOut = report.leftOut};
  picture.kind = draw::SvgStatusName(maker.FileStatus());
  if (maker.Finished()) {
    // The drawing maker read the entry to its end, where the ZIP reader
    // checked its checksum.
    Keep();
  } else if (maker.Status() == draw::DrawingMakeStatus::kSourceFailed) {
    Done(epub::ZipStatusName(entry_->Status()));
  } else {
    Done(draw::DrawingMakeStatusName(maker.Status()));
  }
}

bool PagePictures::Recording::Append(std::span<const std::uint8_t> bytes) noexcept {
  if (bytes.size() > kGatherBytes - owner_.copyHeld_ && !Flush()) {
    return false;
  }
  std::ranges::copy(bytes, owner_.gather_.get() + owner_.copyHeld_);
  owner_.copyHeld_ += bytes.size();
  return true;
}

bool PagePictures::Recording::Flush() noexcept {
  const std::size_t held = owner_.copyHeld_;
  if (held == 0) {
    return true;
  }
  owner_.copyHeld_ = 0;
  if (owner_.storage_.WriteAt(owner_.scansFile_, owner_.copied_, {owner_.gather_.get(), held}) !=
      core::StorageStatus::kOk) {
    return false;
  }
  owner_.copied_ += static_cast<std::uint32_t>(held);
  return true;
}

bool PagePictures::Recording::ReadAt(std::uint32_t offset, std::span<std::uint8_t> bytes) noexcept {
  return Flush() && owner_.storage_.ReadAt(owner_.scansFile_, offset, bytes) == bytes.size();
}

bool PagePictures::OpenScans() noexcept {
  if (scansPath_.empty()) {
    scansFile_ = core::kNoFile;
    return false;
  }
  scansFile_ = storage_.Open(scansPath_, core::OpenMode::kCreate).value_or(core::kNoFile);
  if (scansFile_ == core::kNoFile) {
    return false;
  }
  copied_ = 0;
  copyHeld_ = 0;
  return true;
}

void PagePictures::CopyStep() noexcept {
  // The cache has begun the picture, and needs its buffer again only when the
  // first row arrives.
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
    // Only the copy failed. Start the entry again for the first scan, and begin
    // the picture in the cache again too: a card that rejects a write finishes
    // every file with anything unsynced (core/storage.h), as a new book's file
    // of pictures is here.
    Current().copyFailed = true;
    CloseScans();
    if (!OpenEntry()) {
      Done("the viewer cannot open its entry in the EPUB");
      return;
    }
    if (!BeginWrite()) {
      Done("the cache failed to store it");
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
  Picture& picture = Current();
  const std::uint64_t finishing = clock_.NowUs();
  // Another making of a picture whose copy failed would read every scan, so
  // the cache keeps this one for this page only.
  const bool kept = keptWell_ && cache_.FinishWrite(/*listed=*/!picture.copyFailed) == draw::PictureCacheStatus::kOk;
  picture.keepingUs += clock_.NowUs() - finishing;
  if (kept) {
    Stored(false);
  } else {
    Done("the cache failed to store it");
  }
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
  Picture& picture = Current();
  picture.copied = scansStore_.has_value();
  draw::PictureMaker& maker = Pictures();
  const bool begun = scansStore_ ? maker.Make(*scansStore_, picture.width, picture.height, levels_, keptSink_)
                                 : maker.Make(*entry_, picture.width, picture.height, levels_, keptSink_);
  if (!begun) {
    Done(draw::PictureMakeStatusName(maker.Status()));
    return;
  }
#ifdef BN_PICTURE_JOBS
  if (jobs_) {
    maker.UseJobs(*jobs_);
  }
#endif
  picture.readWidth = maker.ReadWidth();
  picture.readHeight = maker.ReadHeight();
  keptWell_ = true;
  making_ = Making::kRows;
}

void PagePictures::Kept::Row(std::uint32_t /*y*/, std::span<const std::uint8_t> gray) noexcept { owner_.KeepRow(gray); }

void PagePictures::KeepRow(std::span<const std::uint8_t> gray) noexcept {
  if (!keptWell_) {
    return;
  }
  const std::uint64_t started = clock_.NowUs();
  Picture& picture = Current();
  if (making_ == Making::kDrawing && !recording_.Flush()) {
    // The cache is about to use the memory in which the recording gathers.
    keptWell_ = false;
    return;
  }
  const std::size_t bytes = draw::PictureCache::RowBytesFor(picture.key);
  const std::span<std::uint8_t> kept(kept_.get(), bytes);
  PackLevels(gray, draw::PictureCache::BitsFor(levels_), levels_ - 1, kept);
  keptWell_ = cache_.WriteRows(kept) == draw::PictureCacheStatus::kOk;
  picture.keepingUs += clock_.NowUs() - started;
}

void PagePictures::LookStep() noexcept {
  const Source source = BookSource();
  if (epub_ == Epub::kSumming) {
    if (sum_->Step()) {
      return;
    }
    if (sum_->Status() == epub::ZipStatus::kOk && sum_->Checksum() == source.directoryChecksum) {
      epub_ = Epub::kFound;
      return;
    }
    archive_->Close();
    epubFile_->Close();
    epub_ = Epub::kLooking;
    return;
  }
  // The EPUB is checked once: a second look means that the file was not it.
  const auto isTheEpub = [this, &source]() noexcept {
    const std::expected<core::FileInfo, core::StorageStatus> info = storage_.Stat(bookEpub_);
    return info && !info->isDirectory && info->size == source.bytes;
  };
  if (!epubPath_.empty() || bookEpub_.empty() || !isTheEpub() ||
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
      draw::PictureCache::Mark& left = pictures_[reading_].mark;
      left = cache_.Where().value_or(left);
    }
    reading_ = kNone;
    draw::PictureCache::Mark mark = picture.mark;
    if (y < mark.rows) {
      mark.rows = 0;
      mark.crc = 0;
    }
    // From the top, the cache reads as much as its memory holds: most pictures
    // have none beside them.
    const std::uint32_t expected = mark.rows == 0 ? 0 : kBandRows;
    if (cache_.Resume(picture.key, mark, expected) != draw::PictureCacheStatus::kOk) {
      picture.state = State::kNotShown;
      picture.note = "the cache did not hold it when the panel showed the page";
      return false;
    }
    reading_ = index;
    nextRow_ = cache_.Rows();
  }
  // Reads and discards the rows before row `y`.
  while (nextRow_ <= y) {
    const draw::PictureCacheStatus read = cache_.ReadRows(kept);
    if (read != draw::PictureCacheStatus::kOk) {
      cache_.End();
      reading_ = kNone;
      picture.note = "the cache's copy of it is damaged";
      // Damage found at the last row changes nothing for the rest of this
      // page's showing: the panel already has the rows before it, and a strip
      // must be the same in each of the panel's passes (core::PanelPicture).
      // The cache lists the picture no more, so the page's next visit makes it
      // again.
      if (read != draw::PictureCacheStatus::kDamaged || nextRow_ + 1 != picture.height) {
        picture.state = State::kNotShown;
      }
      return false;
    }
    ++nextRow_;
  }
  if (nextRow_ == picture.height) {
    reading_ = kNone;  // The cache ends a read with the picture's last row.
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
