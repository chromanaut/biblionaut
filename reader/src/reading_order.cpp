#include "reader/reading_order.h"

#include <algorithm>
#include <functional>
#include <new>
#include <span>

#include "core/text.h"
#include "epub/book_path.h"

namespace bn::reader {

void ReadingOrder::Begin(std::string_view open) noexcept {
  open_ = open;
  books_.reset();
  room_ = 0;
  count_ = 0;
}

void ReadingOrder::MakeRoom(std::size_t books) noexcept {
  count_ = 0;
  room_ = std::min(books, kMostBooks);
  books_.reset(room_ == 0 ? nullptr : new (std::nothrow) Book[room_]);
  if (!books_) {
    room_ = 0;
  }
}

std::uint32_t ReadingOrder::HashOf(std::string_view name, std::uint32_t bytes) noexcept {
  // An odd multiplier spreads the size over all bits, and gives no two sizes the
  // same number.
  constexpr std::uint32_t kSpread = 0x9E3779B1U;
  const std::uint64_t hash = epub::PathHash(name);
  return static_cast<std::uint32_t>(hash ^ (hash >> 32U)) ^ (bytes * kSpread);
}

void ReadingOrder::Add(std::string_view name, std::uint32_t bytes, std::uint32_t read) noexcept {
  if (read == 0 || room_ == 0) {
    return;
  }
  const std::span<Book> books(books_.get(), room_);
  if (count_ == room_) {
    if (read <= books.front().read) {
      return;
    }
    std::ranges::pop_heap(books, std::ranges::greater{}, &Book::read);
    --count_;
  }
  books[count_++] = {.hash = HashOf(name, bytes), .read = read};
  std::ranges::push_heap(books.first(count_), std::ranges::greater{}, &Book::read);
}

std::uint32_t ReadingOrder::ReadOf(std::string_view name, std::uint32_t bytes) const noexcept {
  if (!open_.empty() && core::SameButForCase(name, open_)) {
    return name == open_ ? kOpen : kOpenInOtherCase;
  }
  const std::uint32_t hash = HashOf(name, bytes);
  std::uint32_t read = 0;
  for (const Book& book : std::span<const Book>(books_.get(), count_)) {
    if (book.hash == hash) {
      read = std::max(read, book.read);
    }
  }
  return std::min(read, kOpenInOtherCase - 1);
}

}  // namespace bn::reader
