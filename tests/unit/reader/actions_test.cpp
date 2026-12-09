#include "reader/actions.h"

#include <gtest/gtest.h>

#include <string>

#include "core/input.h"

namespace {

using bn::core::Button;
using bn::core::InputEvent;
using bn::core::InputEventKind;
using bn::reader::Action;
using bn::reader::ActionOf;

InputEvent Event(Button button, InputEventKind kind) { return {.timeUs = 0, .button = button, .kind = kind}; }

TEST(Actions, MapThePressOfEachX4ButtonToItsAction) {
  EXPECT_EQ(ActionOf(Event(Button::kDown, InputEventKind::kPress)), Action::kNext);
  EXPECT_EQ(ActionOf(Event(Button::kUp, InputEventKind::kPress)), Action::kPrevious);
  EXPECT_EQ(ActionOf(Event(Button::kRight, InputEventKind::kPress)), Action::kNextChapter);
  EXPECT_EQ(ActionOf(Event(Button::kLeft, InputEventKind::kPress)), Action::kPreviousChapter);
  EXPECT_EQ(ActionOf(Event(Button::kConfirm, InputEventKind::kPress)), Action::kSelect);
  EXPECT_EQ(ActionOf(Event(Button::kBack, InputEventKind::kPress)), Action::kBack);
  // The Power button belongs to the application.
  EXPECT_EQ(ActionOf(Event(Button::kPower, InputEventKind::kPress)), Action::kNone);
}

TEST(Actions, MapAReleasedOrHeldButtonToNoAction) {
  for (const InputEventKind kind : {InputEventKind::kRelease, InputEventKind::kHold}) {
    for (const Button button : {Button::kDown, Button::kUp, Button::kConfirm, Button::kBack}) {
      EXPECT_EQ(ActionOf(Event(button, kind)), Action::kNone);
    }
  }
}

TEST(Actions, AreEachNamed) {
  EXPECT_EQ(std::string(bn::reader::ActionName(Action::kNone)), "none");
  EXPECT_EQ(std::string(bn::reader::ActionName(Action::kNext)), "next");
  EXPECT_EQ(std::string(bn::reader::ActionName(Action::kPrevious)), "previous");
  EXPECT_EQ(std::string(bn::reader::ActionName(Action::kNextChapter)), "next chapter");
  EXPECT_EQ(std::string(bn::reader::ActionName(Action::kPreviousChapter)), "previous chapter");
  EXPECT_EQ(std::string(bn::reader::ActionName(Action::kMenu)), "menu");
  EXPECT_EQ(std::string(bn::reader::ActionName(Action::kSelect)), "select");
  EXPECT_EQ(std::string(bn::reader::ActionName(Action::kBack)), "back");
}

}  // namespace
