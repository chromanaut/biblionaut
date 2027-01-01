#pragma once

#include <cstddef>
#include <utility>

#include "books/page_route.h"
#include "core/storage.h"
#include "core/trace_stream.h"

namespace bn::reader {

// Turns some pages of each book without a reader, to time the book viewer on a
// device (docs/book-tour.md). The tour chooses the next request, and the viewer
// decides when to act on it.
class BookTour final {
 public:
  using Asked = PageRoute::Asked;

  // How many pages the tour shows in each book, including the first page,
  // before it turns back.
  static constexpr std::size_t kForward = 6;
  // How many pages the tour then turns back.
  static constexpr std::size_t kBack = 2;

  // Starts a tour. Call this before the viewer starts.
  void Begin() noexcept { on_ = true; }
  // Returns whether the viewer started on a tour. This stays true after the
  // tour is done. While it is true, the viewer neither reads nor saves the
  // place, the settings, or the open chapter's page count, and records no
  // statistics.
  bool On() const noexcept { return on_; }
  bool Done() const noexcept { return done_; }
  bool Running() const noexcept { return on_ && !done_; }

  // Chooses the next request of a running tour. Call this after the viewer has
  // shown a page, or has found that the request leads to none.
  void MoveOn() noexcept;
  // Returns whether a request is waiting until the viewer has no other work.
  bool Waiting() const noexcept { return asks_ != Asked::kNothing; }
  // Returns the request and clears it.
  Asked Take() noexcept { return std::exchange(asks_, Asked::kNothing); }
  // Discards the request, after the panel failed.
  void Drop() noexcept { asks_ = Asked::kNothing; }

  // The viewer calls AskForBook() when it leaves a book. TakeBookAsked() then
  // returns true once, and the screen switcher opens the next book.
  void AskForBook() noexcept { bookAsked_ = true; }
  bool TakeBookAsked() noexcept { return std::exchange(bookAsked_, false); }

  // Ends the tour and logs that it is done. If `listed` is not kOk, it logs
  // instead that the switcher could not list the books.
  void End(core::StorageStatus listed, core::TraceStream& stream) noexcept;

 private:
  bool on_ = false;
  bool done_ = false;
  bool bookAsked_ = false;
  Asked asks_ = Asked::kNothing;
  std::size_t steps_ = 0;  // How many pages and requests the tour has counted in the open book.
};

}  // namespace bn::reader
