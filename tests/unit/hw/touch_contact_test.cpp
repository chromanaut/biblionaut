#include "hw/touch_contact.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <vector>

#include "core/input.h"
#include "hw/drawn_key_touch.h"
#include "hw/touch_gate.h"
#include "metalio4plus/touch.h"

namespace {

using bn::core::Button;
using bn::core::InputEvent;
using bn::core::InputEventKind;
using bn::hw::TouchContact;
using bn::hw::TouchGate;
using bn::hw::TouchReading;
using Finger = TouchContact::Finger;

constexpr std::uint64_t kReadUs = 5'000;  // How often the ports read.

struct Contact {
  explicit Contact(bool open = true) {
    if (open) {
      gate.Open();
    }
  }
  TouchGate gate;
  TouchContact contact{gate};
};

TEST(TouchContact, LandsAtOnceAndLiftsAfterReadingsThatShowNoFinger) {
  Contact c;
  EXPECT_EQ(c.contact.Read(TouchReading::kUp, 0), Finger::kUp);
  EXPECT_EQ(c.contact.Read(TouchReading::kDown, 5'000), Finger::kDown);
  EXPECT_FALSE(c.contact.Lifting());
  EXPECT_EQ(c.contact.Read(TouchReading::kUp, 10'000), Finger::kUnsure);
  EXPECT_TRUE(c.contact.Lifting());
  EXPECT_EQ(c.contact.Read(TouchReading::kUp, 10'000 + TouchContact::kLiftUs - 1), Finger::kUnsure);
  EXPECT_EQ(c.contact.Read(TouchReading::kUp, 10'000 + TouchContact::kLiftUs), Finger::kUp);
  EXPECT_FALSE(c.contact.Lifting());
  // The time of the lift is that of the first reading without a finger.
  EXPECT_EQ(c.contact.LiftedUs(), 10'000u);
  EXPECT_EQ(c.contact.Read(TouchReading::kDown, 45'000), Finger::kDown);
}

TEST(TouchContact, AFingerThatComesBackInTimeNeverLifted) {
  Contact c;
  std::uint64_t now = 0;
  EXPECT_EQ(c.contact.Read(TouchReading::kDown, now), Finger::kDown);
  for (int gap = 0; gap < 50; ++gap) {
    for (std::uint64_t missed = 0; missed < TouchContact::kLiftUs; missed += kReadUs) {
      now += kReadUs;
      ASSERT_EQ(c.contact.Read(TouchReading::kUp, now), Finger::kUnsure) << now;
    }
    now += kReadUs;
    ASSERT_EQ(c.contact.Read(TouchReading::kDown, now), Finger::kDown) << now;
  }
}

// A GT911 reports a lift once, and then reports nothing new.
TEST(TouchContact, LiftsAfterOneReportOfNoFingerWithNothingNewSince) {
  Contact c;
  EXPECT_EQ(c.contact.Read(TouchReading::kDown, 0), Finger::kDown);
  EXPECT_EQ(c.contact.Read(TouchReading::kUp, 10'000), Finger::kUnsure);
  EXPECT_EQ(c.contact.Read(TouchReading::kNoAnswer, 15'000), Finger::kUnsure);
  EXPECT_EQ(c.contact.Read(TouchReading::kNoAnswer, 10'000 + TouchContact::kLiftUs), Finger::kUp);
  EXPECT_EQ(c.contact.LiftedUs(), 10'000u);
}

TEST(TouchContact, GivesUpAFingerThatNothingHasShownForAWhile) {
  Contact c;
  EXPECT_EQ(c.contact.Read(TouchReading::kNoAnswer, 0), Finger::kUp);
  EXPECT_EQ(c.contact.Read(TouchReading::kDown, 10'000), Finger::kDown);
  EXPECT_EQ(c.contact.Read(TouchReading::kNoAnswer, 10'000 + TouchContact::kLostUs), Finger::kUnsure);
  EXPECT_FALSE(c.contact.Lifting());
  EXPECT_EQ(c.contact.Read(TouchReading::kNoAnswer, 10'001 + TouchContact::kLostUs), Finger::kUp);
  EXPECT_EQ(c.contact.LiftedUs(), 10'001u + TouchContact::kLostUs);
}

// The events and the drawn keys that a Metalio board makes from a series of
// readings, one every kReadUs, and how often a finger landed. The board buzzes
// at each landing.
struct Made {
  std::vector<InputEventKind> events;
  std::vector<Button> keys;
  int landings = 0;
};

Made Follow(Contact& c, bn::hw::DrawnKeyTouch& finger, const std::vector<TouchReading>& readings, std::uint16_t x,
            std::uint16_t y, std::uint64_t& now) {
  Made made;
  const auto add = [&made](const std::optional<InputEvent>& event) {
    if (event) {
      made.events.push_back(event->kind);
    }
  };
  for (const TouchReading reading : readings) {
    now += kReadUs;
    switch (c.contact.Read(reading, now)) {
      case Finger::kUnsure:
        break;
      case Finger::kUp:
        add(finger.Lift(c.contact.LiftedUs()));
        break;
      case Finger::kDown: {
        const bool landed = !finger.IsDown();
        const auto event = finger.Down(x, y, now);
        add(event);
        if (landed && (finger.Key() || event)) {
          ++made.landings;
        }
        if (const auto key = finger.Key(); landed && key) {
          made.keys.push_back(*key);
        }
        break;
      }
    }
  }
  return made;
}

// Returns one second of readings of a resting finger, which the controller
// misses for one scan about four times a second.
std::vector<TouchReading> Flicker() {
  std::vector<TouchReading> readings(200, TouchReading::kDown);
  for (std::size_t at = 49; at < readings.size(); at += 50) {
    readings[at - 1] = TouchReading::kUp;
    readings[at] = TouchReading::kUp;
  }
  readings.back() = TouchReading::kDown;
  return readings;
}

TEST(TouchContact, AFlickeringFingerTurnsOnePageAndBuzzesOnce) {
  Contact c;
  bn::hw::DrawnKeyTouch finger(bn::hw::kMetalio4PlusTouch);
  std::uint64_t now = 0;
  const Made made = Follow(c, finger, Flicker(), 650, 600, now);
  EXPECT_EQ(made.events, (std::vector<InputEventKind>{InputEventKind::kTouch}));
  EXPECT_EQ(made.landings, 1);
}

// The hand that wakes the device rests on the page or on a drawn key, both
// before and after the first page appears.
TEST(TouchContact, AHandOnTheGlassThroughTheStartDoesNothingUntilItLifts) {
  struct Place {
    std::uint16_t x;
    std::uint16_t y;
  };
  for (const Place place : {Place{650, 600}, Place{300, 1600}}) {
    Contact c(false);
    bn::hw::DrawnKeyTouch finger(bn::hw::kMetalio4PlusTouch);
    std::uint64_t now = 0;
    const auto follow = [&](const std::vector<TouchReading>& readings) {
      return Follow(c, finger, readings, place.x, place.y, now);
    };
    const std::vector<TouchReading> away(10, TouchReading::kUp);
    for (const auto& readings : {std::vector<TouchReading>(4, TouchReading::kDown), away, Flicker()}) {
      const Made made = follow(readings);
      EXPECT_TRUE(made.events.empty());
      EXPECT_EQ(made.landings, 0);
    }
    c.gate.Open();
    Made made = follow(Flicker());
    EXPECT_TRUE(made.events.empty());
    EXPECT_EQ(made.landings, 0) << "the hand is still where it was";
    made = follow(away);
    EXPECT_TRUE(made.events.empty());
    // The next touch is a real one.
    made = follow({TouchReading::kDown});
    EXPECT_EQ(made.landings, 1);
    EXPECT_EQ(made.events.size() + made.keys.size(), 1u);
  }
}

}  // namespace
