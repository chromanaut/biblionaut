#include "reader/library_covers.h"

#include <algorithm>
#include <new>

#include "core/block_file.h"
#include "draw/font.h"
#include "reader/card_paths.h"
#include "reader/log_line.h"

namespace bn::reader {

struct LibraryCovers::OtherBook {
  // `bytes` are kBundleBytes, from a multiple of four.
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
    // The bundle's page begins at a multiple of four.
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
  count_ = 0;
}

void LibraryCovers::Begin(const Page& page) noexcept {
  Stop();
  books_ = page.books;
  openFirst_ = page.openFirst;
  openSize_ = page.openRoom;
  size_ = page.room;
  rows_.fill(std::nullopt);
  used_ = 0;
  row_ = 0;
  since_ = clock_.NowUs();
  found_ = 0;
  made_ = 0;
  without_ = 0;
  count_ = pictures_ == nullptr || bytes_.empty() ? 0 : std::min(page.books.size(), kMostRows);
  // Only a book that has been opened has a bundle. Where the page has one, each row
  // but the open book's has room for a cover.
  const std::size_t first = openFirst_ ? 1 : 0;
  const auto opened = [&page](std::size_t row) {
    return row < page.rows.size() && page.rows[row].known && !page.rows[row].isNew;
  };
  bool any = false;
  for (std::size_t row = first; row < count_; ++row) {
    any = any || opened(row);
  }
  for (std::size_t row = first; row < count_ && any; ++row) {
    rows_[row] = RowPicture{.blank = !opened(row)};
  }
  static_cast<void>(BeginRow());
}

bool LibraryCovers::BeginRow() noexcept {
  for (; row_ < count_; ++row_) {
    if (AtOpenBook()) {
      if (openBundle_ != nullptr) {
        BeginCover(*openBundle_, openPath_, openSize_);
        return true;
      }
    } else if (rows_[row_] == RowPicture{}) {
      stage_ = Stage::kOpen;
      return true;
    }
  }
  stage_ = Stage::kIdle;
  other_.reset();
  return false;
}

void LibraryCovers::BeginCover(epub::Bundle& bundle, std::string_view epubPath, RowPictureSize room) noexcept {
  pictures_->Book(bundle, epubPath);
  cover_.Use(bundle, *pictures_, room_.subspan(used_));
  cover_.Begin(room);
  stage_ = Stage::kCover;
}

bool LibraryCovers::Step() noexcept {
  switch (stage_) {
    case Stage::kIdle:
      return false;
    case Stage::kOpen:
      if (!OpenBundle()) {
        return EndRow(NoCover());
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
        return EndRow(NoCover());
      }
      BeginCover(bundle, BookPath(book.name), size_);
      return true;
    }
    case Stage::kCover:
      if (cover_.Step()) {
        return true;
      }
      if (const RowPictureSize size = cover_.Size(); !size.Empty()) {
        const RowPicture picture{.at = used_, .size = size};
        used_ += static_cast<std::uint32_t>(draw::PictureBytes(size.width, size.height));
        ++(cover_.Made() ? made_ : found_);
        return EndRow(picture);
      }
      if (cover_.Why() != nullptr) {
        LogFailure(cover_.Why());
        return EndRow(RowPicture{});
      }
      return EndRow(NoCover());
  }
  return false;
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

std::optional<RowPicture> LibraryCovers::NoCover() const noexcept {
  return AtOpenBook() ? std::nullopt : std::optional(RowPicture{.blank = true});
}

bool LibraryCovers::EndRow(std::optional<RowPicture> picture) noexcept {
  if (!picture || picture->blank) {
    ++without_;
  }
  rows_[row_] = picture;
  CloseBook();
  ++row_;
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

std::optional<RowPicture> LibraryCovers::Picture(std::size_t row) const noexcept {
  if (row >= count_) {
    return std::nullopt;
  }
  if (row == 0 && stage_ == Stage::kCover && AtOpenBook()) {
    return cover_.Picture();
  }
  return rows_[row];
}

void LibraryCovers::LogFailure(std::string_view why) noexcept {
  LogLine line;
  line.Text("library: could not make the cover in row ").Number(row_ + 1).Text(" of the page (").Text(why).Text(")");
  stream_.SendText(line.View());
}

void LibraryCovers::LogEnd() noexcept {
  LogLine line;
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
