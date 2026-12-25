#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string_view>

namespace bn::reader {

// The order in which the library lists the books: the open book, then the books
// that have been read, the one read last first, and then the others by their
// names. This gives each book a number, and the shelf lists the books with
// higher numbers first (BookShelf::BeginList()).
//
// The library fills it in from its index before it first lists the folder
// (LibraryIndex::BeginOrder()), and then keeps it as it is until it ends, so
// that all pages of the list are of one order.
//
// It keeps 8 bytes on the heap for each book, of the kMostBooks read last at
// most. The books read before those, and all of them where the heap has no room,
// are among the others.
class ReadingOrder final {
 public:
  static constexpr std::size_t kMostBooks = 512;
  // The number of the open book, and of one whose name differs from the open
  // book's only in the case of ASCII letters. A card takes the two for one name,
  // but a folder on a computer can hold both.
  static constexpr std::uint32_t kOpen = std::numeric_limits<std::uint32_t>::max();
  static constexpr std::uint32_t kOpenInOtherCase = kOpen - 1;

  // Forgets every book. `open` is the name of the open book's EPUB, or empty,
  // and must outlast the order's use of it.
  void Begin(std::string_view open) noexcept;
  // Allocates room for `books` books, or for kMostBooks where that is fewer. It
  // has no room without this.
  void MakeRoom(std::size_t books) noexcept;
  // Adds a book, by the name and the size of its EPUB. `read` says how recently
  // it was read: a later number is more recent, and 0 is a book never opened,
  // which the order does not keep. The size tells the book from another of that
  // name, which has not been read (reader/library_index.h).
  void Add(std::string_view name, std::uint32_t bytes, std::uint32_t read) noexcept;
  // The number of a book: 0 for one that it does not keep. It takes one book for
  // another where their hashes of 32 bits are the same.
  std::uint32_t ReadOf(std::string_view name, std::uint32_t bytes) const noexcept;
  // How many books it keeps, besides the open one.
  std::size_t Count() const noexcept { return count_; }

 private:
  struct Book {
    std::uint32_t hash;
    std::uint32_t read;
  };
  static std::uint32_t HashOf(std::string_view name, std::uint32_t bytes) noexcept;

  std::string_view open_;
  // A heap, in the sense of std::push_heap(), with the book read longest ago
  // first.
  std::unique_ptr<Book[]> books_;
  std::size_t room_ = 0;
  std::size_t count_ = 0;
};

}  // namespace bn::reader
