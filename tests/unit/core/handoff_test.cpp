#include "core/handoff.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <thread>

namespace {

using bn::core::Handoff;

struct Request {
  std::uint32_t round = 0;
  bool stop = false;  // Whether the worker must stop after this request.
};

struct Result {
  std::uint32_t round = 0;
  std::uint64_t sum = 0;
};

TEST(Handoff, AcceptsNoMoreWorkUntilTheWorkerIsDone) {
  Handoff<Request, Result> handoff;
  EXPECT_FALSE(handoff.Busy());
  EXPECT_EQ(handoff.Take(), std::nullopt);  // There is no request yet.
  EXPECT_EQ(handoff.LastResult().round, 0u);

  ASSERT_TRUE(handoff.Give(Request{.round = 7, .stop = false}));
  EXPECT_TRUE(handoff.Busy());
  EXPECT_FALSE(handoff.Give(Request{.round = 8, .stop = false}));
  const std::optional<Request> taken = handoff.Take();
  if (!taken) {
    FAIL() << "the worker took no request";
  }
  EXPECT_EQ(taken->round, 7u);  // The first request, and not the rejected one.
  EXPECT_TRUE(handoff.Busy());  // Take() does not finish the work.

  handoff.Done(Result{.round = 7, .sum = 70});
  EXPECT_FALSE(handoff.Busy());
  EXPECT_EQ(handoff.Take(), std::nullopt);
  EXPECT_EQ(handoff.LastResult().round, 7u);
  EXPECT_EQ(handoff.LastResult().sum, 70u);
  EXPECT_TRUE(handoff.Give(Request{.round = 8, .stop = false}));
}

// Two threads pass work back and forth, like the T5's loop and its refresh task
// on two cores. The giver writes one block, which the worker reads, and the
// worker writes another, which the giver reads. Only the handoff orders these
// accesses. In the `threads` preset, ThreadSanitizer reports any access that
// the handoff does not order, even if the values are correct.
TEST(Handoff, PassesWorkAndItsSharedDataBackAndForthBetweenTwoThreads) {
  constexpr std::uint32_t kRounds = 2000;
  constexpr std::size_t kWords = 64;
  Handoff<Request, Result> handoff;
  std::array<std::uint32_t, kWords> given{};
  std::array<std::uint32_t, kWords> made{};

  std::thread worker([&handoff, &given, &made] {
    for (;;) {
      const std::optional<Request> request = handoff.Take();
      if (!request) {
        std::this_thread::yield();
        continue;
      }
      if (request->stop) {
        handoff.Done(Result{.round = request->round, .sum = 0});
        return;
      }
      std::uint64_t sum = 0;
      for (std::size_t i = 0; i < kWords; ++i) {
        sum += given[i];
        made[i] = (given[i] * 2) + 1;
      }
      handoff.Done(Result{.round = request->round, .sum = sum});
    }
  });

  std::uint32_t wrong = 0;
  std::uint32_t refused = 0;
  for (std::uint32_t round = 1; round <= kRounds; ++round) {
    for (std::size_t i = 0; i < kWords; ++i) {
      given[i] = round + static_cast<std::uint32_t>(i);
    }
    if (!handoff.Give(Request{.round = round, .stop = false})) {
      ++refused;
      continue;
    }
    while (handoff.Busy()) {
      std::this_thread::yield();
    }
    // The sum of round + i for i from 0 to kWords - 1.
    const std::uint64_t sum = (std::uint64_t{kWords} * round) + ((kWords * (kWords - 1)) / 2);
    bool right = handoff.LastResult().round == round && handoff.LastResult().sum == sum;
    for (std::size_t i = 0; i < kWords; ++i) {
      right = right && made[i] == (given[i] * 2) + 1;
    }
    wrong += right ? 0 : 1;
  }
  EXPECT_TRUE(handoff.Give(Request{.round = kRounds + 1, .stop = true}));
  worker.join();
  EXPECT_FALSE(handoff.Busy());
  EXPECT_EQ(handoff.LastResult().round, kRounds + 1);
  EXPECT_EQ(refused, 0u);
  EXPECT_EQ(wrong, 0u);
}

}  // namespace
