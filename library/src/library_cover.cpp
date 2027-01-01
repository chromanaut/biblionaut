#include "library/library_cover.h"

#include "epub/package.h"

namespace bn::reader {

void LibraryCover::Use(epub::Bundle& bundle, PagePictures& pictures, std::span<std::uint8_t> bytes) noexcept {
  Forget();
  bundle_ = &bundle;
  pictures_ = &pictures;
  bytes_ = bytes;
}

void LibraryCover::Use(const EpubCover& cover, PagePictures& pictures, std::span<std::uint8_t> bytes) noexcept {
  Forget();
  cover_ = &cover;
  pictures_ = &pictures;
  bytes_ = bytes;
}

void LibraryCover::Forget() noexcept {
  Stop();
  stage_ = Stage::kDue;
  bundle_ = nullptr;
  cover_ = nullptr;
  pictures_ = nullptr;
  bytes_ = {};
}

void LibraryCover::Begin(ui::RowPictureSize room) noexcept {
  room_ = room;
  size_ = {};
  made_ = false;
  why_ = nullptr;
  if (cover_ != nullptr) {
    Found(cover_->file, cover_->number);
    return;
  }
  search_.Begin();
  stage_ = Stage::kSearch;
}

bool LibraryCover::Step() noexcept {
  switch (stage_) {
    case Stage::kSearch:
      if (search_.Step(*bundle_)) {
        return true;
      }
      if (const std::optional<CoverSearch::Cover>& cover = search_.Found()) {
        Found(cover->file, cover->number);
        return Working();
      }
      return End(Stage::kNone);
    case Stage::kFit: {
      if (pictures_->Step()) {
        return true;
      }
      if (pictures_->StateOf(index_) != PagePictures::State::kKept) {
        return Fail(pictures_->Note(index_));
      }
      made_ = pictures_->Made(index_);
      // The casts are safe: the cover fits in room_, whose sides are at most
      // 255.
      return BeginRead({.width = static_cast<std::uint8_t>(pictures_->Width(index_)),
                        .height = static_cast<std::uint8_t>(pictures_->Height(index_))});
    }
    case Stage::kRead: {
      // If the cover is damaged in the cache, PagePictures makes it again in
      // this stage, and then sets bitmap.made.
      if (pictures_->Step()) {
        return true;
      }
      const PagePictures::BitmapRecord bitmap = pictures_->Bitmap(0);
      made_ = made_ || bitmap.made;
      return bitmap.state == PagePictures::State::kKept ? End(Stage::kReady) : Fail(bitmap.note);
    }
    default:
      return false;
  }
}

void LibraryCover::Stop() noexcept {
  if (Working()) {
    End(Stage::kDue);
  }
}

std::optional<ui::RowPicture> LibraryCover::Picture() const noexcept {
  if (stage_ == Stage::kReady) {
    return ui::RowPicture{.at = 0, .size = size_};
  }
  return Making() || stage_ == Stage::kFailed ? std::optional(ui::RowPicture{}) : std::nullopt;
}

void LibraryCover::Found(const epub::BundleFile& file, std::uint16_t number) noexcept {
  if (!CanBeFitted(static_cast<epub::MediaType>(file.kind)) || room_.Empty()) {
    End(Stage::kNone);
    return;
  }
  number_ = number;
  static_cast<void>(BeginFit());
}

bool LibraryCover::BeginFit() noexcept {
  pictures_->Clear();
  index_ = pictures_->AddFitted(number_, room_.width, room_.height);
  if (index_ == PagePictures::kNone) {
    return Fail("the page has no room for it");
  }
  pictures_->BeginMaking();
  stage_ = Stage::kFit;
  return true;
}

bool LibraryCover::BeginRead(ui::RowPictureSize size) noexcept {
  size_ = size;
  pictures_->Clear();
  std::span<std::uint8_t> room = bytes_;
  std::uint32_t used = 0;
  if (pictures_->AddBitmap(number_, size.width, size.height, room, used) == PagePictures::kNone) {
    return Fail("there is no room for its bytes");
  }
  pictures_->BeginMaking();
  stage_ = Stage::kRead;
  return true;
}

bool LibraryCover::Fail(const char* why) noexcept {
  why_ = why;
  return End(Stage::kFailed);
}

bool LibraryCover::End(Stage stage) noexcept {
  // TitleReader uses the same memory.
  pictures_->GiveBackMemory();
  stage_ = stage;
  return false;
}

}  // namespace bn::reader
