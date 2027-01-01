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
  // The desktop has no fixed heap or task stacks to report.
  EXPECT_FALSE(services.memory.Heap().has_value());
  EXPECT_FALSE(services.memory.Psram().has_value());
  EXPECT_FALSE(services.memory.StackHeadroom().has_value());
  // The desktop reports a crash only if the environment requests one.
  EXPECT_EQ(services.crash.Saved(), nullptr);
  // The desktop simulates the X4's panel.
  EXPECT_EQ(services.pixelsPerInch, 217);
  EXPECT_EQ(services.display.Size().width, 800u);
  // On the desktop, sleep ends the run.
  EXPECT_TRUE(services.power.CanSleep());
  EXPECT_EQ(services.power.SwitchOffUnderMv(), 3400);
  EXPECT_EQ(services.display.Size().height, 480u);
  EXPECT_TRUE(services.buttonRow);
  EXPECT_STREQ(services.deviceName, "Xteink X4");
  EXPECT_STREQ(services.serialNumber, "");
  EXPECT_EQ(services.haptics, nullptr);
  EXPECT_EQ(services.wallClock, nullptr);
  bn::core::InputEvent event{};
  EXPECT_TRUE(services.input.Start());
  EXPECT_FALSE(services.input.Next(event));
}

TEST(DefaultServices, TakeTheButtonsAndStartCauseGivenAndEveryOtherServiceOfTheHardwareLayer) {
  const bn::reader::Services own = bn::app::DefaultServices();
  EXPECT_EQ(&own.input, &bn::hw::SystemInput());
  EXPECT_EQ(own.startCause, bn::hw::WhyStarted());

  // The desktop's window provides its own buttons. A run after a sleep starts
  // with the cause kDeepSleep.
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
  // The desktop simulates an X4, whose refresh policy allows a half refresh at
  // the start. An X4 that wakes on battery power reports a power-on, and one
  // that wakes on USB power reports a software restart.
  for (const StartCause cause : {StartCause::kPowerOn, StartCause::kSoftware, StartCause::kDeepSleep}) {
    EXPECT_TRUE(bn::app::DefaultServices(buttons, cause).halfAtStart) << bn::core::StartCauseName(cause);
  }
  for (const StartCause cause : {StartCause::kUnknown, StartCause::kResetPin, StartCause::kHost, StartCause::kCrash,
                                 StartCause::kWatchdog, StartCause::kBrownout}) {
    EXPECT_FALSE(bn::app::DefaultServices(buttons, cause).halfAtStart) << bn::core::StartCauseName(cause);
  }
}

}  // namespace
