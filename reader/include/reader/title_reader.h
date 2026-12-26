#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "core/storage.h"
#include "reader/epub_cover.h"
#include "reader/workspace.h"

namespace bn::reader {

// Reads the title and the author of a book in the books folder from its EPUB,
// and finds its cover there, for the library's row of a book that has never been
// opened. It makes no bundle and writes nothing: it reads the package file, and
// looks for the cover in the ZIP file's directory
// (epub::PackageExtent::kNamesAndCover). Where it finds one that a row can show,
// it also computes the directory's checksum, by which PagePictures recognizes the
// EPUB later.
//
// Call Take(), then Begin() for a book and Step() until it returns false, for
// one book after another, and Release() at the end. A step opens the file, finds
// its ZIP directory, does one step of the package reader, or reads a block of the
// directory for the checksum, so it reads at most five blocks of 4 KB from the
// card.
//
// It borrows about 66 KB between Take() and Release(): from the part of the
// reader workspace that decodes pictures and imports chapters, or from the heap
// where there is no workspace.
//
// Used by one task at a time.
class TitleReader final {
 public:
  // How reading a book ended.
  enum class Result : std::uint8_t {
    kRead,        // Title(), Author() and Cover() are what the book names, or empty.
    kUnreadable,  // The file is no EPUB, or a damaged one. Reading it again ends in the same way.
    kCardFailed,  // The card failed, or the file is gone.
  };

  explicit TitleReader(core::Storage& storage, ReaderWorkspace* workspace = nullptr) noexcept;
  TitleReader(const TitleReader&) = delete;
  TitleReader& operator=(const TitleReader&) = delete;
  ~TitleReader();

  // Borrows the memory, unless it has it already. Returns false if it is not
  // free.
  [[nodiscard]] bool Take() noexcept;
  // Returns the memory, and gives up the book being read.
  void Release() noexcept;

  // Begins reading the book whose file is called `name`. Reads nothing yet. Only
  // while it has the memory.
  void Begin(std::string_view name) noexcept;
  // Does one step. Returns false once the reading is over.
  [[nodiscard]] bool Step() noexcept;
  bool Reading() const noexcept { return stage_ != Stage::kIdle; }

  // Once the reading is over, until the next Begin() or Release().
  Result Ended() const noexcept { return result_; }
  std::string_view Title() const noexcept;
  std::string_view Author() const noexcept;
  // The cover, or one that is not Shown() where the book has none that a row can
  // show.
  const EpubCover& Cover() const noexcept { return cover_; }

 private:
  struct Window;
  struct Work;
  enum class Stage : std::uint8_t { kIdle, kOpen, kFind, kRead, kSum };

  bool End(Result result) noexcept;
  // Keeps what the package says of the cover. Returns whether a row can show it.
  bool KeepCover() noexcept;

  core::Storage& storage_;
  ReaderWorkspace* workspace_;
  // The window that the package inflates through, and everything else.
  WorkspacePtr<Window> window_;
  WorkspacePtr<Work> work_;
  std::string path_;
  EpubCover cover_;
  Stage stage_ = Stage::kIdle;
  Result result_ = Result::kCardFailed;
};

}  // namespace bn::reader
