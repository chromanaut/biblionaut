#include "esp32/card_writes.h"

#include <gtest/gtest.h>

namespace bn {
namespace {

using hw::WriteGate;

TEST(WriteGate, StaysOpenWhileTheCardAcceptsWrites) {
  WriteGate gate;
  EXPECT_FALSE(gate.Closed());
  gate.WriteEnded(true);
  gate.StatusRead(true);
  gate.StatusRead(true);
  EXPECT_FALSE(gate.Closed());
}

TEST(WriteGate, ClosesOnARejectedWriteAndStaysClosed) {
  WriteGate gate;
  gate.WriteEnded(false);
  EXPECT_TRUE(gate.Closed());
  gate.StatusRead(true);
  gate.ReadEnded();
  gate.WriteEnded(true);
  EXPECT_TRUE(gate.Closed());
}

TEST(WriteGate, ClosesOnTheFirstErrorThatTheCardReportsAfterAWrite) {
  WriteGate gate;
  gate.WriteEnded(true);
  gate.StatusRead(false);
  gate.StatusRead(true);
  EXPECT_TRUE(gate.Closed());
}

TEST(WriteGate, IgnoresAnErrorThatFollowsARead) {
  WriteGate gate;
  gate.StatusRead(false);
  EXPECT_FALSE(gate.Closed());
  gate.WriteEnded(true);
  gate.StatusRead(true);
  gate.ReadEnded();
  gate.StatusRead(false);
  EXPECT_FALSE(gate.Closed());
}

TEST(WriteGate, OpensWithNoWriteBehindIt) {
  WriteGate gate;
  gate.WriteEnded(false);
  gate.Open();
  EXPECT_FALSE(gate.Closed());
  gate.StatusRead(false);
  EXPECT_FALSE(gate.Closed());
}

}  // namespace
}  // namespace bn
