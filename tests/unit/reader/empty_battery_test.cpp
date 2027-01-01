#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "app/viewers.h"
#include "app_fixture.h"
#include "bundle_builder.h"
#include "core/byte_map.h"
#include "core/display.h"
#include "core/input.h"
#include "core/power.h"
#include "display_fakes.h"
#include "drawn_text.h"
#include "epub/import_reason.h"
#include "picture_books.h"
#include "png_builder.h"
#include "reader/book_viewer.h"
#include "settings/reader_settings.h"
#include "storage_fakes.h"
#include "ui/screen.h"
#include "viewer_fixture.h"

// The page that each screen shows when the application switches the device off
// because its battery is empty.

namespace {

using bn::core::Button;
using bn::core::DisplaySize;
using bn::core::WakeGesture;
using bn::epub::ImportReason;
using bn::reader::BookViewer;
using bn::reader::SleepScreen;
using bn::test::AppFixture;
using bn::test::TextOf;
using bn::test::WithoutSpaces;
using bn::test::viewer::ChooseSleepScreen;
using bn::test::viewer::Fixture;
using bn::test::viewer::Refused;
using bn::test::viewer::Short;
using Op = bn::test::FakeDisplay::Op;

constexpr std::string_view kTitle = "Battery empty";
constexpr std::string_view kInstruction = "Charge the device, then hold the power button to start.";
constexpr std::string_view kLine = "Battery empty. Charge the device, then hold the power button to start.";
constexpr std::string_view kPressLine = "Battery empty. Charge the device, then press the power button to start.";

// ---- The application ----

// The application on a device without books whose battery voltage is below the
// limit at which the application switches the device off.
struct LowDevice {
  explicit LowDevice(DisplaySize size = {.width = 480, .height = 800}) {
    fixture.fonts = bn::core::MemoryByteMap(image);
    fixture.display.present = true;
    fixture.display.levels = 4;
    fixture.display.Resize(size);
    fixture.power.external = false;
    fixture.power.switchOffUnderMv = 3400;
    fixture.power.battery.millivolts = 3300;
  }

  // Runs the loop until the application is asleep, or for a little longer than
  // three battery readings take. The panel finishes each refresh at once.
  void RunForThreeReadings() {
    for (int turn = 0; turn < 2500 && !fixture.app.Asleep(); ++turn) {
      fixture.display.busy = false;
      fixture.clock.now += 50'000;
      fixture.app.Tick();
    }
  }

