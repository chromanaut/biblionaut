#include "app/default_services.h"

#include <gtest/gtest.h>

#include <cstdint>

#include "app/app.h"
#include "core/input.h"
#include "core/start.h"
#include "hw/platform.h"
#include "input_fakes.h"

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
  EXPECT_EQ(services.pixelsPerInch, 217);
  EXPECT_EQ(services.display.Size().width, 800u);
  // And it can sleep, in its way: the desktop application ends the run.
  EXPECT_TRUE(services.power.CanSleep());
  // And its battery can run low, which switches it off.
  EXPECT_EQ(services.power.SwitchOffUnderMv(), 3400);
  EXPECT_EQ(services.display.Size().height, 480u);
  // And below its page there are four buttons in a row, as on the X4.
  EXPECT_TRUE(services.buttonRow);
  EXPECT_STREQ(services.deviceName, "Xteink X4");
  // And the simulated device has no chip with a serial number.
  EXPECT_STREQ(services.serialNumber, "");
  // And no device it simulates has a vibration motor.
  EXPECT_EQ(services.haptics, nullptr);
  // And an X4 has no clock that keeps the date.
  EXPECT_EQ(services.wallClock, nullptr);
  // And nobody is pressing its buttons, unless a script says so.
  bn::core::InputEvent event{};
  EXPECT_TRUE(services.input.Start());
  EXPECT_FALSE(services.input.Next(event));
}

TEST(DefaultServices, TakeTheButtonsAndStartCauseGivenAndEveryOtherServiceOfTheHardwareLayer) {
  const bn::reader::Services own = bn::app::DefaultServices();
  EXPECT_EQ(&own.input, &bn::hw::SystemInput());
  EXPECT_EQ(own.startCause, bn::hw::WhyStarted());

  // The desktop's window has buttons of its own, and a run after a sleep
  // begins as a wake.
  bn::test::FakeInput buttons;
  const bn::reader::Services given = bn::app::DefaultServices(buttons, bn::core::StartCause::kDeepSleep);
  EXPECT_EQ(&given.input, &buttons);
  EXPECT_EQ(given.startCause, bn::core::StartCause::kDeepSleep);
  EXPECT_EQ(&given.clock, &own.clock);
  EXPECT_EQ(&given.traceSync, &own.traceSync);
  EXPECT_EQ(&given.serial, &own.serial);
  EXPECT_EQ(&given.memory, &own.memory);
  EXPECT_EQ(&given.crash, &own.crash);
  EXPECT_EQ(&given.display, &own.display);
  EXPECT_EQ(&given.storage, &own.storage);
  EXPECT_EQ(&given.fonts, &own.fonts);
  EXPECT_EQ(&given.power, &own.power);
  EXPECT_EQ(given.light, bn::hw::SystemLight());
  EXPECT_EQ(given.haptics, bn::hw::SystemHaptics());
  EXPECT_EQ(given.wallClock, bn::hw::SystemWallClock());
  EXPECT_EQ(own.jobs, bn::hw::SystemJobs());
  EXPECT_EQ(given.jobs, own.jobs);
  EXPECT_EQ(own.importJobs, bn::hw::SystemJobs(bn::hw::JobUse::kImports));
  EXPECT_EQ(given.importJobs, own.importJobs);
  EXPECT_EQ(given.startDetail, own.startDetail);
  EXPECT_EQ(given.heapPsramBytes, own.heapPsramBytes);
  EXPECT_EQ(given.buttonRow, own.buttonRow);
  EXPECT_EQ(given.deviceName, own.deviceName);
  EXPECT_EQ(given.serialNumber, own.serialNumber);
}

TEST(DefaultServices, StartWithAHalfRefreshOnlyAfterARunThatEndedInOrder) {
  using bn::core::StartCause;
  bn::test::FakeInput buttons;
  // The desktop simulates an X4, whose policy asks for it. An X4 that wakes on
  // its battery reports a power-on, and on USB power a software restart.
  for (const StartCause cause : {StartCause::kPowerOn, StartCause::kSoftware, StartCause::kDeepSleep}) {
    EXPECT_TRUE(bn::app::DefaultServices(buttons, cause).halfAtStart) << bn::core::StartCauseName(cause);
  }
  for (const StartCause cause : {StartCause::kUnknown, StartCause::kResetPin, StartCause::kHost, StartCause::kCrash,
                                 StartCause::kWatchdog, StartCause::kBrownout}) {
    EXPECT_FALSE(bn::app::DefaultServices(buttons, cause).halfAtStart) << bn::core::StartCauseName(cause);
  }
}

}  // namespace
