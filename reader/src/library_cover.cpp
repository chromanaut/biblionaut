#include "reader/library_cover.h"

#include "epub/package.h"

namespace bn::reader {
namespace {

// Whether PagePictures fits such a file to a box. It does not fit a drawing.
bool CanBeFitted(const epub::BundleFile& file) noexcept {
  switch (static_cast<epub::MediaType>(file.kind)) {
    case epub::MediaType::kJpeg:
    case epub::MediaType::kPng:
    case epub::MediaType::kGif:
      return true;
    default:
      return false;
  }
}

}  // namespace

void LibraryCover::Use(epub::Bundle& bundle, PagePictures& pictures, std::span<std::uint8_t> bytes) noexcept {
  Forget();
  bundle_ = &bundle;
  pictures_ = &pictures;
  bytes_ = bytes;
}

void LibraryCover::Forget() noexcept {
  Stop();
  stage_ = Stage::kDue;
  bundle_ = nullptr;
  pictures_ = nullptr;
  bytes_ = {};
}

void LibraryCover::Begin(RowPictureSize room, RowPictureSize known) noexcept {
  room_ = room;
  size_ = known;
  made_ = false;
  fitted_ = false;
  why_ = nullptr;
  search_.Begin();
  stage_ = Stage::kSearch;
}

bool LibraryCover::Step() noexcept {
  switch (stage_) {
    case Stage::kSearch:
      if (!search_.Step(*bundle_)) {
        Found();
      }
      return Working();
    case Stage::kFit: {
      if (pictures_->Step()) {
        return true;
      }
      if (pictures_->StateOf(index_) != PagePictures::State::kKept) {
        return Fail(pictures_->Note(index_));
      }
      made_ = pictures_->Made(index_);
      // Neither side is longer than the room's, which is at most 255.
      return BeginRead({.width = static_cast<std::uint8_t>(pictures_->Width(index_)),
                        .height = static_cast<std::uint8_t>(pictures_->Height(index_))});
    }
    case Stage::kRead: {
      if (pictures_->Step()) {
        if (pictures_->AtEpub() && !fitted_) {
          // The cache has lost it. PagePictures makes a copy that is damaged after
          // this again at once.
          pictures_->GiveBackMemory();
          return BeginFit();
        }
        return true;
      }
      const PagePictures::OwnPicture own = pictures_->Own(0);
      made_ = made_ || own.made;
      return own.state == PagePictures::State::kKept ? End(Stage::kReady) : Fail(own.note);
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

std::optional<RowPicture> LibraryCover::Picture() const noexcept {
  if (stage_ == Stage::kReady) {
    return RowPicture{.at = 0, .size = size_};
  }
  return Making() || stage_ == Stage::kFailed ? std::optional(RowPicture{}) : std::nullopt;
}

bool LibraryCover::Fills(RowPictureSize size) const noexcept {
  return !size.Empty() && ((size.width == room_.width && size.height <= room_.height) ||
                           (size.height == room_.height && size.width <= room_.width));
}

void LibraryCover::Found() noexcept {
  const std::optional<CoverSearch::Cover>& cover = search_.Found();
  if (!cover || !CanBeFitted(cover->file) || room_.Empty()) {
    End(Stage::kNone);
    return;
  }
  number_ = cover->number;
  static_cast<void>(Fills(size_) ? BeginRead(size_) : BeginFit());
}

bool LibraryCover::BeginFit() noexcept {
  fitted_ = true;
  pictures_->Clear();
  index_ = pictures_->AddFitted(number_, room_.width, room_.height);
  if (index_ == PagePictures::kNone) {
    return Fail("the page has no room for it");
  }
  pictures_->BeginMaking();
  stage_ = Stage::kFit;
  return true;
}

bool LibraryCover::BeginRead(RowPictureSize size) noexcept {
  size_ = size;
  pictures_->Clear();
  std::span<std::uint8_t> room = bytes_;
  std::uint32_t used = 0;
  if (pictures_->AddOwn(number_, size.width, size.height, room, used) == PagePictures::kNone) {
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
  // The library reads titles in the same memory.
  pictures_->GiveBackMemory();
  stage_ = stage;
  return false;
}

}  // namespace bn::reader