  std::vector<std::uint8_t> image = bn::test::ReadableImage();
  AppFixture fixture;
};

TEST(EmptyBattery, IsWhatTheScreenSaysAsTheApplicationSwitchesTheDeviceOff) {
  for (const WakeGesture wake : {WakeGesture::kHold, WakeGesture::kPress}) {
    LowDevice device;
    device.fixture.power.controls.wake = wake;
    const BookViewer* const viewer = bn::reader::ViewBook(device.fixture.app);
    ASSERT_NE(viewer, nullptr);
    device.fixture.app.Start();
    device.RunForThreeReadings();
    EXPECT_EQ(device.fixture.power.switchedOff, 1);
    EXPECT_EQ(device.fixture.display.Count(Op::kSleep), 1U);
    const std::string text = TextOf(viewer->Glyphs(), device.image);
    EXPECT_TRUE(text.ends_with(WithoutSpaces(wake == WakeGesture::kHold ? kLine : kPressLine))) << text;
  }
}

TEST(EmptyBattery, FitsOnThePanelOfEveryDevice) {
  for (const DisplaySize size : {DisplaySize{.width = 480, .height = 800}, DisplaySize{.width = 528, .height = 792},
                                 DisplaySize{.width = 540, .height = 960}, DisplaySize{.width = 552, .height = 768},
                                 DisplaySize{.width = 684, .height = 1216}}) {
    LowDevice device(size);
    const BookViewer* const viewer = bn::reader::ViewBook(device.fixture.app);
    ASSERT_NE(viewer, nullptr);
    device.fixture.app.Start();
    device.RunForThreeReadings();
    const std::span<const BookViewer::Placed> glyphs = viewer->Glyphs();
    const std::string words = WithoutSpaces(kLine);
    ASSERT_TRUE(TextOf(glyphs, device.image).ends_with(words)) << size.width;
    for (const BookViewer::Placed& glyph : glyphs.last(words.size())) {
      EXPECT_GE(glyph.x, 0) << size.width;
      EXPECT_LE(glyph.x + glyph.width, static_cast<int>(size.width));
      EXPECT_LE(glyph.y + glyph.height, static_cast<int>(size.height));
    }
  }
}

TEST(EmptyBattery, IsNotWhatTheScreenSaysWhenPowerPutsTheDeviceToSleep) {
  LowDevice device;
  device.fixture.power.battery.millivolts = 3400;
  device.fixture.power.canSleep = true;
  const BookViewer* const viewer = bn::reader::ViewBook(device.fixture.app);
  ASSERT_NE(viewer, nullptr);
  device.fixture.app.Start();
  device.RunForThreeReadings();
  ASSERT_FALSE(device.fixture.app.Asleep());
  device.fixture.input.events.push_back({.timeUs = device.fixture.clock.now,
                                         .button = Button::kPower,
                                         .kind = bn::core::InputEventKind::kHold,
                                         .across = 0,
                                         .down = 0});
  device.RunForThreeReadings();
  EXPECT_EQ(device.fixture.power.switchedOff, 0);
  EXPECT_EQ(device.fixture.power.sleeps, 1);
  const std::string text = TextOf(viewer->Glyphs(), device.image);
  EXPECT_TRUE(text.ends_with(WithoutSpaces("Asleep. Hold the power button to wake."))) << text;
}

// ---- The screens ----

// Puts `fixture`'s switcher to sleep for an empty battery, and returns the text
// that the panel then shows.
std::string SleepOnEmptyBattery(Fixture& fixture) {
  bn::ui::Screen& screen = *fixture.switcher;
  screen.SleepOnEmptyBattery();
  fixture.Settle();
  EXPECT_TRUE(fixture.switcher->Resting());
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
  return TextOf(fixture.viewer->Glyphs(), fixture.image);
}

// Puts a book with a cover and one page, "xx", on the card.
void PutCoveredBook(Fixture& fixture) {
  const std::vector<bn::test::PictureFile> files = {
      {.name = "OEBPS/cover.png", .bytes = bn::test::LevelsPng(80, 40), .cover = true}};
  const std::vector<bn::test::BookChapter> chapters = {{.imported = true, .blocks = {bn::test::BookParagraph("xx")}}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
}

TEST(EmptyBattery, GoesInTheBandOverThePageOfABook) {
  Fixture fixture;
  fixture.image = bn::test::ReadableImage();
  fixture.Book("book", {Short(30)});
  ChooseSleepScreen(fixture, SleepScreen::kBand);
  fixture.Start();
  fixture.Settle();
  const std::string text = SleepOnEmptyBattery(fixture);
  EXPECT_TRUE(text.starts_with("xx")) << text;
  EXPECT_TRUE(text.ends_with(WithoutSpaces(kLine))) << text;
  EXPECT_TRUE(fixture.Said("book: asleep, the screen shows a band over the page")) << fixture.AllLines();
}

TEST(EmptyBattery, IsTheTitleOfThePlainPage) {
  Fixture fixture;
  fixture.image = bn::test::ReadableImage();
  fixture.Book("book", {Short(30)}, 700, {}, {}, {.title = "A Book", .contents = {}});
  ChooseSleepScreen(fixture, SleepScreen::kPlain);
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(SleepOnEmptyBattery(fixture),
            WithoutSpaces(std::string(kTitle) + "A Book. Chapter 1 of 1. " + std::string(kInstruction)));
}

TEST(EmptyBattery, HasAPlainPageInPlaceOfTheCoverAndReadsNoCover) {
  Fixture fixture;
  fixture.image = bn::test::ReadableImage();
  ASSERT_NO_FATAL_FAILURE(PutCoveredBook(fixture));
  ChooseSleepScreen(fixture, SleepScreen::kCover);
  fixture.Start();
  fixture.Settle();
  fixture.storage.reads.clear();
  const std::string text = SleepOnEmptyBattery(fixture);
  EXPECT_TRUE(text.starts_with(WithoutSpaces(kTitle))) << text;
  EXPECT_TRUE(text.ends_with(WithoutSpaces(kInstruction))) << text;
  EXPECT_EQ(std::ranges::count(fixture.storage.reads, "/books/book.epub", &bn::test::FakeStorage::ReadCall::path), 0);
  EXPECT_TRUE(
      fixture.Said("book: asleep: the battery is empty, so the screen shows a plain page in place of the cover"))
      << fixture.AllLines();
}

TEST(EmptyBattery, HasAPlainPageInPlaceOfANote) {
  Fixture fixture;
  fixture.image = bn::test::ReadableImage();
  fixture.Book("book", {Short(2), Refused(ImportReason::kNoMemory), Short(2)});
  ChooseSleepScreen(fixture, SleepScreen::kBand);
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
  const std::string text = SleepOnEmptyBattery(fixture);
  EXPECT_TRUE(text.starts_with(WithoutSpaces(kTitle))) << text;
  EXPECT_TRUE(text.ends_with(WithoutSpaces(kInstruction))) << text;
}

TEST(EmptyBattery, GoesInTheBandOverTheLibraryAndItsOtherTabs) {
  std::set<std::string> shown;
  for (const int tabsAfterLibrary : {0, 1, 2}) {
    Fixture fixture;
    fixture.image = bn::test::ReadableImage();
    fixture.openFirst = false;
    fixture.Start();
    fixture.Settle();
    ASSERT_NE(fixture.switcher->Library(), nullptr);
    for (int tab = 0; tab < tabsAfterLibrary; ++tab) {
      fixture.Go(Button::kRight);
      ASSERT_NE(fixture.switcher->Settings(), nullptr);
    }
    const std::string text = SleepOnEmptyBattery(fixture);
    EXPECT_GT(text.size(), WithoutSpaces(kLine).size()) << "the screen stays above the band";
    EXPECT_TRUE(text.ends_with(WithoutSpaces(kLine))) << text;
    shown.insert(text);
  }
  EXPECT_EQ(shown.size(), 3U) << "each tab has a page of its own";
}

// Runs the loop until the switcher is at rest, awake or asleep.
// Fixture::Settle() would stop at the turn in which the viewer fails because of
// the card.
void Finish(Fixture& fixture) {
  for (int turn = 0; turn < 1000; ++turn) {
    fixture.display.busy = false;
    fixture.switcher->Tick();
    if (fixture.switcher->Idle() || fixture.switcher->Resting()) {
      return;
    }
  }
  FAIL() << "never at rest";
}

TEST(EmptyBattery, GoesInABandOverTheWarningAboutTheCard) {
  // The warning is on the panel already, or the card fails after the
  // application has requested sleep.
  for (const bool shown : {true, false}) {
    Fixture fixture;
    fixture.display.Resize({.width = 480, .height = 800});
    fixture.image = bn::test::ReadableImage();
    fixture.openFirst = false;
    fixture.storage.blocked = shown;
    fixture.Start();
    if (shown) {
      ASSERT_NO_FATAL_FAILURE(Finish(fixture));
    }
    const std::size_t refreshes = fixture.display.Count(Op::kRefresh);
    bn::ui::Screen& screen = *fixture.switcher;
    screen.SleepOnEmptyBattery();
    fixture.storage.blocked = true;
    ASSERT_NO_FATAL_FAILURE(Finish(fixture));
    EXPECT_TRUE(fixture.switcher->Resting());
    EXPECT_EQ(fixture.LinesThatBegin("library: Memory card incompatible").size(), 1U);
    EXPECT_EQ(fixture.display.Count(Op::kRefresh), refreshes + (shown ? 1U : 2U)) << shown;
    EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
    const std::string text = TextOf(fixture.viewer->Glyphs(), fixture.image);
    EXPECT_TRUE(text.starts_with(WithoutSpaces("Memory card incompatible"))) << text;
    EXPECT_TRUE(text.ends_with(WithoutSpaces(kLine))) << text;
  }
}

TEST(EmptyBattery, HasTheViewerWriteNoMoreToTheCardThanSleepDoes) {
  for (const SleepScreen chosen : {SleepScreen::kBand, SleepScreen::kPlain, SleepScreen::kCover}) {
    std::vector<int> writes;
    for (const bool batteryEmpty : {false, true}) {
      Fixture fixture;
      fixture.image = bn::test::ReadableImage();
      ASSERT_NO_FATAL_FAILURE(PutCoveredBook(fixture));
      ChooseSleepScreen(fixture, chosen);
      fixture.Start();
      fixture.Settle();
      const int before = fixture.storage.writes;
      bn::ui::Screen& screen = *fixture.switcher;
      if (batteryEmpty) {
        screen.SleepOnEmptyBattery();
      } else {
        screen.Sleep();
      }
      fixture.Settle();
      ASSERT_TRUE(fixture.switcher->Resting());
      writes.push_back(fixture.storage.writes - before);
    }
    if (chosen == SleepScreen::kCover) {
      EXPECT_LT(writes[1], writes[0]) << "sleep makes the cover and keeps it on the card";
    } else {
      EXPECT_EQ(writes[1], writes[0]);
    }
  }
}

}  // namespace
