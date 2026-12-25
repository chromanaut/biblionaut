#include "reader/reading_order.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace {

using bn::reader::ReadingOrder;

TEST(ReadingOrder, GivesEachBookTheNumberItWasAddedWith) {
  ReadingOrder order;
  order.MakeRoom(3);
  order.Add("b.epub", 10, 7);
  order.Add("a.epub", 20, 9);
  order.Add("c.epub", 30, 0);
  EXPECT_EQ(order.ReadOf("b.epub", 10), 7U);
  EXPECT_EQ(order.ReadOf("A.EPUB", 20), 9U) << "a card takes the two for one name";
  EXPECT_EQ(order.ReadOf("c.epub", 30), 0U) << "it was never opened";
  EXPECT_EQ(order.ReadOf("d.epub", 40), 0U);
  EXPECT_EQ(order.Count(), 2U);
}

TEST(ReadingOrder, GivesABookThatWasAddedTwiceItsLatestNumber) {
  for (const bool latestFirst : {false, true}) {
    ReadingOrder order;
    order.MakeRoom(3);
    order.Add("b.epub", 10, 1);
    order.Add("a.epub", 20, latestFirst ? 9 : 5);
    order.Add("a.epub", 20, latestFirst ? 5 : 9);
    EXPECT_EQ(order.ReadOf("a.epub", 20), 9U);
  }
}

TEST(ReadingOrder, TakesAnEpubOfAnotherSizeForAnotherBook) {
  ReadingOrder order;
  order.MakeRoom(1);
  order.Add("a.epub", 10, 7);
  EXPECT_EQ(order.ReadOf("a.epub", 11), 0U);
}

TEST(ReadingOrder, PutsTheOpenBookBeforeEveryOther) {
  ReadingOrder order;
  order.Begin("Emma.epub");
  EXPECT_EQ(order.ReadOf("Emma.epub", 1), ReadingOrder::kOpen) << "with no room for any other";
  order.MakeRoom(2);
  order.Add("Emma.epub", 1, 3);
  order.Add("last.epub", 1, UINT32_MAX);
  EXPECT_EQ(order.ReadOf("Emma.epub", 1), ReadingOrder::kOpen);
  EXPECT_EQ(order.ReadOf("Emma.epub", 2), ReadingOrder::kOpen) << "of whatever size";
  EXPECT_EQ(order.ReadOf("EMMA.epub", 1), ReadingOrder::kOpenInOtherCase);
  EXPECT_LT(order.ReadOf("last.epub", 1), ReadingOrder::kOpenInOtherCase);

  order.Begin({});
  EXPECT_EQ(order.ReadOf("Emma.epub", 1), 0U);
  EXPECT_EQ(order.ReadOf("last.epub", 1), 0U);
  EXPECT_EQ(order.Count(), 0U);
}

TEST(ReadingOrder, KeepsTheBooksReadLastWhereThereAreMoreThanItHasRoomFor) {
  constexpr std::size_t kBooks = 2 * ReadingOrder::kMostBooks;
  // The numbers from 1 on, in an order that is not theirs.
  std::vector<std::uint32_t> numbers;
  numbers.reserve(kBooks);
  for (std::size_t book = 0; book < kBooks; ++book) {
    numbers.push_back(static_cast<std::uint32_t>(((book * 389) % kBooks) + 1));
  }
  ReadingOrder order;
  order.MakeRoom(kBooks);
  for (const std::uint32_t number : numbers) {
    order.Add(std::to_string(number), 0, number);
  }
  EXPECT_EQ(order.Count(), ReadingOrder::kMostBooks);
  for (const std::uint32_t number : numbers) {
    EXPECT_EQ(order.ReadOf(std::to_string(number), 0), number > ReadingOrder::kMostBooks ? number : 0U);
  }
}

}  // namespace
