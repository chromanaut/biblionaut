#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string_view>

namespace bn::reader {

// Gives each book a number for the order of the library's list: first the open
// book, then the books that the reader has opened, the most recent first, and
// then the others by name. The shelf lists books with higher numbers first
// (BookShelf::BeginList()).
//
// The library fills this from its index (LibraryIndex::BeginOrder()) before it
// first lists the folder, and does not change it afterward, so that all pages
// of the list have the same order.
//
// Keeps the kMostBooks books read last, in 8 bytes of the heap each. The list
// shows books read before those by name or, if the allocation fails, all books
// except the open book.
class ReadingOrder final {
 public:
  static constexpr std::size_t kMostBooks = 512;
  // The number of the open book, and the number of a book whose name differs
  // from the open book's only in the case of ASCII letters. A card treats the
  // two as the same name, but a folder on a computer can hold both.
  static constexpr std::uint32_t kOpen = std::numeric_limits<std::uint32_t>::max();
  static constexpr std::uint32_t kOpenInOtherCase = kOpen - 1;

  // Forgets every book. `open` is the file name of the open book's EPUB, or
  // empty. The text must stay valid until the next Begin().
  void Begin(std::string_view open) noexcept;
  // Allocates room for `books` books, but at most kMostBooks. Call this before
  // Add(), which otherwise does nothing.
  void MakeRoom(std::size_t books) noexcept;
  // Adds a book with the name and the size of its EPUB. A higher `read` is more
  // recent. Does nothing if `read` is 0, which is a book that the reader has
  // never opened. The size distinguishes the book from another that has
  // replaced it under the same name (books/library_index.h).
  void Add(std::string_view name, std::uint32_t bytes, std::uint32_t read) noexcept;
  // Returns a book's number, or 0 if the order does not have the book. Two
  // books with the same 32-bit hash have the same number.
  std::uint32_t ReadOf(std::string_view name, std::uint32_t bytes) const noexcept;
  // Returns how many books Add() has kept.
  std::size_t Count() const noexcept { return count_; }

 private:
  struct Book {
    std::uint32_t hash;
    std::uint32_t read;
  };
  static std::uint32_t HashOf(std::string_view name, std::uint32_t bytes) noexcept;

  std::string_view open_;
  // A heap as std::push_heap() makes it, with the book read longest ago first.
  std::unique_ptr<Book[]> books_;
  std::size_t room_ = 0;
  std::size_t count_ = 0;
};

}  // namespace bn::reader
