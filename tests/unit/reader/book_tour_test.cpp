#include "books/book_tour.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "core/frame.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "stream_fakes.h"
#include "trace_fakes.h"

namespace {

using bn::reader::BookTour;
using Asked = BookTour::Asked;

// What the tour requests in one book, where each request leads to a page.
std::vector<Asked> RequestsInOneBook(BookTour& tour) {
  std::vector<Asked> requests;
  while (requests.empty() || requests.back() != Asked::kBook) {
    tour.MoveOn();
    if (!tour.Waiting()) {
      return requests;
    }
    requests.push_back(tour.Take());
  }
  return requests;
}

TEST(BookTour, ShowsSixPagesForwardAndTwoBackInEachBook) {
  BookTour tour;
  tour.Begin();
  // The first page of a book is on the panel before the tour requests one.
  const std::vector<Asked> expected{Asked::kNextPage, Asked::kNextPage,     Asked::kNextPage,     Asked::kNextPage,
                                    Asked::kNextPage, Asked::kPreviousPage, Asked::kPreviousPage, Asked::kBook};
  EXPECT_EQ(RequestsInOneBook(tour), expected);
  EXPECT_EQ(RequestsInOneBook(tour), expected);
}

TEST(BookTour, RequestsNothingWhereTheViewerIsNotOnATour) {
  BookTour tour;
  EXPECT_FALSE(tour.On());
  EXPECT_FALSE(tour.Running());
  tour.MoveOn();
  EXPECT_FALSE(tour.Waiting());
  EXPECT_EQ(tour.Take(), Asked::kNothing);
}

TEST(BookTour, KeepsARequestUntilTheViewerActsOnItOrThePanelFails) {
  BookTour tour;
  tour.Begin();
  EXPECT_FALSE(tour.Waiting());
  tour.MoveOn();
  EXPECT_TRUE(tour.Waiting());
  EXPECT_EQ(tour.Take(), Asked::kNextPage);
  EXPECT_FALSE(tour.Waiting());
  tour.MoveOn();
  tour.Drop();
  EXPECT_FALSE(tour.Waiting());
  EXPECT_TRUE(tour.Running());
}

TEST(BookTour, PassesEachRequestForABookToTheScreenSwitcherOnce) {
  BookTour tour;
  tour.Begin();
  EXPECT_FALSE(tour.TakeBookAsked());
  tour.AskForBook();
  EXPECT_TRUE(tour.TakeBookAsked());
  EXPECT_FALSE(tour.TakeBookAsked());
}

TEST(BookTour, LogsWhyItEndsAndThenRequestsNothing) {
  struct End {
    bn::core::StorageStatus listed;
    std::string line;
  };
  for (const End& end : {End{.listed = bn::core::StorageStatus::kOk, .line = "book: the tour is done."},
                         End{.listed = bn::core::StorageStatus::kFailed,
                             .line = "book: the tour stopped: cannot list the books (failed)"}}) {
    SCOPED_TRACE(end.line);
    bn::test::TraceFixture<16> trace;
    bn::test::FakeSink sink;
    bn::core::TraceStream stream(trace.tracer, sink);
    BookTour tour;
    tour.Begin();
    tour.End(end.listed, stream);
    EXPECT_TRUE(tour.Done());
    EXPECT_FALSE(tour.Running());
    // The viewer still leaves the reader's place and settings alone.
    EXPECT_TRUE(tour.On());
    tour.MoveOn();
    EXPECT_FALSE(tour.Waiting());
    const std::vector<bn::test::StreamItem> items = bn::test::ParseStream(sink.received);
    ASSERT_EQ(items.size(), 1U);
    EXPECT_EQ(items[0].type, bn::core::FrameType::kText);
    EXPECT_EQ(items[0].Text(), end.line);
  }
}

}  // namespace
