#include "app/default_services.h"

#include <gtest/gtest.h>

#include <cstdint>

#include "core/input.h"
#include "reader/app.h"

namespace {

TEST(DefaultServices, AreThoseOfTheLinkedHardwareLayer) {
  const bn::reader::Services services = bn::app::DefaultServices();
  const std::uint64_t first = services.clock.NowUs();
  const std::uint64_t second = services.clock.NowUs();
  EXPECT_GE(second, first);
  EXPECT_TRUE(services.serial.Write({}));
  services.traceSync.Lock();
  services.traceSync.Unlock();
  // The desktop port has no fixed heap or task stacks to report on.
  EXPECT_FALSE(services.memory.Heap().has_value());
  EXPECT_FALSE(services.memory.Psram().has_value());
  EXPECT_FALSE(services.memory.StackHeadroom().has_value());
  // And, unless asked to invent one, no crash to report.
  EXPECT_EQ(services.crash.Saved(), nullptr);
  // Its panel is a simulation of the X4's.
  EXPECT_EQ(services.display.Size().width, 800u);
  // And it can sleep, in its way: the desktop application ends the run.
  EXPECT_TRUE(services.power.CanSleep());
  EXPECT_EQ(services.display.Size().height, 480u);
  // And nobody is pressing its buttons, unless a script says so.
  bn::core::InputEvent event{};
  EXPECT_TRUE(services.input.Start());
  EXPECT_FALSE(services.input.Next(event));
}

}  // namespace
