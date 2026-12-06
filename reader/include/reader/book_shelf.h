#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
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
// /pages (epub/bundle.h), and the EPUBs there that have none yet; the one
// open, and where each was left.
//
// The books are the files of the folder, in the order of their names,
// kMostBooks at the most: a name that begins with a dot is passed over, as
// the `._` files a Mac writes beside each file it copies to a card are. An
// EPUB (a name that ends in .epub, in any case) is the same book as a
// bundle of its name beside it, the bundle's name with .bundle or without
// it, and is not listed apart from it; an EPUB with no bundle beside it is
// listed as the bundle it is to have, its name with .bundle for .epub. A
// book is opened a step at a time (OpenStep()); once it is, its count of
// chapters and its own language are read from its bundle.
//
// A book whose bundle cannot be used is to be made again from its EPUB
// (ToBeMade()), which the viewer does with the book importer: one listed
// for an EPUB that has no bundle yet; one whose bundle is of another version
// of the format, damaged, or no bundle at all; and one whose bundle is not
// of the EPUB beside it. That is looked at each time the book is opened,
// once its bundle is: the EPUB has to be as long as the bundle says, and
// its ZIP directory have the checksum the bundle says
// (epub::ZipDirectorySum), which is summed a step at a time in memory taken
// from the heap for it (about 8.5 KB) and given back after. When it was
// last written is not looked at, since a bundle made on a computer has the
// computer's time for it and one made on a device the card's. Without the
// memory, the bundle is taken as it is.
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

  // Why the book being opened is to be made again from its EPUB, if it is.
  enum class Remake : std::uint8_t {
    kNo,
    kNoBundle,   // It was listed for an EPUB that has no bundle beside it.
    kUnusable,   // Its bundle is of another version of the format, damaged, or no bundle.
    kOtherEpub,  // The EPUB beside its bundle is not the one it was made of.
  };

  // `storage`, `clock` and `stream` have to outlast the shelf.
  BookShelf(core::Storage& storage, core::Clock& clock, core::TraceStream& stream) noexcept;
  ~BookShelf();
  BookShelf(const BookShelf&) = delete;
  BookShelf& operator=(const BookShelf&) = delete;

  // Lists the books of the folder.
  void List() noexcept;
  // The names of the books, in the order they are listed; which is open, and
  // its name; where its bundle is; and where the EPUB beside it is, if one
  // is, as it was listed.
  const std::vector<std::string>& Names() const noexcept { return names_; }
  std::size_t Book() const noexcept { return book_; }
  const std::string& Name() const noexcept { return names_[book_]; }
  std::string BundlePath() const;
  std::string EpubBesidePath() const;

  // Begins opening book `index`, whatever was open closed, and its place,
  // kept or read, forgotten: nothing if it is being opened, and why not if
  // it cannot be.
  std::string_view BeginOpen(std::size_t index) noexcept;
  // A step of opening it, and of looking at the EPUB beside it. False once
  // it is open, or could not be.
  bool OpenStep() noexcept;
  // Closes the open book's bundle, for something else to write to it, and
  // begins opening it again once that is done, the place kept or read
  // staying as it is: then OpenStep() and Opened() as for BeginOpen().
  void CloseBundle() noexcept;
  std::string_view BeginReopen() noexcept;
  // Once the steps are done: whether it is open, and then its count of
  // chapters and its own language read, a language that cannot be read
  // being taken as none named.
  bool Opened() noexcept;
  // Whether it is to be made again from its EPUB instead, and why; and,
  // where its bundle cannot be used, why not. Its file is closed.
  Remake ToBeMade() const noexcept { return remake_; }
  epub::BundleStatus Unusable() const noexcept { return unusable_; }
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
  // What sums the ZIP directory of the EPUB beside a bundle: had from the
  // heap while it does, and given back.
  struct EpubCheck;

  // Where the open book's place is saved: nothing if the path would be too
  // long.
  std::string PlacePath() const;
  // The bundle being opened is to be made again, for `why`: its file is
  // closed.
  void ToMakeAgain(Remake why) noexcept;
  // Begins looking at the EPUB beside the bundle just opened, and a step of
  // that. True while there is more to do.
  bool BeginCheck() noexcept;
  bool CheckStep() noexcept;

  core::Storage& storage_;
  core::Clock& clock_;
  core::TraceStream& stream_;

  // The books, the EPUB beside each, if any, and the one that is open.
  std::vector<std::string> names_;
  std::vector<std::string> epubs_;
  std::size_t book_ = 0;
  // Whether it is being opened; why it is to be made again, if it is; and
  // the EPUB beside it: being looked at, or found to be its own since it
  // was last chosen, which is not looked at again as it is opened again.
  bool opening_ = false;
  Remake remake_ = Remake::kNo;
  epub::BundleStatus unusable_ = epub::BundleStatus::kOk;
  std::unique_ptr<EpubCheck> check_;
  bool checked_ = false;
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
