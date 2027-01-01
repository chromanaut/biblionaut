#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "books/epub_cover.h"
#include "books/workspace.h"
#include "core/storage.h"

namespace bn::reader {

// Reads a book's title, its author, and the location of its cover from its
// EPUB, for the book's record in the library's index. It writes nothing to the
// card. docs/title-reader.md explains the design.
//
// Call Take() first. For each book, call Begin(), and then Step() until it
// returns false. Call Release() after the last book. A step reads at most five
// blocks of 4 KB from the card.
//
// Between Take() and Release(), it holds memory from the workspace's Primary()
// and Scratch() regions, which PagePictures and the importer also use. Without
// a workspace, it allocates that memory on the heap.
//
// Used by one task at a time.
class TitleReader final {
 public:
  enum class Result : std::uint8_t {
    kRead,        // Title(), Author(), and Cover() are valid. Each is empty if the EPUB has none.
    kUnreadable,  // The file is damaged or is not an EPUB. Another attempt would end in the same way.
    kCardFailed,  // The card failed, or the file is gone.
  };

  explicit TitleReader(core::Storage& storage, ReaderWorkspace* workspace = nullptr) noexcept;
  TitleReader(const TitleReader&) = delete;
  TitleReader& operator=(const TitleReader&) = delete;
  ~TitleReader();

  // Borrows the memory, unless this object has it already. Returns false if the
  // memory is not free.
  [[nodiscard]] bool Take() noexcept;
  // Returns the memory, and abandons the book that it is reading.
  void Release() noexcept;

  // Prepares to read the EPUB named `name` in the books folder. Call this only
  // after Take() has returned true.
  void Begin(std::string_view name) noexcept;
  // Does one step. Returns false at the end, and Ended() then returns the
  // result.
  [[nodiscard]] bool Step() noexcept;
  bool Reading() const noexcept { return stage_ != Stage::kIdle; }

  // The results are valid after Step() returns false, until the next Begin() or
  // Release().
  Result Ended() const noexcept { return result_; }
  std::string_view Title() const noexcept;
  std::string_view Author() const noexcept;
  // Returns the cover. Its Shown() is false if the library can show none.
  const EpubCover& Cover() const noexcept { return cover_; }

 private:
  struct Window;
  struct Work;
  enum class Stage : std::uint8_t { kIdle, kOpen, kFind, kRead, kSum };

  bool End(Result result) noexcept;
  // Copies the location of the cover from the package to cover_. Returns
  // whether the library can show that cover.
  bool KeepCover() noexcept;

  core::Storage& storage_;
  ReaderWorkspace* workspace_;
  WorkspacePtr<Window> window_;  // The ZIP reader and its window.
  WorkspacePtr<Work> work_;
  std::string path_;
  EpubCover cover_;
  Stage stage_ = Stage::kIdle;
  Result result_ = Result::kCardFailed;
};

}  // namespace bn::reader
