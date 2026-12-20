#include "reader/panel_recovery.h"

#include <gtest/gtest.h>

namespace {
using bn::reader::PanelRecovery;
using Asked = PanelRecovery::Asked;

TEST(PanelRecovery, AQueuedPressCountsButATourRequestDoesNot) {
  EXPECT_FALSE(PanelRecovery::PressWaiting(false, Asked::kNextPage, {.asked = true}));
  EXPECT_FALSE(PanelRecovery::PressWaiting(false, Asked::kNothing, {}));
  EXPECT_TRUE(PanelRecovery::PressWaiting(true, Asked::kNextPage, {.asked = true}));
  EXPECT_TRUE(PanelRecovery::PressWaiting(false, Asked::kNextPage, {}));
  PanelRecovery panel;
  panel.Failed(Asked::kNextPage, true);
  ASSERT_TRUE(panel.Requested());
  const auto resume = panel.Tried(true);
  if (!resume) {
    FAIL() << "The panel should have a destination after restarting";
  }
  EXPECT_EQ(resume->destination, Asked::kReturn);
  EXPECT_EQ(resume->press.atUs, 0U);
}

TEST(PanelRecovery, ASecondFailureKeepsTheChosenEntryAndTheNewPress) {
  PanelRecovery panel;
  panel.Failed(Asked::kEntry, false);
  EXPECT_TRUE(panel.Down());
  EXPECT_FALSE(panel.Requested());
  panel.Request({.atUs = 37});
  panel.Failed(Asked::kNothing, false);
  ASSERT_TRUE(panel.Requested());
  const auto resume = panel.Tried(true);
  if (!resume) {
    FAIL() << "The panel should have a destination after restarting";
  }
  EXPECT_EQ(resume->destination, Asked::kEntry);
  EXPECT_EQ(resume->press.atUs, 37U);
  EXPECT_FALSE(panel.Down());
  panel.Failed(Asked::kNothing, true);
  const auto next = panel.Tried(true);
  if (!next) {
    FAIL() << "The panel should have a destination after restarting";
  }
  EXPECT_EQ(next->destination, Asked::kReturn);
}

TEST(PanelRecovery, EachFailedAttemptNeedsAnotherPressAndKeepsTheDestination) {
  PanelRecovery panel;
  panel.Failed(Asked::kAgain, true);
  EXPECT_FALSE(panel.Tried(false));
  EXPECT_TRUE(panel.Down());
  EXPECT_FALSE(panel.Requested());
  EXPECT_FALSE(panel.Tried(true));
  panel.Request({.atUs = 42});
  const auto resume = panel.Tried(true);
  if (!resume) {
    FAIL() << "The panel should have a destination after restarting";
  }
  EXPECT_EQ(resume->destination, Asked::kAgain);
  EXPECT_EQ(resume->press.atUs, 42U);
}

}  // namespace
