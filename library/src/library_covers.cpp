#include "library/library_covers.h"

#include <algorithm>
#include <new>
#include <utility>

#include "books/card_paths.h"
#include "core/block_file.h"
#include "core/log_line.h"
#include "draw/font.h"

namespace bn::reader {

struct LibraryCovers::OtherBook {
  // `bytes` holds kBundleBytes, and its address is a multiple of four.
  explicit OtherBook(std::span<std::uint8_t> bytes) noexcept
      : file(bytes.subspan(epub::kBundlePageBytes)), bundle(bytes.first(epub::kBundlePageBytes)) {}

  core::BlockFile file;
  epub::Bundle bundle;
};

LibraryCovers::LibraryCovers(core::Storage& storage, core::Clock& clock, core::TraceStream& stream) noexcept
    : storage_(storage), clock_(clock), stream_(stream) {}

LibraryCovers::~LibraryCovers() = default;

void LibraryCovers::Use(PagePictures& pictures, std::span<std::uint8_t> bytes) noexcept {
  Forget();
  pictures_ = &pictures;
  bytes_ = bytes;
  room_ = bytes;
  if (bytes.size() > kBundleBytes) {
    const std::size_t end = bytes.size() - kBundleBytes;
    // The address of the bundle's page must be a multiple of four.
    const std::size_t past = reinterpret_cast<std::uintptr_t>(bytes.subspan(end).data()) % 4;
    if (past < end) {
      room_ = bytes.first(end - past);
      bundle_ = bytes.subspan(end - past, kBundleBytes);
    }
  }
}

void LibraryCovers::UseOpen(epub::Bundle& bundle, std::string_view epubPath) {
  openBundle_ = &bundle;
  openPath_ = epubPath;
}

void LibraryCovers::Forget() noexcept {
  Stop();
  pictures_ = nullptr;
  bytes_ = {};
  room_ = {};
  bundle_ = {};
  openBundle_ = nullptr;
  openPath_.clear();
  books_ = {};
  index_ = nullptr;
  count_ = 0;
}

void LibraryCovers::Begin(const Page& page) noexcept {
  Stop();
  books_ = page.books;
  index_ = page.index;
  openFirst_ = page.openFirst;
  openSize_ = page.openRoom;
  size_ = page.room;
  rows_.fill(std::nullopt);
  due_.reset();
  inRecord_.reset();
  used_ = 0;
  BeginLog();
  count_ = pictures_ == nullptr || bytes_.empty() ? 0 : std::min(page.books.size(), kMostRows);
  if (openFirst_ && count_ != 0) {
    due_.set(0);
  }
  for (std::size_t row = 0; row < std::min(count_, page.rows.size()); ++row) {
    Expect(row, page.rows[row]);
  }
  static_cast<void>(BeginRow());
}

void LibraryCovers::AddRow(std::size_t row, const BookRow& known) noexcept {
  if (row >= count_) {
    return;
  }
  // If the row has a frame or a cover, its cover is already due or done.
  if (const std::optional<ui::RowPicture>& picture = rows_[row]; picture && !picture->blank) {
    return;
  }
  Expect(row, known);
  if (!Working() && due_.any()) {
    BeginLog();
    static_cast<void>(BeginRow());
  }
}

void LibraryCovers::Expect(std::size_t row, const BookRow& known) noexcept {
  // A book that has been opened has a bundle, even if the library must read its
  // title again.
  const bool opened = known.known && !known.isNew;
  const bool isNew = known.isNew && known.cover && !known.NeedsTitle() && index_ != nullptr;
  if ((openFirst_ && row == 0) || (!opened && !isNew)) {
    return;
  }
  for (std::size_t other = openFirst_ ? 1 : 0; other < count_; ++other) {
    if (!rows_[other]) {
      rows_[other] = ui::RowPicture{.blank = true};
    }
  }
  rows_[row] = ui::RowPicture{};
  due_.set(row);
  inRecord_.set(row, isNew);
}

void LibraryCovers::BeginLog() noexcept {
  since_ = clock_.NowUs();
  found_ = 0;
  made_ = 0;
  without_ = 0;
}

bool LibraryCovers::BeginRow() noexcept {
  for (row_ = 0; row_ < count_; ++row_) {
    if (!due_[row_]) {
      continue;
    }
    if (AtOpenBook() && openBundle_ != nullptr) {
      BeginCover(*openBundle_, openPath_, openSize_);
    } else {
      stage_ = inRecord_[row_] ? Stage::kRecord : Stage::kOpen;
    }
    return true;
  }
  stage_ = Stage::kIdle;
  other_.reset();
  return false;
}

template <typename Source>
void LibraryCovers::BeginCover(Source& source, std::string_view epubPath, ui::RowPictureSize room) noexcept {
  pictures_->Book(source, epubPath);
  cover_.Use(source, *pictures_, room_.subspan(used_));
  cover_.Begin(room);
  stage_ = Stage::kCover;
}

bool LibraryCovers::Step() noexcept {
  switch (stage_) {
    case Stage::kIdle:
      return false;
    case Stage::kRecord:
      if (const std::optional<EpubCover> cover = index_->ReadCover(row_)) {
        recorded_ = *cover;
        BeginCover(std::as_const(recorded_), BookPath(books_[row_].name), RowRoom());
        return true;
      }
      LogFailure("the card failed");
      return EndRow(ui::RowPicture{});
    case Stage::kOpen:
      if (!OpenBundle()) {
        return TryRecord();
      }
      stage_ = Stage::kOpening;
      return true;
    case Stage::kOpening: {
      epub::Bundle& bundle = other_->bundle;
      if (bundle.Step()) {
        return true;
      }
      const ListedBook& book = books_[row_];
      if (!bundle.IsOpen() || bundle.Book().epubBytes != book.epub.bytes) {
        return TryRecord();
      }
      BeginCover(bundle, BookPath(book.name), RowRoom());
      return true;
    }
    case Stage::kCover:
      if (cover_.Step()) {
        return true;
      }
      if (const ui::RowPictureSize size = cover_.Size(); !size.Empty()) {
        const ui::RowPicture picture{.at = used_, .size = size};
        used_ += static_cast<std::uint32_t>(draw::PictureBytes(size.width, size.height));
        ++(cover_.Made() ? made_ : found_);
        return EndRow(picture);
      }
      if (cover_.Why() != nullptr) {
        LogFailure(cover_.Why());
        return EndRow(ui::RowPicture{});
      }
      return TryRecord();
  }
  return false;
}

bool LibraryCovers::TryRecord() noexcept {
  const std::span<const BookRow> known = index_ != nullptr ? index_->Rows() : std::span<const BookRow>();
  if (inRecord_[row_] || row_ >= known.size() || !known[row_].cover) {
    return EndRow(NoCover());
  }
  CloseBook();
  inRecord_.set(row_);
  stage_ = Stage::kRecord;
  return true;
}

bool LibraryCovers::OpenBundle() noexcept {
  if (!other_) {
    if (!bundle_.empty()) {
      other_.reset(new (std::nothrow) OtherBook(bundle_));
    }
    if (!other_) {
      LogFailure("no memory to open its bundle");
      return false;
    }
  }
  const std::string path = BundlePathOf(BookPath(books_[row_].name));
  return other_->file.Open(storage_, path, core::OpenMode::kRead) == core::StorageStatus::kOk &&
         other_->bundle.BeginOpen(other_->file) == epub::BundleStatus::kOk;
}

std::optional<ui::RowPicture> LibraryCovers::NoCover() const noexcept {
  return AtOpenBook() ? std::nullopt : std::optional(ui::RowPicture{.blank = true});
}

bool LibraryCovers::EndRow(std::optional<ui::RowPicture> picture) noexcept {
  if (!picture || picture->blank) {
    ++without_;
  }
  rows_[row_] = picture;
  due_.reset(row_);
  CloseBook();
  if (BeginRow()) {
    return true;
  }
  LogEnd();
  return false;
}

void LibraryCovers::CloseBook() noexcept {
  cover_.Forget();
  pictures_->NoBook();
  if (other_) {
    other_->bundle.Close();
    other_->file.Close();
  }
}

void LibraryCovers::Stop() noexcept {
  if (!Working()) {
    return;
  }
  CloseBook();
  other_.reset();
  stage_ = Stage::kIdle;
}

std::optional<ui::RowPicture> LibraryCovers::Picture(std::size_t row) const noexcept {
  if (row >= count_) {
    return std::nullopt;
  }
  if (row == 0 && stage_ == Stage::kCover && AtOpenBook()) {
    return cover_.Picture();
  }
  return rows_[row];
}

void LibraryCovers::LogFailure(std::string_view why) noexcept {
  core::LogLine line;
  line.Text("library: could not make the cover in row ").Number(row_ + 1).Text(" of the page (").Text(why).Text(")");
  stream_.SendText(line.View());
}

void LibraryCovers::LogEnd() noexcept {
  core::LogLine line;
  line.Text("library: made ")
      .Count(made_, " cover", " covers")
      .Text(" and found ")
      .Number(found_)
      .Text(" in ")
      .Number((clock_.NowUs() - since_) / 1000)
      .Text(" ms; ")
      .Count(without_, " book has none", " books have none");
  stream_.SendText(line.View());
}

}  // namespace bn::reader
