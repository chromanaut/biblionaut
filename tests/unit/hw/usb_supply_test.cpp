#include "hw/usb_supply.h"

#include <gtest/gtest.h>

namespace {

using bn::hw::Supply;
using bn::hw::SupplyPoll;

// A part that gives `answer` and counts how often it is asked.
struct FakePart {
  Supply answer = Supply::kBattery;
  int asked = 0;

  Supply operator()() {
    ++asked;
    return answer;
  }
};

TEST(SupplyPoll, AsksAtTheFirstCallAndThenOnceAnInterval) {
  SupplyPoll poll;
  FakePart part;
  const auto ask = [&part] { return part(); };
  EXPECT_FALSE(poll.Present(5, ask));
  EXPECT_EQ(part.asked, 1);

  part.answer = Supply::kUsb;
  EXPECT_FALSE(poll.Present(5 + SupplyPoll::kAskEveryUs - 1, ask));
  EXPECT_EQ(part.asked, 1);
  EXPECT_TRUE(poll.Present(5 + SupplyPoll::kAskEveryUs, ask));
  EXPECT_EQ(part.asked, 2);
}

TEST(SupplyPoll, KeepsItsAnswerWhileThePartDoesNotAnswer) {
  SupplyPoll poll;
  FakePart part{.answer = Supply::kUnknown, .asked = 0};
  const auto ask = [&part] { return part(); };
  EXPECT_FALSE(poll.Present(0, ask));

  part.answer = Supply::kUsb;
  EXPECT_TRUE(poll.Present(SupplyPoll::kAskEveryUs, ask));
  part.answer = Supply::kUnknown;
  EXPECT_TRUE(poll.Present(2 * SupplyPoll::kAskEveryUs, ask));
  part.answer = Supply::kBattery;
  EXPECT_FALSE(poll.Present(3 * SupplyPoll::kAskEveryUs, ask));
}

TEST(SupplyPoll, ReturnsTheAnswerToAFreshQuestionAndNotTheOneItKept) {
  SupplyPoll poll;
  FakePart part;
  const auto ask = [&part] { return part(); };
  EXPECT_FALSE(poll.Present(0, ask));

  part.answer = Supply::kUnknown;
  EXPECT_EQ(poll.AskNow(1, ask), Supply::kUnknown);
  part.answer = Supply::kUsb;
  EXPECT_EQ(poll.AskNow(2, ask), Supply::kUsb);
  // The loop's next question gets the fresh answer.
  EXPECT_TRUE(poll.Present(3, ask));
  EXPECT_EQ(part.asked, 3);
}

}  // namespace
