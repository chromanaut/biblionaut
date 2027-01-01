#include "books/page_pictures.h"

#include <algorithm>
#include <cstring>
#include <expected>
#include <type_traits>

#ifdef BN_PICTURE_JOBS
#include <new>
#endif

#include "books/gray_rows.h"
#include "core/inflate.h"
#include "core/work_slice.h"
#include "draw/font.h"
#include "epub/book_bundle.h"
#include "epub/package.h"

namespace bn::reader {

namespace {

// PagePictures copies a BitmapRecord into and out of the memory for bitmaps.
static_assert(std::is_trivially_copyable_v<PagePictures::BitmapRecord>);
// Where two boxes are side by side, the glyph panel reads this many rows of one
// before it goes on to the other.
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
      epub_(storage),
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
  picturesPath_ = PicturesPath(folder_, epubPath);
  epub_.Book(epubPath);
}

void PagePictures::NoBook() noexcept {
  Clear();
  cache_.Close();
  bundle_ = nullptr;
  cover_ = nullptr;
  epub_.Book({});
}

PagePictures::Source PagePictures::BookSource() const noexcept {
  if (cover_ != nullptr) {
    return {.epub = {.bytes = cover_->epubBytes, .directoryChecksum = cover_->directoryChecksum},
            .pictures = cover_->pictures};
  }
  const epub::BundleBook& book = bundle_->Book();
  return {.epub = {.bytes = book.epubBytes, .directoryChecksum = book.epubDirectoryChecksum},
          .pictures = book.pictures};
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
  // The cache does not list a picture that is only partly written, so
  // PagePictures makes it again when a page next needs it. Settle() leaves the
  // file open for the next page only if it is open for reading, because a seek
  // in a long file that is open for writing is slow (docs/picture-cache.md, The
  // open file).
  cache_.Settle();
  CloseScans();
  epub_.Forget();
  reading_ = kNone;
  count_ = 0;
  bitmapCount_ = 0;
  bitmapBytes_ = {};
  at_ = 0;
  makingOn_ = false;
  ReleaseDecoder();
}

void PagePictures::GiveBackMemory(bool keepBitmaps) noexcept {
  const bool keeps = keepBitmaps && count_ == 0 && bitmapCount_ != 0 && at_ == bitmapCount_;
  if (!keeps) {
    Clear();
  }
  cache_.GatherIn({});
  FreeDecoder();
  if (!keeps) {
    epub_.Forget();
  }
  sums_.reset();
  gather_.reset();
  kept_.reset();
}

bool PagePictures::ReleaseDecoderMemory() noexcept {
  if (!workspace_ || makingOn_) {
    return false;
  }
  if (epub_.Allocated()) {
    FreeDecoder();
  }
  return workspace_->RejoinPrimary();
}

void PagePictures::FreeDecoder() noexcept {
  maker_.reset();
  entry_.reset();
  epub_.Release();
  errors_.reset();
  row_.reset();
  scaled_.reset();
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

std::uint32_t PagePictures::AddBitmap(std::uint16_t number, std::uint16_t width, std::uint16_t height,
                                      std::span<std::uint8_t>& bitmaps, std::uint32_t& used) noexcept {
  if (width == 0 || height == 0 || width > pageWidth_ || width > kLargestBitmap || height > kLargestBitmap) {
    return kNone;
  }
  for (std::size_t i = 0; i < bitmapCount_; ++i) {
    const BitmapRecord kept = Bitmap(i);
    if (kept.number == number && kept.width == width && kept.height == height) {
      return kept.at;
    }
  }
  const std::size_t bytes = draw::PictureBytes(width, height);
  constexpr std::size_t kRecord = sizeof(BitmapRecord);
  if (bitmapCount_ == kMostBitmaps || used > UINT16_MAX || bitmaps.size() < kRecord ||
      used > bitmaps.size() - kRecord || bytes > bitmaps.size() - kRecord - used) {
    return kNone;
  }
  if (bitmapCount_ == 0) {
    bitmapBytes_ = bitmaps;
  }
  std::fill_n(bitmaps.data() + used, bytes, std::uint8_t{0});
  const std::uint32_t at = used;
  bitmaps = bitmaps.first(bitmaps.size() - kRecord);
  PutBitmap(bitmapCount_, BitmapRecord{.number = number,
                                       .width = static_cast<std::uint8_t>(width),
                                       .height = static_cast<std::uint8_t>(height),
                                       .at = static_cast<std::uint16_t>(at)});
  ++bitmapCount_;
  used += static_cast<std::uint32_t>(bytes);
  return at;
}

PagePictures::BitmapRecord PagePictures::Bitmap(std::size_t index) const noexcept {
  // The records are in reverse order, with the first at the end of the memory.
  BitmapRecord record;
  std::memcpy(&record, bitmapBytes_.data() + bitmapBytes_.size() - ((index + 1) * sizeof(BitmapRecord)),
              sizeof(BitmapRecord));
  return record;
}

void PagePictures::PutBitmap(std::size_t index, const BitmapRecord& record) noexcept {
  std::memcpy(bitmapBytes_.data() + bitmapBytes_.size() - ((index + 1) * sizeof(BitmapRecord)), &record,
              sizeof(BitmapRecord));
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
    // Free the maker first: a drawing's maker uses the ZIP reader's window.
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
  if (!epub_.Allocated()) {
    pictureWindow_ = ArrayIn<std::uint8_t>(region, draw::PngReader::kWindowBytes);
    const std::size_t rowBytes = RowBytesFor(pageWidth_);
    rows_ = ArrayIn<std::uint8_t>(region, rowBytes);
    const std::size_t sums = draw::Scaler::SumsFor(pageWidth_);
    const std::size_t errors = draw::Ditherer::ErrorsFor(pageWidth_);
    // The sums share a region with the cache's buffers, and a region reuses its
    // space only once all of it is free. So keep the sums while the buffers are
    // allocated.
    if (!sums_) {
      sums_ = ArrayIn<std::uint32_t>(buffers, sums);
    }
    scaled_ = ArrayIn<std::uint8_t>(region, pageWidth_);
    row_ = ArrayIn<std::uint8_t>(region, pageWidth_);
    errors_ = ArrayIn<std::int16_t>(region, errors);
    if (zipWindow_ && pictureWindow_ && rows_ && sums_ && scaled_ && row_ && errors_) {
      static_cast<void>(epub_.Allocate(workspace_ ? &workspace_->Auxiliary() : nullptr, region));
    }
  }
  if (epub_.Allocated() && zipWindow_) {
    entry_ = MakeIn<epub::ZipEntryReader>(scratch, std::span{zipWindow_.get(), core::Inflater::kWindowBytes});
    maker_ = MakeIn<Maker>(scratch, std::in_place_type<draw::PictureMaker>, PictureMemory(), &clock_);
  }
  if (!entry_ || !maker_) {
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
  // A drawing is not scaled, so its maker reads the file into the memory for
  // the scaler's sums. It needs memory for its cells only after the end of the
  // file, when the ZIP reader no longer needs its window.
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
  (void)core::RunSlice({clock_, until}, true, [this] { return Step() && !WaitingForJob(); });
  return makingOn_;
}

bool PagePictures::Step() noexcept {
  if (!makingOn_) {
    return false;
  }
  if (at_ >= count_ + bitmapCount_) {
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
  if (at_ < bitmapCount_) {
    BitmapRecord bitmap = Bitmap(at_);
    bitmap.state = picture.state;
    bitmap.note = why;
    bitmap.made = picture.made;
    bitmap.fileKind = picture.fileKind;
    bitmap.makingUs = static_cast<std::uint32_t>(std::min<std::uint64_t>(picture.makingUs, UINT32_MAX));
    PutBitmap(at_, bitmap);
    if (why != nullptr) {
      // Leave the picture's space blank, without the rows read so far.
      std::fill_n(bitmapBytes_.data() + bitmap.at, draw::PictureBytes(bitmap.width, bitmap.height), std::uint8_t{0});
    }
  }
  ++at_;
  making_ = Making::kRecord;
}

void PagePictures::Stored(bool open) noexcept {
  CloseScans();
  Picture& picture = Current();
  if (at_ >= bitmapCount_) {
    picture.mark = open ? cache_.Where().value_or(draw::PictureCache::Mark{}) : cache_.Stored();
    Done(nullptr);
    return;
  }
  if (!open && cache_.Resume(picture.key, cache_.Stored(), 0) != draw::PictureCacheStatus::kOk) {
    Done("the cache did not hold it once it was stored");
    return;
  }
  bitmapRow_ = 0;
  making_ = Making::kBitmapRows;
}

void PagePictures::BitmapRowStep() noexcept {
  const std::span<std::uint8_t> kept(kept_.get(), draw::PictureCache::RowBytesFor(currentBitmap_.key));
  const draw::PictureCacheStatus read = cache_.ReadRows(kept);
  if (read == draw::PictureCacheStatus::kDamaged && !currentBitmap_.made) {
    // Make the picture again at once, over the rows read so far. Do this only
    // once, because a card can damage every read.
    BeginEpub();
    return;
  }
  if (read != draw::PictureCacheStatus::kOk) {
    Done("the cache's copy of it is damaged");
    return;
  }
  const BitmapRecord bitmap = Bitmap(at_);
  const unsigned bits = draw::PictureCache::BitsFor(levels_);
  const unsigned mask = (1U << bits) - 1U;
  std::uint8_t* const bytes = bitmapBytes_.data() + bitmap.at;
  for (std::size_t x = 0; x < bitmap.width; ++x) {
    const std::size_t bit = x * bits;
    const unsigned level = (std::uint32_t{kept[bit / 8]} >> (8U - bits - (bit % 8))) & mask;
    // The format of a glyph's bitmap: two bits per pixel, with the first pixel
    // in a byte's highest bits.
    const std::size_t to = ((std::size_t{bitmapRow_} * bitmap.width) + x) * 2;
    const unsigned shift = 6U - (to % 8);
    bytes[to / 8] =
        static_cast<std::uint8_t>((bytes[to / 8] & ~(3U << shift)) | (std::uint32_t{inkOf_.at(level)} << shift));
  }
  ++bitmapRow_;
  if (bitmapRow_ == bitmap.height) {
    Done(nullptr);
  }
}

void PagePictures::Fit(Picture& picture, draw::PictureSize size) noexcept {
  // The size fits in the box, whose sides are 16-bit numbers.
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

bool PagePictures::BeginWrite() noexcept {
  // The panel reads the boxes later, so the cache must not write this picture
  // over an unlisted copy that an earlier box shows.
  std::array<std::uint32_t, kMostPictures> keep{};
  std::size_t needed = 0;
  for (std::size_t i = 0; bitmapCount_ + i < at_; ++i) {
    if (pictures_[i].state == State::kKept) {
      keep[needed++] = pictures_[i].mark.at;
    }
  }
  // The cache records the original's size, by which BeginReadFitted() finds the
  // picture for a box. A drawing has no such size.
  draw::PictureSize original;
  if (Current().fileKind != core::PictureKind::kSvg) {
    original = {.width = Pictures().Width(), .height = Pictures().Height()};
  }
  return cache_.BeginWrite(Current().key, {keep.data(), needed}, original) == draw::PictureCacheStatus::kOk;
}

void PagePictures::MakeStep() noexcept {
  if (making_ == Making::kRecord && at_ < bitmapCount_) {
    // The current picture is a bitmap. Make it in the record that the bitmaps
    // share.
    const BitmapRecord bitmap = Bitmap(at_);
    currentBitmap_ = Picture{};
    currentBitmap_.number = bitmap.number;
    currentBitmap_.width = bitmap.width;
    currentBitmap_.height = bitmap.height;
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
          .source = (std::uint64_t{source.epub.directoryChecksum} << 32U) | file.entry.headerOffset,
          .sourceSize = file.entry.size,
          .sourceModified = file.entry.crc32,
          .width = picture.width,
          .height = picture.height,
          .levels = static_cast<std::uint16_t>(levels_),
          .turn = 0,
          .list = picture.number,
      };
      cache_.Use(picturesPath_, source.pictures,
                 (std::uint64_t{source.epub.directoryChecksum} << 32U) | source.epub.bytes);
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

    case Making::kEpub: {
      // BookEpub reads the EPUB's directory into the cache's gather buffer,
      // which the cache does not use during the search.
      const BookEpub::Search search = epub_.Step(BookSource().epub, {gather_.get(), kGatherBytes});
      if (search == BookEpub::Search::kMore) {
        break;
      }
      if (search == BookEpub::Search::kAbsent) {
        Done("the viewer did not find its EPUB");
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
    }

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
        return;  // CopyStep() has ended the picture.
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
        // The maker did not read the whole picture, perhaps because the card
        // failed, so do not keep it.
        Done(maker.Status() == draw::PictureMakeStatus::kUnreadable ? maker.ReaderStatusName()
                                                                    : draw::PictureMakeStatusName(maker.Status()));
        return;
      }
      if (keptWell_ && !picture.copied) {
        // The decoder may have stopped before the end of the entry, where the
        // ZIP reader checks the checksum. CopyStep() has checked that of a
        // copy.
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
        // The entry could not be read to its end, or its bytes do not have the
        // checksum that is in the picture's key.
        Done(epub::ZipStatusName(entry_->Status()));
      }
      return;

    case Making::kBitmapRows:
      BitmapRowStep();
      return;
  }
  picture.makingUs += clock_.NowUs() - started;
}

void PagePictures::BeginDrawing() noexcept {
  const Picture& picture = Current();
  // Open the cache's file first, because every drawing needs it.
  if (!BeginWrite()) {
    Done("the cache failed to store it");
    return;
  }
  copyHeld_ = 0;  // An abandoned copy may have left bytes there.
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
    // Only the copy failed, so make the picture from its first scan. Begin it
    // in the cache again too: once a card has rejected a write, every open file
    // with unsynced bytes fails (core/storage.h), and the file of pictures may
    // have some.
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
  // The maker no longer needs the room for rows, so read into that. Read()
  // returns 0 at the entry's end, and a negative number once a read has failed.
  static_assert(kLeastRowBytes >= kGatherBytes);
  return entry_->Read({rows_.get(), kGatherBytes}) <= 0 || entry_->Finished();
}

void PagePictures::Keep() noexcept {
  Picture& picture = Current();
  const std::uint64_t finishing = clock_.NowUs();
  // A picture whose copy failed is a soft one. Store it unlisted, so that the
  // next visit to the page tries the copy again.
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
    // The cache is about to use the buffer in which the recording gathers.
    keptWell_ = false;
    return;
  }
  const std::size_t bytes = draw::PictureCache::RowBytesFor(picture.key);
  const std::span<std::uint8_t> kept(kept_.get(), bytes);
  PackLevels(gray, draw::PictureCache::BitsFor(levels_), levels_ - 1, kept);
  keptWell_ = cache_.WriteRows(kept) == draw::PictureCacheStatus::kOk;
  picture.keepingUs += clock_.NowUs() - started;
}

bool PagePictures::Row(std::uint32_t index, std::uint32_t y, std::span<std::uint8_t> ink) noexcept {
  if (index >= count_ || pictures_[index].state != State::kKept || ink.size() != pictures_[index].width) {
    return false;
  }
  Picture& picture = pictures_[index];
  const std::size_t bytes = draw::PictureCache::RowBytesFor(picture.key);
  const std::span<std::uint8_t> kept(kept_.get(), bytes);
  if (reading_ != index || y < nextRow_) {
    // The glyph panel has moved on to another box, or has begun another pass.
    // Record how far the last box was read, so that its next read continues
    // there.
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
    // From the first row, the cache may read as much as its buffer holds,
    // because most boxes have no other box beside them.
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
      // If only the last row shows the damage, go on returning the other rows
      // during this visit, because each pass of the panel must get the same
      // rows (core::PanelPicture). The cache no longer lists the picture, so
      // PagePictures makes it again at the next visit.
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
