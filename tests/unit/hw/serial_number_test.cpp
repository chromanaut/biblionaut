#include <gtest/gtest.h>

#include "hw/platform.h"
#include "port_model.h"

namespace {

using bn::test::port::Board;

// The port reads the chip only once in a run, so one test checks both facts.
TEST(SerialNumber, IsTheAddressInTheChipAndIsReadOnce) {
  Board().factoryMac = {0x00, 0x00, 0x5E, 0x00, 0x53, 0xAF};
  EXPECT_STREQ(bn::hw::SerialNumber(), "00:00:5E:00:53:AF");
  Board().factoryMac = {};
  EXPECT_STREQ(bn::hw::SerialNumber(), "00:00:5E:00:53:AF");
}

}  // namespace
