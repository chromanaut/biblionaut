#include <esp_system.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <string>

#include "core/input.h"
#include "core/light.h"
#include "metalio4plus/board.h"
#include "metalio4plus/light.h"
#include "metalio4plus/power.h"
#include "port_model.h"

// Tests the E-Ink 4 Plus's power port and its input over a model of the board
// (port_model.h). Sleep() ends with a restart, which ends the program, so its
// tests are death tests.

namespace bn::hw {

core::Input& Metalio4PlusSystemInput() noexcept;

}  // namespace bn::hw

namespace {

using bn::hw::kKeyPower;
using bn::hw::kKeyVolumeUp;
using bn::test::port::At;
using bn::test::port::Board;
using bn::test::port::Note;
using bn::test::port::Part;
using bn::test::port::Pass;

constexpr unsigned kCharger = 0x6B;
constexpr unsigned kChargerInputFlags = 0x1F;
constexpr std::uint8_t kNoUsb = 0x80;
constexpr unsigned kGauge = 0x55;
constexpr unsigned kTouch = 0x38;
constexpr unsigned kTouchChipId = 0xA3;

// The state of the expander, for the replacements of the board's functions
// below.
struct Expander {
  std::uint8_t keys = 0xFF;    // Each key reads low while it is down.
  bool usbAfterSleep = false;  // Whether USB power is present when the chip wakes.
  std::uint8_t keyThatWakes = static_cast<std::uint8_t>(kKeyPower);
  std::int64_t askedForSleepUs = 0;
  int sleeps = 0;
};
Expander expander;

void SetUsb(bool present) { Board().parts[kCharger].registers[kChargerInputFlags] = present ? 0 : kNoUsb; }

void Press(unsigned key) { expander.keys = static_cast<std::uint8_t>(0xFFU & ~key); }

void PutFinger(int x, int y) {
  Part& touch = Board().parts[kTouch];
  touch.registers[0x02] = 1;
  touch.registers[0x03] = static_cast<std::uint8_t>(0x80U | (static_cast<unsigned>(x) >> 8U));
  touch.registers[0x04] = static_cast<std::uint8_t>(static_cast<unsigned>(x) & 0xFFU);
  touch.registers[0x05] = static_cast<std::uint8_t>(static_cast<unsigned>(y) >> 8U);
  touch.registers[0x06] = static_cast<std::uint8_t>(static_cast<unsigned>(y) & 0xFFU);
}

void LiftFinger() { Board().parts[kTouch].registers[0x02] = 0; }

// Makes a board on which every part answers and no key is down. `usb` is
// whether USB power is present.
void SetUpBoard(bool usb) {
  Board().parts[kGauge] = {};
  Board().parts[kCharger] = {};
  Board().parts[kTouch] = {.answers = true, .registers = {{kTouchChipId, std::uint8_t{0x64}}}};
  SetUsb(usb);
}

// Starts the power port and the input, and lets some time pass, as if the
// reader used the device.
void StartBoard(bool usb) {
  SetUpBoard(usb);
  ASSERT_TRUE(bn::hw::Metalio4PlusPower().Start());
  ASSERT_TRUE(bn::hw::Metalio4PlusSystemInput().Start());
  bn::hw::Metalio4PlusSystemInput().TakeTouches();
  Pass(1'000'000);
  Board().events.clear();
}

// Puts the device to sleep. The program ends after a minute of the model's
// time, because a faulty port might run forever. It also ends if the port
// sleeps repeatedly (LightSleepUntilExpanderChanges()).
void Sleep() {
  expander.askedForSleepUs = Board().nowUs;
  At(60'000'000, [] {
    Note("still waiting after a minute");
    esp_restart();
  });
  bn::hw::Metalio4PlusPower().Sleep();
}

TEST(Metalio4PlusTouch, WorksOnceItsControllerAnswersIfItDoesNotAtTheStart) {
  SetUpBoard(false);
  Board().parts[kTouch].answers = false;
  bn::core::Input& input = bn::hw::Metalio4PlusSystemInput();
  ASSERT_TRUE(input.Start());
  input.TakeTouches();
  Board().transfers.clear();
  Pass(1'600'000);
  EXPECT_EQ(Board().transfers[kTouch], 16);  // The input tries ten times a second, not at every reading.
  EXPECT_EQ(Board().awakeHolds, 0) << "the search keeps the chip awake";
  Board().parts[kTouch].answers = true;
  Pass(200'000);

  PutFinger(342, 608);
  Pass(20'000);
  EXPECT_EQ(Board().awakeHolds, 1) << "the chip could sleep under a finger";
  bn::core::InputEvent event{};
  ASSERT_TRUE(input.Next(event));
  EXPECT_EQ(event.kind, bn::core::InputEventKind::kTouch);
  EXPECT_EQ(event.across, 500);
  EXPECT_EQ(event.down, 500);
}

// A wake resets the controller, which may still be starting when the first page
// appears. The hand that woke the device may rest on the glass.
TEST(Metalio4PlusTouchDeathTest, IgnoresAFingerThatIsDownWhenItsControllerFirstAnswers) {
  // Runs in a separate process, because another test may have used the port's
  // only input.
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  EXPECT_EXIT(
      {
        SetUpBoard(false);
        Board().parts[kTouch].answers = false;
        bn::core::Input& input = bn::hw::Metalio4PlusSystemInput();
        (void)input.Start();
        PutFinger(342, 608);
        Pass(1'000'000);
        input.TakeTouches();
        Pass(500'000);
        Board().parts[kTouch].answers = true;
        Pass(200'000);
        bn::core::InputEvent event{};
        Note(input.Next(event) ? "a touch" : "no touch");
        LiftFinger();
        Pass(100'000);
        PutFinger(342, 608);
        Pass(20'000);
        Note(input.Next(event) ? "a touch" : "no touch");
        esp_restart();
      },
      testing::ExitedWithCode(0), "events: no touch; motor on; a touch; restart");
}

TEST(Metalio4PlusSleepDeathTest, StaysAwakeOnUsbPowerWhenOneReadingOfTheChargerFails) {
  EXPECT_EXIT(
      {
        StartBoard(true);
        Board().parts[kCharger].answers = false;
        At(10'000, [] { Board().parts[kCharger].answers = true; });
        At(500'000, [] { Press(kKeyPower); });
        Sleep();
      },
      testing::ExitedWithCode(0), "events: restart");
}

TEST(Metalio4PlusSleepDeathTest, SleepsOnceTheChargerHasNotAnsweredForASecond) {
  EXPECT_EXIT(
      {
        StartBoard(true);
        Board().parts[kCharger].answers = false;
        Sleep();
      },
      testing::ExitedWithCode(0), "events: parked after 10[0-9][0-9] ms; slept; restart");
}

TEST(Metalio4PlusSleepDeathTest, SleepsAtOnceOnTheBattery) {
  EXPECT_EXIT(
      {
        StartBoard(false);
        Sleep();
      },
      testing::ExitedWithCode(0), "events: parked after 0 ms; slept; restart");
}

TEST(Metalio4PlusSleepDeathTest, EndsABuzzAndStopsReadingTheBusBeforeItParksTheBoard) {
  EXPECT_EXIT(
      {
        StartBoard(false);
        PutFinger(342, 608);
        Pass(10'000);
        Sleep();
      },
      testing::ExitedWithCode(0), "events: motor on; motor off; parked after 0 ms; slept; restart");
}

TEST(Metalio4PlusSleepDeathTest, SwitchesTheUsbSocketAsUsbPowerComesAndGoes) {
  EXPECT_EXIT(
      {
        StartBoard(true);
        expander.usbAfterSleep = true;
        expander.keyThatWakes = static_cast<std::uint8_t>(kKeyVolumeUp);
        SetUsb(false);
        At(3'000'000, [] { Press(kKeyPower); });
        Sleep();
      },
      testing::ExitedWithCode(0), "events: socket off; parked after 0 ms; slept; socket on; restart");
}

}  // namespace

// Replaces the board's functions that the port and the input call
// (metalio4plus/board.cpp).
namespace bn::hw {

bool SetMetalio4PlusMotor(bool on) noexcept {
  static bool running = false;
  test::port::OnBus();
  if (on != running) {
    running = on;
    Note(on ? "motor on" : "motor off");
  }
  return true;
}

bool ReadMetalio4PlusKeys(std::uint8_t& inputs) noexcept {
  test::port::OnBus();
  inputs = expander.keys;
  return true;
}

void ConnectMetalio4PlusUsb(bool connect) noexcept { Note(connect ? "socket on" : "socket off"); }

void PulseMetalio4PlusOff() noexcept { Note("switched off"); }

// Takes about as long as the board's own function, which waits for the touch
// controller to enter hibernation. From this call on, no timer may use the bus.
ParkedBoard ParkMetalio4PlusForSleep() noexcept {
  static bool parked = false;
  if (!parked) {
    parked = true;
    Note("parked after " + std::to_string((Board().nowUs - expander.askedForSleepUs) / 1000) + " ms");
    Board().onBusFromTimer = [] {
      Note("a timer used the bus");
      Board().onBusFromTimer = nullptr;
    };
    Pass(2'000'000);
  }
  return {};
}

bool UnparkMetalio4PlusAfterSleep() noexcept { return true; }

LightSleepTry LightSleepUntilExpanderChanges() noexcept {
  Note("slept");
  if (++expander.sleeps == 10) {
    esp_restart();
  }
  Board().nowUs += 30'000'000;
  if (expander.usbAfterSleep) {
    SetUsb(true);
  }
  Press(expander.keyThatWakes);
  LightSleepTry tried;
  tried.lineHigh = true;
  tried.slept = true;
  tried.error = 0;
  tried.keysRead = true;
  tried.keys = expander.keys;
  return tried;
}

void HoldMetalio4PlusLightLow() noexcept {}
core::Light* Metalio4PlusLight() noexcept { return nullptr; }

}  // namespace bn::hw
