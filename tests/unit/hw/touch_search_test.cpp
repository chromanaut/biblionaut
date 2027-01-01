#include <gtest/gtest.h>

#include <cstdint>

#include "core/input.h"
#include "port_model.h"

// Tests how the inputs of the T5 and the PaperS3 find their touch controller, a
// GT911, over a model of the board (port_model.h).

namespace bn::hw {

core::Input& PaperS3SystemInput() noexcept;
core::Input& T5SystemInput() noexcept;

}  // namespace bn::hw

namespace {

using bn::test::port::Board;
using bn::test::port::Part;
using bn::test::port::Pass;

constexpr unsigned kStatus = 0x814E;

Part Gt911() {
  Part touch;
  touch.registers = {{0x8140, std::uint8_t{'9'}}, {0x8141, std::uint8_t{'1'}}, {0x8142, std::uint8_t{'1'}}};
  touch.SetWord(0x8048, 540);
  touch.SetWord(0x804A, 960);
  return touch;
}

// Starts `input` while no touch controller answers, and adds a GT911 at
// `address` later. A touch must then reach the application. The tests of the
// two boards use different addresses, because the first input continues to read
// its controller while the second test runs in the same program.
void ExpectTouchAfterALateStart(bn::core::Input& input, unsigned address) {
  Board().parts.clear();
  ASSERT_TRUE(input.Start());
  input.TakeTouches();
  Board().transfers.clear();
  Pass(1'000'000);
  EXPECT_EQ(Board().transfers[address], 10);  // The input tries ten times a second, not at every reading.
  EXPECT_EQ(Board().awakeHolds, 0) << "the search keeps the chip awake";
  Board().parts[address] = Gt911();
  Pass(200'000);

  Part& touch = Board().parts[address];
  touch.registers[kStatus] = 0x81;  // A new report with one point.
  touch.SetWord(kStatus + 2, 270);
  touch.SetWord(kStatus + 4, 480);
  Pass(20'000);
  EXPECT_EQ(Board().awakeHolds, 1) << "the chip could sleep under a finger";
  bn::core::InputEvent event{};
  ASSERT_TRUE(input.Next(event));
  EXPECT_EQ(event.kind, bn::core::InputEventKind::kTouch);
  EXPECT_EQ(event.across, 500);
  EXPECT_EQ(event.down, 500);
}

TEST(T5Touch, WorksOnceItsControllerAnswersIfItDoesNotAtTheStart) {
  ExpectTouchAfterALateStart(bn::hw::T5SystemInput(), 0x5D);
}

TEST(PaperS3Touch, WorksOnceItsControllerAnswersIfItDoesNotAtTheStart) {
  ExpectTouchAfterALateStart(bn::hw::PaperS3SystemInput(), 0x14);
}

}  // namespace
