#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/block_file.h"
#include "core/clock.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "epub/bundle.h"
#include "epub/place_file.h"
#include "epub/segment.h"
#include "layout/chapter_pager.h"

namespace bn::reader {

// The book viewer's books (reader/book_viewer.h): the bundles in the card's
// /pages (epub/bundle.h), the one open, and where each was left.
//
// The books are the files of the folder, in the order of their names,
// kMostBooks at the most: a name that begins with a dot is passed over, as
// the `._` files a Mac writes beside each file it copies to a card are, and
// so is one that ends in .epub, which is a book's, beside its bundle for
// its pictures. A book is opened a step at a time (OpenStep()); once it is,
// its count of chapters and its own language are read from its bundle.
//
// Where each book was left is kept in a file of its own, of the bundle's
// name, in the folder's .places (epub/place_file.h). It is read as the book
// is opened: a place of the same book's EPUB, and of a chapter the bundle
// has, is where the book is to be opened (Left()), and a line of log text
// says where, or why it is not used. The place of a page shown is kept, and
// saved when the viewer says, but only if it is not the place saved
// already; a line says it was saved and how long saving took, or why it
// could not be, and saving is tried again for the next place kept.
class BookShelf final {
 public:
  static constexpr std::string_view kFolder = "/pages";
  // Where the books' places are saved, a file for each, of the bundle's
  // name. It begins with a dot, and is passed over as the books are listed.
  static constexpr std::string_view kPlaces = "/pages/.places";
  // The most books of the folder that are listed.
  static constexpr std::size_t kMostBooks = 64;

  // `storage`, `clock` and `stream` have to outlast the shelf.
  BookShelf(core::Storage& storage, core::Clock& clock, core::TraceStream& stream) noexcept;
  ~BookShelf();
  BookShelf(const BookShelf&) = delete;
  BookShelf& operator=(const BookShelf&) = delete;

  // Lists the books of the folder.
  void List() noexcept;
  // The names of the books, in the order they are listed; which is open, and
  // its name; and where its bundle is.
  const std::vector<std::string>& Names() const noexcept { return names_; }
  std::size_t Book() const noexcept { return book_; }
  const std::string& Name() const noexcept { return names_[book_]; }
  std::string BundlePath() const;

  // Begins opening book `index`, whatever was open closed, and its place,
  // kept or read, forgotten: nothing if it is being opened, and why not if
  // it cannot be.
  std::string_view BeginOpen(std::size_t index) noexcept;
  // A step of opening it. False once it is open, or could not be.
  bool OpenStep() noexcept { return bundle_.Step(); }
  // Closes the open book's bundle, for something else to write to it, and
  // begins opening it again once that is done, the place kept or read
  // staying as it is: then OpenStep() and Opened() as for BeginOpen().
  void CloseBundle() noexcept;
  std::string_view BeginReopen() noexcept;
  // Once the steps are done: whether it is open, and then its count of
  // chapters and its own language read, a language that cannot be read
  // being taken as none named.
  bool Opened() noexcept;
  std::size_t Chapters() const noexcept { return chapters_; }
  std::string_view Language() const noexcept { return language_; }
  // The open book's bundle, and the file it is read through.
  epub::Bundle& Bundle() noexcept { return bundle_; }
  const epub::Bundle& Bundle() const noexcept { return bundle_; }
  core::BlockFile& File() noexcept { return file_; }

  // Reads where the open book was left. True if it is to be opened there,
  // at Left().
  bool ReadPlace() noexcept;
  const epub::SavedPlace& Left() const noexcept { return left_; }
  // Keeps the place of a page shown, of `chapter` and beginning at `first`,
  // whose first block began at `source` in the chapter's source document;
  // whether a place is kept and not yet saved; and saves it, if it is not
  // the one saved already.
  void KeepPlace(std::size_t chapter, layout::ChapterPlace first, std::uint32_t source) noexcept;
  bool PlaceKept() const noexcept { return kept_; }
  void SavePlace() noexcept;
  // How many places have been saved.
  std::size_t PlacesSaved() const noexcept { return placesSaved_; }

 private:
  // Where the open book's place is saved: nothing if the path would be too
  // long.
  std::string PlacePath() const;

  core::Storage& storage_;
  core::Clock& clock_;
  core::TraceStream& stream_;

  // The books, and the one that is open.
  std::vector<std::string> names_;
  std::size_t book_ = 0;
  std::array<std::uint8_t, 4096> fileBuffer_{};
  core::BlockFile file_{fileBuffer_};
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> bundlePage_{};
  epub::Bundle bundle_{bundlePage_};
  // Its own language, as its bundle has it, and its count of chapters.
  std::array<std::uint8_t, epub::kSegmentMostLanguage> languageRoom_{};
  std::string_view language_;
  std::size_t chapters_ = 0;

  // Where it was left, and the place of the page shown.
  epub::PlaceFile places_{storage_};
  epub::SavedPlace left_;     // Where it was left, as read.
  bool hasSaved_ = false;     // A place of the book is saved:
  epub::SavedPlace saved_;    // this one.
  bool kept_ = false;         // The place of the page last shown is to be saved:
  epub::SavedPlace pending_;  // this.
  bool placesMade_ = false;   // The folder of the places is there.
  std::size_t placesSaved_ = 0;
};

}  // namespace bn::reader
