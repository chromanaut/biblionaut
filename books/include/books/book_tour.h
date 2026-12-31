#pragma once

#include <cstddef>
#include <utility>

#include "books/page_route.h"
#include "core/storage.h"
#include "core/trace_stream.h"

namespace bn::reader {

// A tour moves the book viewer through some pages of each book by itself, to
// time it on a device with nobody at the buttons. The tour chooses what to
// request next and knows whether it is done. The viewer decides when to act
// on a request. See docs/book-tour.md.
class BookTour final {
 public:
  using Asked = PageRoute::Asked;

  // How many pages the tour shows forward in each book, the first page among
  // them, and then how many back.
  static constexpr std::size_t kForward = 6;
  static constexpr std::size_t kBack = 2;

  // Call before the viewer starts.
  void Begin() noexcept { on_ = true; }
  // Whether the viewer started on a tour. It then neither reads nor saves a
  // place, the settings or the open chapter's page count, and adds nothing to
  // the reading statistics, even once the tour is done.
  bool On() const noexcept { return on_; }
  bool Done() const noexcept { return done_; }
  bool Running() const noexcept { return on_ && !done_; }

  // The viewer has shown a page, or keeps the page shown because what the tour
  // requested leads to none: a running tour chooses its next request.
  void MoveOn() noexcept;
  // Whether a request waits for the viewer to finish its work ahead.
  bool Waiting() const noexcept { return asks_ != Asked::kNothing; }
  // The viewer acts on the request, which then waits no longer.
  Asked Take() noexcept { return std::exchange(asks_, Asked::kNothing); }
  // The panel failed, so the request leads to no page.
  void Drop() noexcept { asks_ = Asked::kNothing; }

  // The viewer has left the open book, and the screen switcher opens the one
  // after it. TakeBookAsked() returns true once for each AskForBook().
  void AskForBook() noexcept { bookAsked_ = true; }
  bool TakeBookAsked() noexcept { return std::exchange(bookAsked_, false); }

  // Ends the tour and logs it. A `listed` other than kOk is why the switcher
  // could not list the books.
  void End(core::StorageStatus listed, core::TraceStream& stream) noexcept;

 private:
  bool on_ = false;
  bool done_ = false;
  bool bookAsked_ = false;
  Asked asks_ = Asked::kNothing;
  std::size_t steps_ = 0;  // In the open book.
};

}  // namespace bn::reader
