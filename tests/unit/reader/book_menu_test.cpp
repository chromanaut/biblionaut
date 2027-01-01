#include "reader/book_menu.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "books/reading_stats.h"
#include "clock_fakes.h"
#include "core/date_time.h"
#include "core/input.h"
#include "core/light.h"
#include "core/trace_stream.h"
#include "core/wall_clock.h"
#include "display_fakes.h"
#include "draw/font.h"
#include "font_image.h"
#include "haptics_fakes.h"
#include "hw/plane_panel.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "layout/reading_choices.h"
#include "light_fakes.h"
#include "settings/about.h"
#include "settings/device_menu.h"
#include "settings/device_settings.h"
#include "settings/reader_settings.h"
#include "settings/version.h"
#include "stream_fakes.h"
#include "trace_fakes.h"
#include "ui/actions.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/menu_drawer.h"

namespace {

using bn::draw::FaceRole;
using bn::layout::Justification;
using bn::reader::BookMenu;
using bn::reader::DeviceMenu;
using bn::reader::SleepScreen;
using bn::test::SteppingClock;
using bn::ui::Action;
using bn::ui::ScreenPress;
using Took = BookMenu::Took;

// A screen that keeps what the menu chooses, as the book viewer does, and
// records each call that chooses. It can lay out text in the sans only
// where `hasSans` is set.
class KeepingOwner final : public BookMenu::Owner {
 public:
  bn::reader::ReadingStats::Day today;
  bool MenuResetStats(bn::reader::ReadingStats::Scope /*scope*/) noexcept override { return false; }
  bn::reader::ReadingStats::Day MenuDay(std::size_t daysAgo) const noexcept override {
    return daysAgo == 0 ? today : bn::reader::ReadingStats::Day{};
  }
  bn::reader::ReadingStats::Week MenuWeek() const noexcept override { return {}; }
  void MenuChooseGoal(std::uint8_t minutes) noexcept override { today.goalMinutes = minutes; }
  BookMenu::Statistics stats;
  BookMenu::Statistics MenuStatistics() const noexcept override { return stats; }
  BookMenu::Chosen MenuChosen() const noexcept override {
    ++chosenReads;
    return {.family = {kind},
            .size = size,
            .sizes = sizes,
            .bodySizes = kind == FaceRole::kSerif ? range : bn::layout::BodyRange{},
            .justification = justification,
            .margin = margin,
            .mostMargin = 100,
            .entries = entries.size(),
            .entry = entry};
  }
  std::uint8_t MenuFamilies(FaceRole asked) const noexcept override {
    return asked == FaceRole::kSerif || hasSans ? 1 : 0;
  }
  std::string_view MenuFamilyName(bn::draw::FamilyId /*family*/) const noexcept override { return {}; }
  void MenuChooseMargin(std::uint16_t chosen) noexcept override {
    calls.push_back("margin " + std::to_string(chosen));
    margin = chosen;
  }
  void MenuChooseSize(std::uint16_t chosen) noexcept override {
    calls.push_back("size " + std::to_string(chosen));
    size = chosen;
  }
  bool MenuChooseFamily(bn::draw::FamilyId family) noexcept override {
    const auto chosen = family.kind;
    calls.emplace_back(chosen == FaceRole::kSans ? "kind sans" : "kind serif");
    if (MenuFamilies(chosen) == 0) {
      return false;
    }
    kind = chosen;
    if (chosen == FaceRole::kSans && !sansSizes.empty()) {
      sizes = sansSizes;
    }
    return true;
  }
  void MenuChooseJustification(Justification chosen) noexcept override {
    calls.push_back(std::string("justification ") + bn::layout::JustificationName(chosen));
    justification = chosen;
  }
  void MenuBooks() noexcept override { calls.push_back("library"); }
  std::string MenuEntryLabel(std::size_t index) noexcept override {
    ++labelsRead;
    return entries[index].label;
  }
  std::size_t MenuEntryDepth(std::size_t index) noexcept override { return entries[index].depth; }
  bool MenuChooseEntry(std::size_t index) noexcept override {
    calls.push_back("entry " + std::to_string(index));
    return entries[index].leads;
  }
  FaceRole kind = FaceRole::kSerif;
  std::uint16_t size = 30;
  bn::layout::BodyRange range;
  std::vector<std::uint16_t> sizes = {24, 30, 36};
  bool hasSans = true;
  std::vector<std::uint16_t> sansSizes;  // Where the sans comes in sizes of its own.
  Justification justification = Justification::kRagged;
  std::uint16_t margin = 8;
  // The table of contents, which a book may not have.
  struct Entry {
    std::string label;
    std::size_t depth = 0;
    bool leads = true;  // To a page.
  };
  std::vector<Entry> entries;
  std::size_t entry = 0;
  std::size_t labelsRead = 0;
  mutable std::size_t chosenReads = 0;
  std::vector<std::string> calls;
};

// A menu over a keeping owner, with the lines it logs.
struct Fixture {
  // Passes the menu a press that asks for `action`, and returns what it did.
  Took Press(Action action) { return menu.Take(ScreenPress{.action = action}); }
  // Presses next `times` times, and then select.
  Took Select(std::size_t times) {
    for (std::size_t i = 0; i < times; ++i) {
      EXPECT_EQ(Press(Action::kNext), Took::kChanged);
    }
    return Press(Action::kSelect);
  }
  // The labels of the list shown.
  std::vector<std::string> Labels() const {
    std::vector<std::string> labels;
    labels.reserve(menu.ShownCount());
    for (std::size_t i = 0; i < menu.ShownCount(); ++i) {
      labels.push_back(menu.ShownLabel(i));
    }
    return labels;
  }
  // The rows of the list or the page shown, each its label and, after a slash,
  // its second line and its value where it has them.
  std::vector<std::string> Rows() const {
    std::vector<std::string> rows;
    for (std::size_t i = 0; i < menu.ShownCount(); ++i) {
      const bn::ui::MenuText text = menu.ShownText(i);
      std::string row = text.label;
      for (const std::string& more : {text.second, text.value}) {
        row += more.empty() ? "" : " / " + more;
      }
      rows.push_back(row);
    }
    return rows;
  }
  // The lines of text logged so far.
  std::vector<std::string> Lines() const { return bn::test::TextLines(sink.received); }

  bn::test::TraceFixture<64> trace;
  bn::test::FakeSink sink;
  bn::core::TraceStream stream{trace.tracer, sink};
  KeepingOwner owner;
  bn::test::FakeLight light;
  bn::test::FakeHaptics haptics;
  bn::reader::DeviceSettings device{stream};
  BookMenu menu{owner, device, stream};

  bn::reader::ReaderSettings Choices() const {
    bn::reader::ReaderSettings result;
    device.Collect(result);
    return result;
  }
};

// A page 400 by 600 pixels to draw the menu in, with a margin of 10, in a
// face at size 20, plain and bold, whose lines are 24 pixels tall. The face
// also comes at size 30, whose lines are 36 tall, at which the reader may read
// (UseSize()). The menu's own text is at size 20 in either case: the size
// nearest 46 thousandths of the page's width.
struct Page {
  static constexpr std::uint16_t kMargin = 10;
  static constexpr std::uint16_t kWidth = 400;
  static constexpr std::uint16_t kHeight = 600;

  Page() {
    std::vector<bn::test::ImageFace> faces;
    for (const std::uint16_t size : {std::uint16_t{20}, std::uint16_t{30}}) {
      for (const std::uint8_t style : {std::uint8_t{0}, bn::draw::kBold}) {
        bn::test::ImageFace face = bn::test::EmptyFace(0, style, size);
        if (size == 30) {
          face.lineHeight = 36;
        }
        for (std::uint32_t letter = '!'; letter <= '~'; ++letter) {
          face.glyphs[letter] = bn::test::Block(40, 8, 12, 3);
        }
        face.glyphs[' '] = bn::test::Blank(20);
        faces.push_back(face);
      }
    }
    image = bn::test::FontImageBytes(faces);
    EXPECT_EQ(fonts.Open(std::span<const std::uint8_t>(image)), bn::draw::FontStatus::kOk);
    UseSize(20);
    display.present = true;
    display.levels = 4;
    display.Resize({.width = kWidth, .height = kHeight});
    EXPECT_TRUE(panel.Start());
  }

  // Has the reader read at `size` from now on.
  void UseSize(std::uint16_t size) {
    bn::layout::ReadingChoices choices;
    choices.size = size;
    choices.pageWidth = kWidth;
    choices.pageHeight = kHeight;
    choices.pageMargin = kMargin;
    EXPECT_TRUE(setting.Choose(choices));
  }

  void Draw(BookMenu& menu) { menu.Draw(drawer, panel, kMargin); }

  // A point of the page, `x` across and `y` down in pixels, in thousandths
  // of the page, as a touch reports it: the least thousandths that come back
  // to that pixel.
  static std::uint16_t Across(std::int32_t x) { return static_cast<std::uint16_t>(((x * 1000) + kWidth - 1) / kWidth); }
  static std::uint16_t Down(std::int32_t y) { return static_cast<std::uint16_t>(((y * 1000) + kHeight - 1) / kHeight); }

  std::vector<std::uint8_t> image;
  bn::draw::FontImage fonts;
  bn::layout::FaceMeasure measure;
  bn::layout::FaceSetting setting{fonts, measure};
  SteppingClock clock;
  bn::test::FakeDisplay display;
  bn::hw::PlanePanel planes{display, clock};
  bn::ui::GlyphPanel panel{planes, clock, fonts};
  bn::ui::MenuDrawer drawer{setting, measure};
};

// A touch at `x` across and `y` down of the page, in pixels.
ScreenPress TouchAt(std::int32_t x, std::int32_t y) {
  return {.touch = true, .across = Page::Across(x), .down = Page::Down(y)};
}

// How many pieces of black ink the page holds that are as wide as it is: the
// line under the title, and, where a row is marked, the top and the bottom of
// its outline.
std::size_t WideLines(const Page& page) {
  std::int32_t wide = 0;
  for (const bn::ui::GlyphPanel::Placed& placed : page.panel.Glyphs()) {
    if (placed.kind == bn::ui::GlyphPanel::Placed::Kind::kInk && placed.ink == 3 && placed.x == 0 &&
        placed.width == 255) {
      ++wide;
    }
  }
  return static_cast<std::size_t>(wide);
}

class LocalClock final : public bn::core::WallClock {
 public:
  using Status = bn::core::WallClockStatus;
  bn::core::DateTime earliest{.year = 2026, .month = 12, .day = 31, .hour = 23, .minute = 59, .second = 42};
  std::expected<bn::core::DateTime, Status> now =
      bn::core::DateTime{.year = 2028, .month = 2, .day = 29, .hour = 23, .minute = 59, .second = 31};
  Status result = Status::kOk;
  int reads = 0;
  int writes = 0;

  bn::core::DateTime Earliest() noexcept override { return earliest; }
  std::expected<bn::core::DateTime, Status> Read() noexcept override {
    ++reads;
    return now;
  }
  Status Set(const bn::core::DateTime& time) noexcept override {
    ++writes;
    if (result == Status::kOk) {
      now = time;
    }
    return result;
  }
};

TEST(BookMenu, ReadsTheClockOnlyOnEntryAndDiscardsEditsOnBack) {
  Fixture fixture;
  LocalClock clock;
  fixture.device.UseWallClock(&clock);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"Text", "Sleep screen", "Reading statistics", "About", "Books",
                                                        "Date and time"}));
  EXPECT_EQ(clock.reads, 0);
  ASSERT_EQ(fixture.Select(5), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Date and time");
  EXPECT_EQ(fixture.menu.ShownText(5).value, "2028-02-29 23:59");
  ASSERT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownMark(), 1U);
  EXPECT_EQ(fixture.menu.ShownLabel(0), "2027");
  EXPECT_EQ(fixture.menu.ShownLabel(fixture.menu.ShownCount() - 1), "2099");
  fixture.Select(1);  // 2029, no February 29.
  EXPECT_EQ(fixture.menu.ShownText(5).value, "2029-02-28 23:59");
  fixture.Select(2);
  EXPECT_EQ(fixture.menu.ShownCount(), 28U);
  fixture.Press(Action::kBack);
  fixture.Press(Action::kBack);
  EXPECT_EQ(clock.reads, 1);
  EXPECT_EQ(clock.writes, 0);
  fixture.Select(0);
  EXPECT_EQ(fixture.menu.ShownText(5).value, "2028-02-29 23:59");
  EXPECT_EQ(clock.reads, 2);
}

TEST(BookMenu, SetsAnUnsetClockOnlyOnConfirmationAndUsesTheFirstAllowedMinute) {
  Fixture fixture;
  LocalClock clock;
  clock.now = std::unexpected(LocalClock::Status::kNotSet);
  fixture.device.UseWallClock(&clock);
  fixture.menu.Open();
  fixture.Select(5);
  EXPECT_EQ(fixture.Rows(), (std::vector<std::string>{"Year / 2027", "Month / 01", "Day / 01", "Hour (24-hour) / 00",
                                                      "Minute / 00", "Set clock / Not set"}));
  fixture.Select(1);  // Month
  EXPECT_EQ(fixture.menu.ShownCount(), 12U);
  fixture.Select(3);  // April
  fixture.Select(1);  // Day
  EXPECT_EQ(fixture.menu.ShownCount(), 30U);
  fixture.Press(Action::kPrevious);
  fixture.Select(0);  // 30
  fixture.Select(1);  // Hour
  EXPECT_EQ(fixture.menu.ShownCount(), 24U);
  fixture.Select(14);
  fixture.Select(1);  // Minute
  EXPECT_EQ(fixture.menu.ShownCount(), 60U);
  fixture.Select(5);
  EXPECT_EQ(fixture.Rows(), (std::vector<std::string>{"Year / 2027", "Month / 04", "Day / 30", "Hour (24-hour) / 14",
                                                      "Minute / 05", "Set clock / Not set"}));
  EXPECT_EQ(clock.writes, 0);
  fixture.Select(1);
  EXPECT_EQ(clock.writes, 1);
  ASSERT_TRUE(clock.now);
  EXPECT_EQ(*clock.now, (bn::core::DateTime{.year = 2027, .month = 4, .day = 30, .hour = 14, .minute = 5}));
  EXPECT_EQ(fixture.menu.ShownTitle(), "Menu");
  EXPECT_EQ(fixture.menu.ShownText(5).value, "Clock set");
  EXPECT_FALSE(fixture.device.Chosen());
}

TEST(BookMenu, RejectsEarlierTimesAndKeepsTheDraftForRetry) {
  Fixture fixture;
  LocalClock clock;
  clock.earliest = {.year = 2028, .month = 2, .day = 29, .hour = 23, .minute = 58, .second = 1};
  fixture.device.UseWallClock(&clock);
  fixture.menu.Open();
  fixture.Select(5);
  fixture.Select(4);
  EXPECT_EQ(fixture.menu.ShownMark(), 59U);
  fixture.Select(1);                             // Wrap to minute zero.
  EXPECT_EQ(fixture.Select(1), Took::kNothing);  // Try to set 23:00.
  EXPECT_EQ(clock.writes, 0);
  EXPECT_EQ(fixture.menu.ShownText(5).value, "Earliest 2028-02-29 23:59");
  fixture.Press(Action::kPrevious);
  fixture.Select(0);
  fixture.Press(Action::kPrevious);
  fixture.Select(0);  // 23:59 again.
  clock.result = LocalClock::Status::kBadTime;
  fixture.Select(1);
  EXPECT_EQ(fixture.menu.ShownText(5).value, "Invalid time");
  clock.result = LocalClock::Status::kNoAnswer;
  fixture.Select(0);
  EXPECT_EQ(fixture.menu.ShownText(5).value, "No answer");
  clock.result = LocalClock::Status::kNotSet;
  fixture.Select(0);
  EXPECT_EQ(fixture.Rows(), (std::vector<std::string>{"Year / 2028", "Month / 02", "Day / 29", "Hour (24-hour) / 23",
                                                      "Minute / 59", "Set clock / Save failed"}));
  clock.result = LocalClock::Status::kOk;
  fixture.Select(0);
  EXPECT_EQ(clock.writes, 4);
  EXPECT_EQ(clock.reads, 1);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Menu");
}

TEST(BookMenu, CanSetTheClockEntirelyByTouch) {
  Fixture fixture;
  Page page;
  LocalClock clock;
  clock.now = std::unexpected(LocalClock::Status::kNoAnswer);
  fixture.device.UseWallClock(&clock);
  fixture.menu.Open();
  fixture.menu.NoteTouch();
  const auto tap = [&](std::size_t row) {
    page.Draw(fixture.menu);
    const auto& parts = fixture.menu.Spots().parts;
    ASSERT_LT(row, parts.count);
    EXPECT_EQ(fixture.menu.Take(TouchAt(200, parts.rows[row].top + 4)), Took::kChanged);
  };
  tap(5);
  EXPECT_EQ(fixture.menu.ShownText(5).value, "No answer");
  tap(4);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Minute");
  tap(3);
  EXPECT_EQ(clock.writes, 0);
  tap(5);
  EXPECT_EQ(clock.writes, 1);
  ASSERT_TRUE(clock.now);
  EXPECT_EQ(clock.now->minute, 3);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Menu");
}

TEST(BookMenu, HasDateAndTimeLastAndKeepsTheMarkOnItWhenSettingTheClockAddsDailyReading) {
  Fixture fixture;
  LocalClock clock;
  clock.now = std::unexpected(LocalClock::Status::kNotSet);
  fixture.device.UseWallClock(&clock);
  fixture.device.UseLight(&fixture.light);
  fixture.menu.OfferSleep(true);
  fixture.menu.Open();
  std::vector<std::string> labels = {"Text",  "Sleep screen", "Light", "Turn light on", "Reading statistics",
                                     "About", "Books",        "Sleep", "Date and time"};
  EXPECT_EQ(fixture.Labels(), labels);
  EXPECT_EQ(fixture.Press(Action::kPrevious), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownMark(), 8U);
  ASSERT_EQ(fixture.Select(0), Took::kChanged);
  ASSERT_EQ(fixture.menu.ShownTitle(), "Date and time");
  // The date is known once the clock is set.
  fixture.owner.today = {.timeUs = 600'000'000, .number = 9000};
  ASSERT_EQ(fixture.Select(5), Took::kChanged);
  labels.insert(labels.begin() + 5, "Daily reading");
  EXPECT_EQ(fixture.Labels(), labels);
  EXPECT_EQ(fixture.menu.ShownMark(), 9U);
  EXPECT_EQ(fixture.menu.ShownText(9).value, "Clock set");
  EXPECT_TRUE(fixture.owner.calls.empty());
}

TEST(BookMenu, ShowsInItsTopListWhatTheReaderChose) {
  Fixture fixture;
  fixture.owner.kind = FaceRole::kSans;
  fixture.owner.size = 36;
  fixture.owner.justification = Justification::kAsTheBook;
  fixture.device.ChooseSleepScreen(SleepScreen::kBand);
  EXPECT_FALSE(fixture.menu.IsOpen());
  fixture.menu.Open();
  ASSERT_TRUE(fixture.menu.IsOpen());
  EXPECT_EQ(fixture.menu.ShownTitle(), "Menu");
  EXPECT_EQ(fixture.Rows(),
            (std::vector<std::string>{"Text / Sans, large, as in the book", "Sleep screen / A band over the page",
                                      "Reading statistics", "About", "Books"}));
  EXPECT_EQ(fixture.menu.TheMenu().Mark(), 0U);
}

TEST(BookMenu, HasLightInItsTopListOnlyOnADeviceWithALight) {
  Fixture fixture;
  fixture.light.level = bn::core::LightAt(40);
  fixture.device.UseLight(&fixture.light);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Rows(),
            (std::vector<std::string>{"Text / Serif, medium, left", "Sleep screen / The book's cover", "Light / 40",
                                      "Turn light off", "Reading statistics", "About", "Books"}));
  // Reading statistics, About and Books follow both light actions.
  EXPECT_EQ(fixture.Select(6), Took::kClosed);
  EXPECT_EQ(fixture.owner.calls.back(), "library");
  fixture.device.UseLight(nullptr);
  fixture.menu.Open();
  EXPECT_EQ(fixture.menu.ShownCount(), 5U);
  EXPECT_EQ(fixture.Select(4), Took::kClosed);
  EXPECT_EQ(fixture.owner.calls.back(), "library");
}

TEST(BookMenu, TogglesTheLightAndKeepsTheResult) {
  Fixture fixture;
  fixture.light.warm = true;
  fixture.light.warmth = 35;
  fixture.device.UseLight(&fixture.light);
  fixture.menu.Open();
  EXPECT_EQ(fixture.menu.ShownLabel(3), "Turn light on");
  EXPECT_EQ(fixture.Select(3), Took::kClosed);
  EXPECT_EQ(fixture.light.level, bn::core::kFirstLightLevel);
  EXPECT_EQ(fixture.Choices().lightOn, true);

  // Preserve even a level between slider positions.
  fixture.light.Set(317);
  fixture.menu.Open();
  EXPECT_EQ(fixture.menu.ShownLabel(3), "Turn light off");
  EXPECT_EQ(fixture.Select(3), Took::kClosed);
  EXPECT_EQ(fixture.light.level, 0);
  EXPECT_EQ(fixture.Choices().lightOn, false);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(3), Took::kClosed);
  EXPECT_EQ(fixture.light.level, 317);
  EXPECT_EQ(fixture.light.warmth, 35);
  EXPECT_TRUE(fixture.light.warmths.empty());
  EXPECT_EQ(fixture.Choices().lightOn, true);
  EXPECT_EQ(fixture.Choices().light, bn::core::LightPosition(317));
}

TEST(BookMenu, RequestsSleepOnceWithoutChangingTheSleepScreenOrOpeningTheLibrary) {
  Fixture fixture;
  fixture.device.UseLight(&fixture.light);
  fixture.menu.OfferSleep(true);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"Text", "Sleep screen", "Light", "Turn light on",
                                                        "Reading statistics", "About", "Books", "Sleep"}));
  EXPECT_EQ(fixture.Rows().back(), "Sleep / On battery only");
  EXPECT_FALSE(fixture.menu.TakeSleepRequest());
  EXPECT_EQ(fixture.Select(7), Took::kClosed);
  EXPECT_TRUE(fixture.menu.TakeSleepRequest());
  EXPECT_FALSE(fixture.menu.TakeSleepRequest());
  EXPECT_TRUE(fixture.owner.calls.empty());
}

TEST(BookMenu, HasVibrationInItsTopListOnlyOnADeviceWithAMotor) {
  Fixture fixture;
  fixture.light.level = bn::core::LightAt(40);
  fixture.device.UseLight(&fixture.light);
  fixture.device.UseHaptics(&fixture.haptics);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Rows(),
            (std::vector<std::string>{"Text / Serif, medium, left", "Sleep screen / The book's cover", "Light / 40",
                                      "Turn light off", "Vibration / On", "Reading statistics", "About", "Books"}));
  // Books is last with or without the motor.
  EXPECT_EQ(fixture.Select(7), Took::kClosed);
  EXPECT_EQ(fixture.owner.calls.back(), "library");
  fixture.device.UseHaptics(nullptr);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"Text", "Sleep screen", "Light", "Turn light off",
                                                        "Reading statistics", "About", "Books"}));
  // Without the light, Vibration comes after Sleep screen.
  fixture.device.UseLight(nullptr);
  fixture.device.UseHaptics(&fixture.haptics);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Labels(),
            (std::vector<std::string>{"Text", "Sleep screen", "Vibration", "Reading statistics", "About", "Books"}));
  EXPECT_TRUE(fixture.haptics.sets.empty());
}

TEST(BookMenu, TurnsTheVibrationOnOrOffAtOnceAndKeepsTheChoice) {
  Fixture fixture;
  fixture.device.UseHaptics(&fixture.haptics);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(2), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Vibration");
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"On", "Off"}));
  // The mark is on the choice in force.
  EXPECT_EQ(fixture.menu.TheMenu().Mark(), 0U);
  EXPECT_EQ(fixture.Select(1), Took::kChanged);
  EXPECT_FALSE(fixture.haptics.on);
  EXPECT_EQ(fixture.Choices().vibration, false);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Menu");
  EXPECT_EQ(fixture.Rows()[2], "Vibration / Off");
  // Choosing Off again still records an explicit choice.
  EXPECT_EQ(fixture.Press(Action::kSelect), Took::kChanged);
  EXPECT_EQ(fixture.menu.TheMenu().Mark(), 1U);
  EXPECT_EQ(fixture.Press(Action::kSelect), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Menu");
  EXPECT_EQ(fixture.Press(Action::kSelect), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kPrevious), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kSelect), Took::kChanged);
  EXPECT_TRUE(fixture.haptics.on);
  EXPECT_EQ(fixture.haptics.sets, (std::vector<bool>{false, false, true}));
  EXPECT_EQ(fixture.Choices().vibration, true);
  EXPECT_EQ(fixture.Lines(), (std::vector<std::string>{"book: vibration chosen: off", "book: vibration chosen: off",
                                                       "book: vibration chosen: on"}));
}

TEST(BookMenu, OpensTheTextPageWithWhatItsOwnerHas) {
  Fixture fixture;
  fixture.menu.Open();
  EXPECT_FALSE(fixture.menu.TextOpen());
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  ASSERT_TRUE(fixture.menu.TextOpen());
  EXPECT_EQ(fixture.menu.ShownTitle(), "Text");
  EXPECT_EQ(fixture.Rows(),
            (std::vector<std::string>{"Typeface / Serif", "Size / Medium", "Alignment / Left", "Margins / 8 px"}));
  EXPECT_EQ(fixture.menu.ShownMark(), 0U);
  fixture.menu.LogShown();
  EXPECT_EQ(fixture.Lines(),
            std::vector<std::string>{"book: menu: Text: Serif, Medium, Left, margin 8 px, the mark on 1"});
  // Back goes up to the top list, with nothing chosen.
  EXPECT_EQ(fixture.Press(Action::kBack), Took::kChanged);
  EXPECT_FALSE(fixture.menu.TextOpen());
  EXPECT_EQ(fixture.menu.ShownTitle(), "Menu");
  EXPECT_TRUE(fixture.owner.calls.empty());
}

TEST(BookMenu, PassesItsOwnerWhatEachRowOfTheTextPageIsSetTo) {
  Fixture fixture;
  fixture.menu.UseButtonRow(true);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  // Right goes on to the next choice, and Left back, around an option.
  EXPECT_EQ(fixture.Press(Action::kNextChapter), Took::kChanged);
  EXPECT_EQ(fixture.Rows()[0], "Typeface / Sans");
  EXPECT_EQ(fixture.Press(Action::kNextChapter), Took::kChanged);
  EXPECT_EQ(fixture.owner.calls, (std::vector<std::string>{"kind sans", "kind serif"}));
  fixture.owner.calls.clear();
  // Down marks Size, a slider, which stops at its ends.
  EXPECT_EQ(fixture.Press(Action::kNext), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kNextChapter), Took::kChanged);
  EXPECT_EQ(fixture.Rows()[1], "Size / Large");
  EXPECT_EQ(fixture.Press(Action::kNextChapter), Took::kNothing);
  EXPECT_EQ(fixture.owner.calls, std::vector<std::string>{"size 36"});
  fixture.owner.calls.clear();
  // Confirm marks the next, Alignment, and Left goes around to its last choice.
  EXPECT_EQ(fixture.Press(Action::kSelect), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownMark(), 2U);
  EXPECT_EQ(fixture.Press(Action::kPreviousChapter), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kPreviousChapter), Took::kChanged);
  EXPECT_EQ(fixture.owner.calls, (std::vector<std::string>{"justification justified", "justification as in the book"}));
  // The top list shows it all.
  EXPECT_EQ(fixture.Press(Action::kBack), Took::kChanged);
  EXPECT_EQ(fixture.Rows()[0], "Text / Serif, large, as in the book");
}

TEST(BookMenu, ChangesTheMarkedRowAtSelectOnADeviceWithoutTheRowOfButtons) {
  Fixture fixture;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kSelect), Took::kChanged);
  EXPECT_EQ(fixture.Rows()[0], "Typeface / Sans");
  EXPECT_EQ(fixture.menu.ShownMark(), 0U);
  // Size, from Medium: the largest, and then around to the smallest.
  EXPECT_EQ(fixture.Press(Action::kNext), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kSelect), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kSelect), Took::kChanged);
  EXPECT_EQ(fixture.Rows()[1], "Size / Small");
  EXPECT_EQ(fixture.owner.calls, (std::vector<std::string>{"kind sans", "size 36", "size 24"}));
}

TEST(BookMenu, NamesAnImagesSizesByHowManyItHasAndNumbersMoreThanSeven) {
  Fixture fixture;
  // The names that Size goes through from the smallest.
  const auto sizes = [&fixture] {
    fixture.owner.size = fixture.owner.sizes.front();
    fixture.menu.Open();
    EXPECT_EQ(fixture.Select(0), Took::kChanged);
    EXPECT_EQ(fixture.Press(Action::kNext), Took::kChanged);
    std::vector<std::string> names;
    do {
      names.push_back(fixture.menu.ShownText(1).value);
    } while (names.size() < 20 && fixture.Press(Action::kNextChapter) == Took::kChanged);
    return names;
  };
  const std::vector<std::vector<std::string>> names = {
      {"Medium"},
      {"Small", "Large"},
      {"Small", "Medium", "Large"},
      {"Smallest", "Small", "Large", "Largest"},
      {"Smallest", "Small", "Medium", "Large", "Largest"},
      {"Smallest", "Smaller", "Small", "Large", "Larger", "Largest"},
      {"Smallest", "Smaller", "Small", "Medium", "Large", "Larger", "Largest"},
  };
  for (const std::vector<std::string>& named : names) {
    fixture.owner.sizes.clear();
    for (std::size_t index = 0; index < named.size(); ++index) {
      fixture.owner.sizes.push_back(static_cast<std::uint16_t>(20 + (4 * index)));
    }
    EXPECT_EQ(sizes(), named);
  }
  // Eight sizes are numbered, on the page and in the top list.
  fixture.owner.sizes = {20, 22, 24, 26, 28, 30, 32, 34};
  EXPECT_EQ(sizes(),
            (std::vector<std::string>{"1 of 8", "2 of 8", "3 of 8", "4 of 8", "5 of 8", "6 of 8", "7 of 8", "8 of 8"}));
  fixture.owner.size = 24;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Rows()[0], "Text / Serif, size 3 of 8, left");
}

TEST(BookMenu, StepsThroughEveryPixelOnlyForTheScalableFamily) {
  Fixture fixture;
  fixture.owner.range = {22, 38};
  fixture.owner.size = 22;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Rows()[0], "Text / Serif, 22 px, left");
  ASSERT_EQ(fixture.Select(0), Took::kChanged);
  ASSERT_EQ(fixture.Press(Action::kNext), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kPreviousChapter), Took::kNothing);
  for (std::uint16_t size = 23; size <= 38; ++size) {
    ASSERT_EQ(fixture.Press(Action::kNextChapter), Took::kChanged);
    EXPECT_EQ(fixture.Rows()[1], "Size / " + std::to_string(size) + " px");
    EXPECT_EQ(fixture.owner.size, size);
  }
  EXPECT_EQ(fixture.Press(Action::kNextChapter), Took::kNothing);
  ASSERT_EQ(fixture.Press(Action::kPrevious), Took::kChanged);
  ASSERT_EQ(fixture.Press(Action::kNextChapter), Took::kChanged);
  EXPECT_EQ(fixture.Rows()[1], "Size / Large");
  ASSERT_EQ(fixture.Press(Action::kNextChapter), Took::kChanged);
  EXPECT_EQ(fixture.Rows()[1], "Size / 38 px");
}

TEST(BookMenu, NamesASizeThatTheImageLacksAsTheNearestItHas) {
  Fixture fixture;
  fixture.owner.size = 35;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Rows()[0], "Text / Serif, large, left");
  fixture.owner.size = 10;
  EXPECT_EQ(fixture.Rows()[0], "Text / Serif, small, left");
}

// The glyphs of text from the bottom of the Text page's last row down.
std::vector<bn::ui::GlyphPanel::Placed> SampleOn(const Page& page, const BookMenu& menu) {
  const bn::ui::PartSpots& rows = menu.PageSpots();
  const std::int32_t from = rows.rows.at(rows.count - 1).bottom;
  std::vector<bn::ui::GlyphPanel::Placed> found;
  for (const bn::ui::GlyphPanel::Placed& glyph : page.panel.Glyphs()) {
    if (glyph.kind == bn::ui::GlyphPanel::Placed::Kind::kGlyph && glyph.y >= from) {
      found.push_back(glyph);
    }
  }
  return found;
}

TEST(BookMenu, ShowsASampleBelowTheTextPagesRowsInWhatTheyAreSetTo) {
  Fixture fixture;
  Page page;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  page.Draw(fixture.menu);
  const std::vector<bn::ui::GlyphPanel::Placed> small = SampleOn(page, fixture.menu);
  ASSERT_FALSE(small.empty());
  const std::int32_t end = fixture.menu.PageSpots().rows[2].bottom;
  // The sample is in the size that the reader reads in, and the rows are not:
  // at a larger one, they end where they did, and the sample, whose lines are
  // higher, reaches further down.
  page.UseSize(30);
  page.Draw(fixture.menu);
  EXPECT_EQ(fixture.menu.PageSpots().rows[2].bottom, end);
  const std::vector<bn::ui::GlyphPanel::Placed> large = SampleOn(page, fixture.menu);
  ASSERT_FALSE(large.empty());
  EXPECT_GT(large.back().y, small.back().y);
  // It is as far in from the side as the margin chosen, and the rows stay.
  const auto left = [&page, &fixture] {
    std::int32_t least = Page::kWidth;
    for (const bn::ui::GlyphPanel::Placed& glyph : SampleOn(page, fixture.menu)) {
      least = std::min<std::int32_t>(least, glyph.x);
    }
    return least;
  };
  fixture.owner.margin = 20;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  page.Draw(fixture.menu);
  const std::int32_t narrow = left();
  fixture.owner.margin = 60;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  page.Draw(fixture.menu);
  EXPECT_EQ(left() - narrow, 40);
  EXPECT_EQ(fixture.menu.PageSpots().rows[2].bottom, end);
}

TEST(BookMenu, RecordsAChoiceEvenWhenItIsTheOneInForce) {
  Fixture fixture;
  fixture.menu.Open();
  // Sleep screen, whose mark is on the cover, the one in force.
  EXPECT_EQ(fixture.Select(1), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Sleep screen");
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"The book's cover", "A band over the page", "A plain page"}));
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_TRUE(fixture.device.Chosen());
  EXPECT_EQ(fixture.Choices().sleepScreen, SleepScreen::kCover);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Menu");
  // From the cover, two items on is a plain page.
  EXPECT_EQ(fixture.Press(Action::kSelect), Took::kChanged);
  EXPECT_EQ(fixture.Select(2), Took::kChanged);
  EXPECT_EQ(fixture.Choices().sleepScreen, SleepScreen::kPlain);
  EXPECT_EQ(fixture.Rows()[1], "Sleep screen / A plain page");
}

TEST(BookMenu, HasNothingToChooseInTypefaceWhereTheImageHasOne) {
  Fixture fixture;
  fixture.owner.hasSans = false;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.Rows()[0], "Typeface / The only one on this device / Serif");
  EXPECT_EQ(fixture.Press(Action::kNextChapter), Took::kNothing);
  EXPECT_EQ(fixture.Press(Action::kPreviousChapter), Took::kNothing);
  EXPECT_TRUE(fixture.owner.calls.empty());
}

// The Text page of a menu that a finger has touched, as the panel shows it.
void ShowTextPage(Fixture& fixture, Page& page) {
  fixture.menu.NoteTouch();
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  fixture.menu.NoteTouch();
  page.Draw(fixture.menu);
  fixture.menu.PanelShowed();
  ASSERT_TRUE(fixture.menu.TakesEvents());
}

TEST(BookMenu, AppliesOnlyTheLastPixelOfADragWhenThePanelIsReady) {
  Fixture fixture;
  fixture.owner.range = {22, 38};
  Page page;
  ShowTextPage(fixture, page);
  const auto row = fixture.menu.PageSpots().rows[1];
  const auto down = Page::Down((row.top + row.bottom) / 2);
  using enum bn::core::InputEventKind;
  fixture.menu.TakeEvent({.kind = kTouch, .across = Page::Across((row.from + row.to) / 2), .down = down});
  fixture.menu.TakeEvent({.kind = kTouchMove, .across = Page::Across(row.to), .down = down});
  EXPECT_EQ(fixture.menu.ShownText(1).value, "38 px");
  fixture.menu.TakeEvent({.kind = kTouchLift, .across = Page::Across(row.from), .down = down});
  EXPECT_EQ(fixture.menu.ShownText(1).value, "22 px");
  EXPECT_TRUE(fixture.owner.calls.empty());
  page.Draw(fixture.menu);
  EXPECT_EQ(fixture.owner.calls, std::vector<std::string>{"size 22"});
}

TEST(BookMenu, SizeButtonsChooseOneFontSizeWithoutDragging) {
  Fixture fixture;
  Page page;
  ShowTextPage(fixture, page);
  const auto row = fixture.menu.PageSpots().rows[1];
  const auto down = Page::Down((row.top + row.bottom) / 2);
  using enum bn::core::InputEventKind;
  fixture.menu.TakeEvent({.kind = kTouch, .across = Page::Across(32), .down = down});
  fixture.menu.TakeEvent({.kind = kTouchLift, .across = Page::Across(368), .down = down});
  EXPECT_TRUE(fixture.menu.RedrawDue());
  page.Draw(fixture.menu);
  EXPECT_EQ(fixture.owner.size, 24);
  fixture.menu.TakeEvent({.kind = kTouch, .across = Page::Across(368), .down = down});
  page.Draw(fixture.menu);
  EXPECT_EQ(fixture.owner.size, 30);
}

TEST(BookMenu, PassesItsOwnerAChoiceThatCameAsThePanelRefreshedOnlyOnceItIsDrawn) {
  using Kind = bn::core::InputEventKind;
  Fixture fixture;
  Page page;
  ShowTextPage(fixture, page);
  // A finger drags Size from the middle to its end and back a little, and
  // lifts; and then touches Typeface twice.
  const bn::ui::PartSpots::Row size = fixture.menu.PageSpots().rows[1];
  const std::uint16_t down = Page::Down((size.top + size.bottom) / 2);
  const auto finger = [&fixture](Kind kind, std::int32_t x, std::uint16_t y) {
    fixture.menu.TakeEvent({.kind = kind, .across = Page::Across(x), .down = y});
  };
  finger(Kind::kTouch, (size.from + size.to) / 2, down);
  finger(Kind::kTouchMove, size.to + 4, down);
  EXPECT_EQ(fixture.menu.ShownText(1).value, "Large");
  finger(Kind::kTouchMove, size.from, down);
  EXPECT_FALSE(fixture.menu.RedrawDue());
  finger(Kind::kTouchLift, size.from, down);
  EXPECT_TRUE(fixture.menu.RedrawDue());
  const std::uint16_t typeface = Page::Down(fixture.menu.PageSpots().rows[0].top + 4);
  finger(Kind::kTouch, 200, typeface);
  finger(Kind::kTouchLift, 200, typeface);
  EXPECT_EQ(fixture.Rows(),
            (std::vector<std::string>{"Typeface / Sans", "Size / Small", "Alignment / Left", "Margins / 8 px"}));
  // The panel may still be refreshing, so the owner has heard of none of it.
  EXPECT_TRUE(fixture.owner.calls.empty());
  page.Draw(fixture.menu);
  EXPECT_EQ(fixture.owner.calls, (std::vector<std::string>{"size 24", "kind sans"}));
  page.Draw(fixture.menu);
  EXPECT_EQ(fixture.owner.calls.size(), 2U);
}

TEST(BookMenu, PassesItsOwnerTheSizeThatAFingerSetWhereAButtonMarksAnotherRow) {
  using Kind = bn::core::InputEventKind;
  Fixture fixture;
  Page page;
  ShowTextPage(fixture, page);
  const bn::ui::PartSpots::Row size = fixture.menu.PageSpots().rows[1];
  const std::uint16_t down = Page::Down((size.top + size.bottom) / 2);
  const std::uint16_t middle = Page::Across((size.from + size.to) / 2);
  fixture.menu.TakeEvent({.kind = Kind::kTouch, .across = middle, .down = down});
  // A volume key moves the mark from Size to Alignment while the finger holds
  // Size.
  fixture.menu.TakeEvent({.button = bn::core::Button::kDown, .kind = Kind::kPress});
  fixture.menu.TakeEvent({.kind = Kind::kTouchMove, .across = Page::Across(size.to), .down = down});
  fixture.menu.TakeEvent({.kind = Kind::kTouchLift, .across = Page::Across(size.to), .down = down});
  EXPECT_EQ(fixture.menu.ShownText(1).value, "Large");
  EXPECT_EQ(fixture.menu.ShownMark(), 2U);
  page.Draw(fixture.menu);
  EXPECT_EQ(fixture.owner.calls, std::vector<std::string>{"size 36"});
  EXPECT_EQ(fixture.menu.ShownText(1).value, "Large");
}

TEST(BookMenu, OffersTheSizesOfTheTypefaceChosen) {
  Fixture fixture;
  fixture.owner.sansSizes = {20, 24, 28, 30, 36};
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.Rows()[1], "Size / Medium");
  // The size in force, 30, is the fourth of the sans's five.
  EXPECT_EQ(fixture.Press(Action::kNextChapter), Took::kChanged);
  EXPECT_EQ(fixture.Rows()[1], "Size / Large");
  EXPECT_EQ(fixture.Press(Action::kNext), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kPreviousChapter), Took::kChanged);
  EXPECT_EQ(fixture.Rows()[1], "Size / Medium");
  EXPECT_EQ(fixture.owner.calls, (std::vector<std::string>{"kind sans", "size 28"}));
}

TEST(BookMenu, PassesItsOwnerAChoiceBeforeThePressThatComesAfterIt) {
  Fixture fixture;
  Page page;
  ShowTextPage(fixture, page);
  // Right, as the panel refreshes; Back, which leaves the page; and then, from
  // the presses that wait for the panel, Back out of the menu.
  fixture.menu.TakeEvent({.button = bn::core::Button::kRight, .kind = bn::core::InputEventKind::kPress});
  fixture.menu.TakeEvent({.button = bn::core::Button::kBack, .kind = bn::core::InputEventKind::kPress});
  EXPECT_FALSE(fixture.menu.TextOpen());
  EXPECT_FALSE(fixture.menu.TakesEvents());
  EXPECT_TRUE(fixture.menu.RedrawDue());
  EXPECT_TRUE(fixture.owner.calls.empty());
  EXPECT_EQ(fixture.Press(Action::kBack), Took::kClosed);
  EXPECT_EQ(fixture.owner.calls, std::vector<std::string>{"kind sans"});
}

TEST(BookMenu, ShowsItsMarkOnTheTextPageOnlyOnceAButtonIsPressed) {
  Fixture fixture;
  Page page;
  ShowTextPage(fixture, page);
  EXPECT_EQ(WideLines(page), 1U);
  // Right at the size's end would do nothing else; here it marks the row that
  // it changes.
  fixture.menu.TakeEvent({.button = bn::core::Button::kDown, .kind = bn::core::InputEventKind::kPress});
  EXPECT_TRUE(fixture.menu.RedrawDue());
  page.Draw(fixture.menu);
  EXPECT_EQ(WideLines(page), 3U);
  // A finger hides it again, even where it lands on nothing.
  fixture.menu.TakeEvent({.kind = bn::core::InputEventKind::kTouch, .across = 500, .down = 990});
  EXPECT_TRUE(fixture.menu.RedrawDue());
  page.Draw(fixture.menu);
  EXPECT_EQ(WideLines(page), 1U);
}

TEST(BookMenu, OffersDailyReadingWhenTheClockKnowsTheDate) {
  Fixture fixture;
  fixture.owner.today = {.timeUs = 600'000'000, .number = 9000};
  fixture.menu.Open();
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"Text", "Sleep screen", "Reading statistics", "Daily reading",
                                                        "About", "Books"}));
  ASSERT_EQ(fixture.Select(3), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Daily reading");
  EXPECT_FALSE(fixture.menu.ShownText(2).percent);
  ASSERT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Daily goal");
  EXPECT_EQ(fixture.menu.ShownMark(), 0U);
  ASSERT_EQ(fixture.Select(4), Took::kChanged);
  EXPECT_EQ(fixture.owner.today.goalMinutes, 20U);
  EXPECT_EQ(fixture.menu.ShownText(2).percent, 50);
  EXPECT_EQ(fixture.menu.ShownText(2).value, "10 min");
  ASSERT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownMark(), 4U);
  EXPECT_EQ(fixture.Press(Action::kBack), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kBack), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownMark(), 3U);
}

TEST(BookMenu, GroupsReadingStatisticsAndReturnsToTheSameItem) {
  Fixture fixture;
  auto& stats = fixture.owner.stats;
  stats.totals.lifetime = {.timeUs = 90'000'000'000, .pages = 900, .finished = 3};
  stats.totals.session = {.timeUs = 13'000'000, .pages = 1};
  stats.totals.book = {.timeUs = 5'400'000'000, .pages = 72, .paceTimeUs = 600'000'000, .paceCharacters = 10000};
  stats.progress = {
      .bookLeft = 70'000, .chapterLeft = 400, .share = bn::reader::BookProgress::Share{.percent = 42, .exact = false}};
  fixture.menu.Open();
  ASSERT_EQ(fixture.Select(2), Took::kChanged);
  ASSERT_EQ(fixture.menu.ShownTitle(), "Reading statistics");
  const auto& lists = fixture.menu.TheMenu().Source();
  EXPECT_EQ(lists.MenuHeadingAt(BookMenu::kStatistics, 0).text, "This session");
  EXPECT_EQ(lists.MenuHeadingAt(BookMenu::kStatistics, 2).text, "This book");
  EXPECT_EQ(lists.MenuHeadingAt(BookMenu::kStatistics, 8).text, "Lifetime");
  EXPECT_EQ(lists.MenuHeadingAt(BookMenu::kStatistics, 6).text, "Time left");
  EXPECT_EQ(fixture.Rows(),
            (std::vector<std::string>{"Time / 13 sec", "Pages / 1", "Time / 1h 30m", "Pages / 72", "Progress / ~42%",
                                      "Speed / 1000 chars/min", "Chapter / <1 min", "Book / ~1h 10m", "Time / 25h 0m",
                                      "Pages / 900", "Books finished / 3", "Manage statistics"}));
  EXPECT_EQ(fixture.menu.ShownText(4).percent, 42);
  EXPECT_EQ(fixture.Press(Action::kSelect), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Menu");
  EXPECT_EQ(fixture.menu.ShownMark(), 2U);
  EXPECT_TRUE(fixture.owner.calls.empty());
}

TEST(BookMenu, UsesRecentPaceForSpeedAndBothTimeEstimates) {
  Fixture fixture;
  auto& stats = fixture.owner.stats;
  stats.totals.book = {.paceTimeUs = 1'200'000'000, .paceCharacters = 10000};
  stats.totals.recentUsPerCharacter = 60'000;
  stats.progress = {
      .bookLeft = 10000, .chapterLeft = 2000, .share = bn::reader::BookProgress::Share{.percent = 42, .exact = true}};
  fixture.menu.Open();
  ASSERT_EQ(fixture.Select(2), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownText(5).value, "1000 chars/min");
  EXPECT_EQ(fixture.menu.ShownText(6).value, "~2 min");
  EXPECT_EQ(fixture.menu.ShownText(7).value, "~10 min");
}

TEST(BookMenu, DistinguishesMissingProgressFromLearningAndFinishing) {
  Fixture fixture;
  fixture.menu.Open();
  ASSERT_EQ(fixture.Select(2), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownText(4).value, "Unavailable");
  EXPECT_EQ(fixture.menu.ShownText(5).value, "Learning");
  EXPECT_EQ(fixture.menu.ShownText(6).value, "Unavailable");
  EXPECT_EQ(fixture.menu.ShownText(7).value, "Unavailable");
  auto& page = fixture.owner.stats.progress;
  page.chapterLeft = 0;
  page.share = bn::reader::BookProgress::Share{.percent = 99, .exact = true};
  page.bookLeft = 10;
  EXPECT_EQ(fixture.menu.ShownText(4).value, "99%");
  EXPECT_EQ(fixture.menu.ShownText(6).value, "Done");
  EXPECT_EQ(fixture.menu.ShownText(7).value, "Learning");
  page.bookLeft = 0;
  EXPECT_EQ(fixture.menu.ShownText(7).value, "Done");
}

TEST(BookMenu, EstimatesWithSlowPaceAndDoesNotWrapLargeTotals) {
  Fixture fixture;
  auto& stats = fixture.owner.stats;
  stats.totals.book = {.paceTimeUs = 100'000'000, .paceCharacters = 1};
  stats.progress = {
      .bookLeft = UINT64_MAX, .chapterLeft = 1, .share = bn::reader::BookProgress::Share{.percent = 1, .exact = false}};
  fixture.menu.Open();
  ASSERT_EQ(fixture.Select(2), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownText(5).value, "<1 char/min");
  EXPECT_EQ(fixture.menu.ShownText(6).value, "~2 min");
  EXPECT_EQ(fixture.menu.ShownText(7).value, "Unavailable");
  stats.totals.book = {.paceTimeUs = UINT64_MAX, .paceCharacters = UINT64_MAX / 60'000};
  EXPECT_EQ(fixture.menu.ShownText(5).value, "1000 chars/min");
}

TEST(BookMenu, ClosesAndRequestsTheLibraryWhenBooksIsChosen) {
  Fixture fixture;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(4), Took::kClosed);
  EXPECT_FALSE(fixture.menu.IsOpen());
  EXPECT_EQ(fixture.owner.calls, std::vector<std::string>{"library"});
  // One press of Up from the first row also reaches Books.
  fixture.menu.Open();
  EXPECT_EQ(fixture.Press(Action::kPrevious), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kSelect), Took::kClosed);
  EXPECT_EQ(fixture.owner.calls, (std::vector<std::string>{"library", "library"}));
}

TEST(BookMenu, HasContentsFirstInItsTopListOnlyForABookThatHasThem) {
  Fixture fixture;
  fixture.owner.entries = {{.label = "Chapter 1"}};
  fixture.menu.Open();
  EXPECT_EQ(fixture.Labels(),
            (std::vector<std::string>{"Contents", "Text", "Sleep screen", "Reading statistics", "About", "Books"}));
  // The last item is still Books, with the light before it or not.
  EXPECT_EQ(fixture.Select(5), Took::kClosed);
  EXPECT_EQ(fixture.owner.calls.back(), "library");
  fixture.device.UseLight(&fixture.light);
  fixture.menu.Open();
  EXPECT_EQ(fixture.menu.ShownCount(), 8U);
  EXPECT_EQ(fixture.Select(7), Took::kClosed);
  EXPECT_EQ(fixture.owner.calls.back(), "library");
  // The list keeps its items while the menu is open, whatever becomes of the
  // contents.
  fixture.menu.Open();
  fixture.owner.entries.clear();
  EXPECT_EQ(fixture.menu.ShownCount(), 8U);
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Contents");
  EXPECT_EQ(fixture.menu.ShownCount(), 0U);
}

TEST(BookMenu, ShowsTheBuildAndTheDeviceInItsAboutListBeforeBooks) {
  Fixture fixture;
  Page page;
  fixture.owner.entries = {{.label = "Chapter 1"}};
  fixture.device.UseLight(&fixture.light);
  fixture.device.UseHaptics(&fixture.haptics);
  fixture.menu.OfferSleep(true);
  fixture.menu.UseButtonRow(true);
  const bn::reader::AboutDevice device{.name = "Xteink X4", .serialNumber = "00:00:5E:00:53:01", .fonts = &page.fonts};
  fixture.menu.DescribeDevice(device);
  fixture.menu.Open();
  const std::vector<std::string> labels = fixture.Labels();
  ASSERT_EQ(labels.size(), 10U);
  EXPECT_EQ(labels[7], "About");
  EXPECT_EQ(labels[8], "Books");
  EXPECT_EQ(fixture.Select(7), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "About");
  const std::vector<std::string> rows = fixture.Rows();
  ASSERT_EQ(rows.size(), bn::reader::AboutCount(device));
  EXPECT_EQ(rows[0], std::string("Version / ") + bn::reader::Release());
  EXPECT_EQ(rows[1], std::string("Commit / ") + bn::reader::Commit());
  EXPECT_EQ(rows[2], "Device / Xteink X4");
  EXPECT_EQ(rows[3], "Serial number / 00:00:5E:00:53:01");
  EXPECT_EQ(rows[4], "Fonts / 20 to 30 pixels");
  fixture.owner.range = {22, 38};
  EXPECT_EQ(fixture.Rows().at(4), "Fonts / 22 to 38 pixels");
  // The library settings use this same description for their About list.
  const auto described = fixture.menu.DeviceDescribed();
  EXPECT_EQ(described.bodySizes.first, 22);
  EXPECT_EQ(described.bodySizes.last, 38);
  fixture.menu.LogShown();
  EXPECT_EQ(fixture.Lines().back(), "book: menu: About, " + std::to_string(rows.size()) + " items, the mark on 1");
  // These rows ignore select and taps, so the menu does not redraw.
  EXPECT_EQ(fixture.Press(Action::kSelect), Took::kNothing);
  page.Draw(fixture.menu);
  const std::int32_t commit = fixture.menu.Spots().parts.rows[1].top + 4;
  EXPECT_EQ(fixture.menu.Take(TouchAt(200, commit)), Took::kNothing);
  EXPECT_EQ(fixture.menu.ShownMark(), 0U);
  // The menu forwards the list's headings.
  const bn::ui::MenuSource& lists = fixture.menu.TheMenu().Source();
  for (std::size_t index = 0; index < rows.size(); ++index) {
    EXPECT_EQ(lists.MenuHeadingAt(BookMenu::kAbout, index).text, bn::reader::AboutHeadingAt(device, index).text)
        << rows[index];
  }
  EXPECT_EQ(lists.MenuHeadingAt(BookMenu::kAbout, 5).text, "Included in Biblionaut");
  EXPECT_EQ(lists.MenuHeadingAt(BookMenu::kTop, 2).text, "");
  // Its pages turn like those of any long list.
  EXPECT_EQ(fixture.Press(Action::kNextChapter), Took::kChanged);
  EXPECT_GT(fixture.menu.ShownMark(), 1U);
  EXPECT_EQ(fixture.Press(Action::kBack), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Menu");
  EXPECT_TRUE(fixture.owner.calls.empty());
}

// Opens About, the item before Books, in a menu just opened. Returns the row of
// its first credit, ESP-IDF, on a device that reports nothing of itself.
std::size_t OpenAbout(Fixture& fixture) {
  EXPECT_EQ(fixture.Press(Action::kPrevious), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kPrevious), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kSelect), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "About");
  return bn::reader::AboutCount({}) - bn::reader::Acknowledgements().size();
}

TEST(BookMenu, OpensAnIncludedProjectsLicenseTextAtSelectAndReturnsToItsRowAtBack) {
  Fixture fixture;
  Page page;
  fixture.menu.UseButtonRow(true);
  fixture.menu.Open();
  const std::size_t first = OpenAbout(fixture);
  const bn::ui::MenuSource& lists = fixture.menu.TheMenu().Source();
  // The row of buttons says what select does only on a row that opens a text.
  EXPECT_EQ(lists.MenuVerb(BookMenu::kAbout), "");
  for (std::size_t press = 0; press < first; ++press) {
    EXPECT_EQ(fixture.Press(Action::kNext), Took::kChanged);
  }
  EXPECT_EQ(fixture.menu.ShownLabel(first), "ESP-IDF");
  EXPECT_EQ(lists.MenuVerb(BookMenu::kAbout), "License");
  EXPECT_EQ(fixture.Press(Action::kSelect), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "ESP-IDF");
  EXPECT_TRUE(lists.MenuProse(fixture.menu.TheMenu().List()));
  EXPECT_EQ(lists.MenuVerb(fixture.menu.TheMenu().List()), "");
  // The text has lines once the menu has drawn it: 36 characters to a line of
  // the page, 19 lines to a page.
  EXPECT_EQ(fixture.menu.ShownCount(), 0U);
  page.Draw(fixture.menu);
  const std::size_t lines = fixture.menu.ShownCount();
  EXPECT_GT(lines, 280U);
  EXPECT_EQ(fixture.menu.ShownLabel(0), "Apache License Version 2.0, January");
  EXPECT_EQ(fixture.menu.ShownLabel(1), "2004");
  EXPECT_EQ(fixture.menu.ShownLabel(2), "http://www.apache.org/licenses/");
  EXPECT_EQ(fixture.menu.ShownLabel(3), "");
  EXPECT_EQ(fixture.menu.Spots().parts.count, 0U);
  fixture.menu.LogShown();
  EXPECT_EQ(fixture.Lines().back(),
            "book: menu: the license of ESP-IDF, " + std::to_string(lines) + " lines, from line 1");
  // Both pairs of buttons turn its pages, and select does nothing.
  EXPECT_EQ(fixture.Press(Action::kNext), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownMark(), 19U);
  EXPECT_EQ(fixture.Press(Action::kNextChapter), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownMark(), 38U);
  EXPECT_EQ(fixture.Press(Action::kPrevious), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kSelect), Took::kNothing);
  fixture.menu.LogShown();
  EXPECT_EQ(fixture.Lines().back(),
            "book: menu: the license of ESP-IDF, " + std::to_string(lines) + " lines, from line 20");
  page.Draw(fixture.menu);
  EXPECT_EQ(fixture.menu.ShownCount(), lines);

  // Back returns to the row that opened the text.
  EXPECT_EQ(fixture.Press(Action::kBack), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "About");
  EXPECT_EQ(fixture.menu.ShownMark(), first);
  // The next project's text begins at its first line.
  EXPECT_EQ(fixture.Press(Action::kNext), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kSelect), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "FreeRTOS");
  EXPECT_EQ(fixture.menu.ShownCount(), 0U);
  page.Draw(fixture.menu);
  EXPECT_EQ(fixture.menu.ShownMark(), 0U);
  EXPECT_LT(fixture.menu.ShownCount(), 60U);
  EXPECT_TRUE(fixture.menu.ShownLabel(0).starts_with("FreeRTOS Kernel"));
  // In a wider margin the same text has more lines.
  const std::size_t narrow = fixture.menu.ShownCount();
  fixture.menu.Draw(page.drawer, page.panel, 100);
  EXPECT_GT(fixture.menu.ShownCount(), narrow);
  EXPECT_EQ(fixture.Press(Action::kMenu), Took::kClosed);
  EXPECT_TRUE(fixture.owner.calls.empty());
}

TEST(BookMenu, OpensALicenseTextAtATapOnItsRowAndTurnsItsPagesAtTapsOnItsFoot) {
  Fixture fixture;
  Page page;
  fixture.menu.Open();
  fixture.menu.NoteTouch();
  const std::size_t first = OpenAbout(fixture);
  page.Draw(fixture.menu);
  ASSERT_GT(fixture.menu.Spots().parts.count, first);
  const auto rowAt = [&fixture](std::size_t row) { return fixture.menu.Spots().parts.rows.at(row).top + 4; };
  EXPECT_EQ(fixture.menu.Take(TouchAt(200, rowAt(first))), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "ESP-IDF");
  page.Draw(fixture.menu);
  // A tap on the text does nothing. A tap at the right of the foot turns the page.
  EXPECT_EQ(fixture.menu.Take(TouchAt(200, 200)), Took::kNothing);
  EXPECT_EQ(fixture.menu.ShownMark(), 0U);
  EXPECT_EQ(fixture.menu.Take(TouchAt(390, Page::kHeight - 12)), Took::kChanged);
  EXPECT_GT(fixture.menu.ShownMark(), 10U);
  page.Draw(fixture.menu);
  EXPECT_EQ(fixture.menu.Take(TouchAt(10, Page::kHeight - 12)), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownMark(), 0U);
  // Back, in the title bar, returns to the row.
  page.Draw(fixture.menu);
  EXPECT_EQ(fixture.menu.Take(TouchAt(390, 12)), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "About");
  EXPECT_EQ(fixture.menu.ShownMark(), first);

  // The last page has projects that we learned from, whose rows open nothing.
  EXPECT_EQ(fixture.Press(Action::kPreviousChapter), Took::kChanged);
  page.Draw(fixture.menu);
  ASSERT_GT(fixture.menu.Spots().parts.count, 0U);
  const std::size_t marked = fixture.menu.ShownMark();
  EXPECT_EQ(fixture.menu.ShownText(marked).value, "");
  EXPECT_EQ(fixture.menu.Take(TouchAt(200, rowAt(0))), Took::kNothing);
  EXPECT_EQ(fixture.Press(Action::kSelect), Took::kNothing);
  EXPECT_EQ(fixture.menu.ShownTitle(), "About");
  EXPECT_EQ(fixture.menu.ShownMark(), marked);
}

TEST(BookMenu, HasALicenseTextForEachIncludedProjectAndForNoOtherRow) {
  Fixture fixture;
  Page page;
  fixture.menu.Open();
  const std::size_t first = OpenAbout(fixture);
  const bn::ui::MenuSource& lists = fixture.menu.TheMenu().Source();
  const auto credits = bn::reader::Acknowledgements();
  EXPECT_FALSE(lists.MenuProse(BookMenu::kAbout));
  EXPECT_FALSE(lists.MenuProse(DeviceMenu::kSettings));
  std::size_t opened = 0;
  for (std::size_t index = 0; index < fixture.menu.ShownCount(); ++index) {
    const bn::ui::MenuItem item = lists.MenuItemAt(BookMenu::kAbout, index);
    const bool included = index >= first && !credits[index - first].license.empty();
    ASSERT_EQ(item.kind, included ? bn::ui::MenuItem::Kind::kList : bn::ui::MenuItem::Kind::kText) << index;
    if (!included) {
      EXPECT_EQ(fixture.Press(Action::kSelect), Took::kNothing) << index;
    } else {
      EXPECT_EQ(item.list, BookMenu::kLicenses + (index - first));
      EXPECT_TRUE(lists.MenuProse(item.list));
      // Its text has a title and lines, the first of them with words.
      EXPECT_EQ(fixture.Press(Action::kSelect), Took::kChanged) << index;
      EXPECT_EQ(fixture.menu.ShownTitle(), credits[index - first].name);
      page.Draw(fixture.menu);
      EXPECT_GT(fixture.menu.ShownCount(), 5U) << credits[index - first].name;
      EXPECT_FALSE(fixture.menu.ShownLabel(0).empty()) << credits[index - first].name;
      EXPECT_EQ(fixture.Press(Action::kBack), Took::kChanged);
      ++opened;
    }
    ASSERT_EQ(fixture.menu.ShownMark(), index);
    static_cast<void>(fixture.Press(Action::kNext));
  }
  EXPECT_GT(opened, 15U);
  // No list just past the credits'.
  EXPECT_FALSE(lists.MenuProse(static_cast<std::uint16_t>(BookMenu::kLicenses + credits.size())));
}

TEST(BookMenu, OpensTheContentsWithTheMarkOnTheEntryOfThePageAndClosesWhenOneIsChosen) {
  Fixture fixture;
  fixture.owner.entries = {{.label = "Part One", .leads = false},
                           {.label = "Chapter 1", .depth = 1},
                           {.label = "Chapter 2", .depth = 1},
                           {.label = "Notes"}};
  fixture.owner.entry = 2;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Contents");
  EXPECT_EQ(fixture.menu.TheMenu().Mark(), 2U);
  // Opening the list reads no label: the mark comes from its owner.
  EXPECT_EQ(fixture.owner.labelsRead, 0U);
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"Part One", "Chapter 1", "Chapter 2", "Notes"}));
  EXPECT_EQ(fixture.menu.ShownText(0).indent, 0U);
  EXPECT_EQ(fixture.menu.ShownText(1).indent, 1U);
  // An entry that leads to no page leaves the menu on the list: two up from
  // the mark.
  EXPECT_EQ(fixture.Press(Action::kPrevious), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kPrevious), Took::kChanged);
  static_cast<void>(fixture.Press(Action::kSelect));
  EXPECT_TRUE(fixture.menu.IsOpen());
  EXPECT_EQ(fixture.menu.ShownTitle(), "Contents");
  // Any other closes it.
  EXPECT_EQ(fixture.Select(3), Took::kClosed);
  EXPECT_FALSE(fixture.menu.IsOpen());
  EXPECT_EQ(fixture.owner.calls, (std::vector<std::string>{"entry 0", "entry 3"}));
}

TEST(BookMenu, NamesTheKindOfCreditsAtTheTopOfEachPageOfAbout) {
  Fixture fixture;
  Page page;
  fixture.menu.Open();
  const std::vector<std::string> labels = fixture.Labels();
  const auto about = std::ranges::find(labels, "About");
  ASSERT_NE(about, labels.end());
  EXPECT_EQ(fixture.Select(static_cast<std::size_t>(about - labels.begin())), Took::kChanged);
  const bn::ui::Menu& menu = fixture.menu.TheMenu();
  std::set<std::string> repeated;
  std::string group;  // The heading of the last group that has begun.
  page.Draw(fixture.menu);
  const std::size_t pages = menu.ShownPage().pages;
  ASSERT_GT(pages, 2U);
  for (std::size_t number = 0; number < pages; ++number) {
    const bn::ui::Menu::Page shown = menu.ShownPage();
    ASSERT_EQ(shown.number, number);
    const bool begins = menu.Source().MenuItemAt(BookMenu::kAbout, shown.first).heading;
    ASSERT_EQ(shown.heading.has_value(), !begins && !group.empty()) << number;
    if (shown.heading) {
      EXPECT_EQ(menu.Source().MenuHeadingAt(BookMenu::kAbout, *shown.heading).text, group);
      repeated.insert(group);
    }
    for (std::size_t index = shown.first; index < shown.first + shown.count; ++index) {
      if (menu.Source().MenuItemAt(BookMenu::kAbout, index).heading) {
        group = menu.Source().MenuHeadingAt(BookMenu::kAbout, index).text;
      }
    }
    EXPECT_EQ(fixture.Press(Action::kNextChapter), Took::kChanged);
    page.Draw(fixture.menu);
  }
  EXPECT_TRUE(repeated.contains("Included in Biblionaut"));
  // The rows' names are bold, as a plain heading is, so the headings are white on
  // black. Statistics has plain names and plain headings.
  EXPECT_TRUE(menu.Source().MenuTextAt(BookMenu::kAbout, 0).labelBold);
  EXPECT_TRUE(menu.Source().MenuInvertsHeadings(BookMenu::kAbout));
  EXPECT_FALSE(menu.Source().MenuInvertsHeadings(BookMenu::kStatistics));
}

TEST(BookMenu, ClosesFromItsTopListAtBackAndFromAnyListAtMenu) {
  Fixture fixture;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(1), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kBack), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Menu");
  EXPECT_EQ(fixture.Press(Action::kBack), Took::kClosed);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(1), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kMenu), Took::kClosed);
  EXPECT_TRUE(fixture.owner.calls.empty());
}

TEST(BookMenu, DoesNothingWithASwipeAndLogsIt) {
  Fixture fixture;
  fixture.menu.Open();
  EXPECT_EQ(fixture.menu.Take(ScreenPress{
                .action = Action::kMenu, .touch = true, .swipe = bn::ui::Swipe::kDown, .across = 990, .down = 20}),
            Took::kNothing);
  EXPECT_TRUE(fixture.menu.IsOpen());
  EXPECT_EQ(fixture.Lines(), std::vector<std::string>{"book: a swipe down from 990/20 in the menu: nothing"});
}

TEST(BookMenu, TurnsNoPageOfAListAtTheSwipeThatOpenedIt) {
  Fixture fixture;
  Page page;
  fixture.owner.entries.resize(200, {.label = "Chapter"});
  fixture.menu.Open();
  ASSERT_EQ(fixture.Select(0), Took::kChanged);
  page.Draw(fixture.menu);
  const ScreenPress opened{
      .action = Action::kMenu, .touch = true, .swipe = bn::ui::Swipe::kUp, .across = 500, .down = 500};
  EXPECT_EQ(fixture.menu.Take(opened), Took::kNothing);
  EXPECT_EQ(fixture.menu.ShownMark(), 0U);
  // Another swipe does turn it.
  EXPECT_EQ(fixture.menu.Take({.touch = true, .swipe = bn::ui::Swipe::kUp, .across = 500, .down = 500}),
            Took::kChanged);
  EXPECT_GT(fixture.menu.ShownMark(), 0U);
}

TEST(BookMenu, LeavesAPageOfControlsAtASwipeFromTheLeftEdgeAndLogsIt) {
  Fixture fixture;
  Page page;
  ShowTextPage(fixture, page);
  const auto swipe = [](bn::ui::Swipe way) {
    return ScreenPress{.touch = true, .swipe = way, .across = 10, .down = 500};
  };
  EXPECT_EQ(fixture.menu.Take(swipe(bn::ui::Swipe::kUp)), Took::kNothing);
  EXPECT_TRUE(fixture.menu.TextOpen());
  EXPECT_EQ(fixture.menu.Take(swipe(bn::ui::Swipe::kRight)), Took::kChanged);
  EXPECT_FALSE(fixture.menu.TextOpen());
  EXPECT_TRUE(fixture.menu.IsOpen());
  EXPECT_TRUE(fixture.owner.calls.empty());
  EXPECT_EQ(fixture.Lines(), (std::vector<std::string>{"book: a swipe up from 10/500 in the menu: nothing",
                                                       "book: a swipe right from 10/500 in the menu: back"}));
}

TEST(BookMenu, LogsTheListItShows) {
  Fixture fixture;
  fixture.menu.Open();
  EXPECT_EQ(fixture.Press(Action::kNext), Took::kChanged);
  fixture.menu.LogShown();
  EXPECT_EQ(fixture.Lines(), std::vector<std::string>{"book: menu: Menu, 5 items, the mark on 2"});
}

TEST(BookMenu, ActsOnATapOnWhatItDrewOnceAFingerHasTouchedThePanel) {
  Fixture fixture;
  Page page;
  fixture.menu.Open();
  page.Draw(fixture.menu);
  // Without a touch, the title bar has no Back.
  EXPECT_FALSE(fixture.menu.Spots().parts.Has(bn::ui::PartSpots::Part::kBack));
  fixture.menu.NoteTouch();
  page.Draw(fixture.menu);
  EXPECT_TRUE(fixture.menu.Spots().parts.Has(bn::ui::PartSpots::Part::kBack));
  // The second row, Sleep screen. The second row of the list that it opens, which
  // has no second lines, is in the same place.
  const std::int32_t secondRow = fixture.menu.Spots().parts.rows[1].top + 4;
  EXPECT_EQ(fixture.menu.Take(TouchAt(200, secondRow)), Took::kChanged);
  EXPECT_EQ(fixture.menu.ShownTitle(), "Sleep screen");
  // The menu has not drawn that list yet, so a tap where its rows will be
  // lands on the list that the panel still shows, and does nothing.
  EXPECT_EQ(fixture.menu.Take(TouchAt(200, secondRow)), Took::kNothing);
  EXPECT_FALSE(fixture.device.Chosen());
  page.Draw(fixture.menu);
  EXPECT_EQ(fixture.menu.Take(TouchAt(200, secondRow)), Took::kChanged);
  EXPECT_EQ(fixture.Choices().sleepScreen, SleepScreen::kBand);
  // Back, at the right of the title bar, closes the menu from the top list.
  page.Draw(fixture.menu);
  EXPECT_EQ(fixture.menu.Take(TouchAt(390, 12)), Took::kClosed);
  const std::vector<std::string> lines = fixture.Lines();
  ASSERT_EQ(lines.size(), 5U);
  EXPECT_EQ(lines[0].substr(0, 16), "book: a touch at");
  EXPECT_EQ(lines[0].substr(lines[0].find(" in the menu")), " in the menu: item 2");
  EXPECT_EQ(lines[3], "book: sleep screen chosen: a band over the page");
  EXPECT_EQ(lines[4].substr(lines[4].find(" in the menu")), " in the menu: back");
}

TEST(BookMenu, ShowsItsMarkOnATouchScreenOnlyOnceAButtonIsPressed) {
  Fixture fixture;
  Page page;
  fixture.menu.Open();
  page.Draw(fixture.menu);
  EXPECT_EQ(WideLines(page), 3U);
  // Opened with a finger, the menu has no mark.
  fixture.menu.NoteTouch();
  fixture.menu.Open();
  page.Draw(fixture.menu);
  EXPECT_EQ(WideLines(page), 1U);
  // A press shows it, even one that does nothing else: the list is one page,
  // which Right has no page after.
  EXPECT_EQ(fixture.Press(Action::kNextChapter), Took::kChanged);
  page.Draw(fixture.menu);
  EXPECT_EQ(WideLines(page), 3U);
  EXPECT_EQ(fixture.Press(Action::kNextChapter), Took::kNothing);
  fixture.menu.NoteTouch();
  page.Draw(fixture.menu);
  EXPECT_EQ(WideLines(page), 1U);
}

TEST(BookMenu, KeepsTheMarkThatAPressShowedWhereATouchWaitedBehindIt) {
  Fixture fixture;
  Page page;
  fixture.menu.Open();
  page.Draw(fixture.menu);
  // The finger lands while the press before it still waits for the panel.
  fixture.menu.NoteTouch();
  EXPECT_EQ(fixture.Press(Action::kNext), Took::kChanged);
  EXPECT_EQ(fixture.menu.Take(TouchAt(20, 590)), Took::kNothing);
  page.Draw(fixture.menu);
  EXPECT_EQ(WideLines(page), 3U);
  EXPECT_TRUE(fixture.menu.Spots().parts.Has(bn::ui::PartSpots::Part::kBack));
}

TEST(BookMenu, TurnsAPageOfTheContentsWithoutVisitingEveryEntry) {
  Fixture fixture;
  Page page;
  fixture.owner.entries.resize(5000, {.label = "Chapter"});
  fixture.menu.Open();
  ASSERT_EQ(fixture.Select(0), Took::kChanged);
  ASSERT_EQ(fixture.menu.ShownTitle(), "Contents");
  page.Draw(fixture.menu);
  const std::size_t rows = fixture.menu.Spots().parts.count;
  ASSERT_GT(rows, 1U);
  for (std::size_t turn = 1; turn <= 3; ++turn) {
    fixture.owner.chosenReads = 0;
    EXPECT_EQ(fixture.Press(Action::kNextChapter), Took::kChanged);
    page.Draw(fixture.menu);
    EXPECT_EQ(fixture.menu.ShownMark(), turn * rows);
    EXPECT_EQ(fixture.menu.Spots().first, turn * rows);
    // What each row is and what it says, and a few questions about the list.
    EXPECT_LE(fixture.owner.chosenReads, (2 * rows) + 20);
  }
}

TEST(BookMenu, SaysWhichOfItsListsHaveOneLineToARow) {
  Fixture fixture;
  fixture.owner.entries.resize(3, {.label = "Chapter"});
  fixture.device.UseLight(&fixture.light);
  fixture.device.UseHaptics(&fixture.haptics);
  fixture.menu.Open();
  const bn::ui::MenuSource& lists = fixture.menu.TheMenu().Source();
  for (const std::uint16_t list :
       {std::uint16_t{BookMenu::kTop}, std::uint16_t{BookMenu::kContents}, std::uint16_t{BookMenu::kStatistics},
        std::uint16_t{BookMenu::kAbout}, std::uint16_t{BookMenu::kEnd}, std::uint16_t{DeviceMenu::kSettings},
        std::uint16_t{DeviceMenu::kSleepScreens}, std::uint16_t{DeviceMenu::kVibration}}) {
    bool single = true;
    for (std::size_t index = 0; index < lists.MenuCount(list); ++index) {
      const auto item = lists.MenuItemAt(list, index);
      single = single && !item.second && !item.heading && !item.bar && !item.figure;
    }
    EXPECT_EQ(lists.MenuSingleLine(list), single) << lists.MenuTitle(list);
  }
}

TEST(BookMenu, ShowsAFigureInEachRowOfItsStatisticsThatOpensNoList) {
  Fixture fixture;
  fixture.owner.today = {.timeUs = 600'000'000, .number = 9000};
  fixture.menu.Open();
  const bn::ui::MenuSource& lists = fixture.menu.TheMenu().Source();
  // Manage statistics; the goal and the last 30 days; and nothing.
  for (const auto& [list, openings] : std::vector<std::pair<std::uint16_t, std::size_t>>{
           {BookMenu::kStatistics, 1}, {BookMenu::kDaily, 2}, {BookMenu::kHistory, 0}}) {
    std::size_t opening = 0;
    for (std::size_t index = 0; index < lists.MenuCount(list); ++index) {
      const auto item = lists.MenuItemAt(list, index);
      const bool opens = item.kind == bn::ui::MenuItem::Kind::kList;
      EXPECT_EQ(item.figure, !opens) << lists.MenuTextAt(list, index).label;
      EXPECT_EQ(lists.MenuTextAt(list, index).opens, opens) << lists.MenuTextAt(list, index).label;
      opening += opens ? 1U : 0U;
    }
    EXPECT_EQ(opening, openings) << lists.MenuTitle(list);
  }
}

TEST(BookMenu, NamesTheBookThatHasEndedAndWhereItsSecondRowLeads) {
  Fixture fixture;
  EXPECT_FALSE(fixture.menu.AtEnd());
  fixture.menu.OpenEnd("THE LIFE AND STRANGE SURPRIZING ADVENTURES OF ROBINSON CRUSOE", true);
  ASSERT_TRUE(fixture.menu.IsOpen());
  EXPECT_TRUE(fixture.menu.AtEnd());
  EXPECT_EQ(fixture.menu.ShownTitle(), "End of THE LIFE AND STRANGE SURPRIZING ADVENTURES OF ROBINSON CRUSOE");
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"Books", "Back to the last page"}));
  EXPECT_EQ(fixture.menu.ShownMark(), 0U);
  fixture.menu.OpenEnd({}, false);
  EXPECT_EQ(fixture.menu.ShownTitle(), "End of the book");
  EXPECT_EQ(fixture.Labels(), (std::vector<std::string>{"Books", "Back to where you were"}));
  EXPECT_EQ(fixture.menu.TheMenu().Source().MenuVerb(BookMenu::kEnd), "Choose");
  fixture.menu.Close();
  EXPECT_FALSE(fixture.menu.AtEnd());
  fixture.menu.Open();
  EXPECT_FALSE(fixture.menu.AtEnd());
}

TEST(BookMenu, EndsALongTitleOfTheBookThatHasEndedWithAnEllipsisAfterAWholeCharacter) {
  constexpr std::size_t kMost = bn::ui::MenuDrawer::kMostLineBytes;
  Fixture fixture;
  const std::string longest(kMost, 'a');
  fixture.menu.OpenEnd(longest, true);
  EXPECT_EQ(fixture.menu.ShownTitle(), "End of " + longest);
  const std::string longer = longest + "b";
  fixture.menu.OpenEnd(longer, true);
  EXPECT_EQ(fixture.menu.ShownTitle(), "End of " + longest + "\xE2\x80\xA6");
  // A letter of two bytes, of which only the first would fit.
  const std::string split = std::string(kMost - 1, 'a') + "\xC3\xA9";
  fixture.menu.OpenEnd(split, true);
  EXPECT_EQ(fixture.menu.ShownTitle(), "End of " + std::string(kMost - 1, 'a') + "\xE2\x80\xA6");
  // The spaces before the cut go too.
  const std::string words = std::string(kMost - 2, 'a') + "  bcd";
  fixture.menu.OpenEnd(words, true);
  EXPECT_EQ(fixture.menu.ShownTitle(), "End of " + std::string(kMost - 2, 'a') + "\xE2\x80\xA6");
}

TEST(BookMenu, OpensTheLibraryOrReturnsToThePageFromTheEndOfTheBook) {
  Fixture fixture;
  fixture.menu.OpenEnd("Moby-Dick", true);
  EXPECT_EQ(fixture.Select(0), Took::kClosed);
  EXPECT_FALSE(fixture.menu.IsOpen());
  EXPECT_EQ(fixture.owner.calls, std::vector<std::string>{"library"});
  fixture.owner.calls.clear();
  fixture.menu.OpenEnd("Moby-Dick", true);
  EXPECT_EQ(fixture.Select(1), Took::kClosed);
  for (const Action back : {Action::kPrevious, Action::kPreviousChapter, Action::kBack}) {
    fixture.menu.OpenEnd("Moby-Dick", true);
    EXPECT_EQ(fixture.Press(Action::kNext), Took::kChanged);
    EXPECT_EQ(fixture.Press(back), Took::kClosed);
    EXPECT_FALSE(fixture.menu.IsOpen());
  }
  EXPECT_TRUE(fixture.owner.calls.empty());
  // The next page and the next chapter only move the mark.
  fixture.menu.OpenEnd("Moby-Dick", true);
  for (const std::size_t mark : {std::size_t{1}, std::size_t{0}, std::size_t{1}}) {
    EXPECT_EQ(fixture.Press(mark == 0 ? Action::kNext : Action::kNextChapter), Took::kChanged);
    EXPECT_EQ(fixture.menu.ShownMark(), mark);
  }
}

TEST(BookMenu, ActsOnATapAtTheEndOfTheBookByRowAndOnTheLeftAsThePageBefore) {
  Fixture fixture;
  Page page;
  fixture.menu.NoteTouch();
  const auto open = [&fixture, &page] {
    fixture.menu.OpenEnd("Moby-Dick", true);
    page.Draw(fixture.menu);
  };
  open();
  // A tap acts as the finger lands, and a swipe from the top edge is the page's.
  EXPECT_FALSE(fixture.menu.Gestures().list);
  EXPECT_FALSE(fixture.menu.Gestures().paged);
  EXPECT_TRUE(fixture.menu.Gestures().leftEdge);
  const auto rows = fixture.menu.Spots().parts.rows;
  EXPECT_EQ(fixture.menu.Take(TouchAt(390, 500)), Took::kNothing);
  EXPECT_EQ(fixture.menu.Take(TouchAt(200, 500)), Took::kNothing);
  EXPECT_EQ(fixture.menu.Take(TouchAt(10, 500)), Took::kClosed);
  EXPECT_TRUE(fixture.menu.Touched());
  open();
  // On a row, it is the row's, on the left too.
  EXPECT_EQ(fixture.menu.Take(TouchAt(10, rows[1].top + 4)), Took::kClosed);
  EXPECT_TRUE(fixture.owner.calls.empty());
  open();
  EXPECT_EQ(fixture.menu.Take(TouchAt(10, rows[0].top + 4)), Took::kClosed);
  EXPECT_EQ(fixture.owner.calls, std::vector<std::string>{"library"});
  open();
  EXPECT_EQ(fixture.menu.Take({.touch = true, .swipe = bn::ui::Swipe::kRight, .across = 10, .down = 500}),
            Took::kClosed);
  std::vector<std::string> took;
  for (const std::string& line : fixture.Lines()) {
    took.push_back(line.substr(line.find(" at the end of the book")));
  }
  EXPECT_EQ(took, (std::vector<std::string>{" at the end of the book: nothing", " at the end of the book: nothing",
                                            " at the end of the book: back", " at the end of the book: item 2",
                                            " at the end of the book: item 1", " at the end of the book: back"}));
}

TEST(BookMenu, SaysWhatEachButtonDoesOnADeviceWithARowOfThemBelowThePage) {
  Fixture fixture;
  Page page;
  fixture.owner.entries.resize(40, {.label = "Chapter"});
  fixture.menu.Open();
  page.Draw(fixture.menu);
  // The letters in the last line of the page: none without the row.
  const auto letters = [&page] {
    std::size_t found = 0;
    for (const bn::ui::GlyphPanel::Placed& placed : page.panel.Glyphs()) {
      found += placed.kind == bn::ui::GlyphPanel::Placed::Kind::kGlyph && placed.y > Page::kHeight - 34 ? 1U : 0U;
    }
    return found;
  };
  EXPECT_EQ(letters(), 0U);
  fixture.menu.UseButtonRow(true);
  page.Draw(fixture.menu);
  EXPECT_EQ(letters(), std::string_view("BackOpen").size());
  // A long list's pages turn with the other two buttons. The face has no mark
  // for the arrows, so each is its missing glyph.
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  ASSERT_EQ(fixture.menu.ShownTitle(), "Contents");
  page.Draw(fixture.menu);
  EXPECT_EQ(letters(), std::string_view("BackGo<PagePage>").size());
}

TEST(BookMenu, HasDoneForBackOnTheTextPageAlone) {
  Fixture fixture;
  Page page;
  fixture.device.UseLight(&fixture.light);
  fixture.menu.UseButtonRow(true);
  // The first letter of the strip at the page's foot.
  const auto first = [&page] {
    bn::ui::GlyphPanel::Placed found{.x = Page::kWidth};
    for (const bn::ui::GlyphPanel::Placed& placed : page.panel.Glyphs()) {
      if (placed.kind == bn::ui::GlyphPanel::Placed::Kind::kGlyph && placed.y > Page::kHeight - 34 &&
          placed.x < found.x) {
        found = placed;
      }
    }
    return found.picture;
  };
  fixture.menu.Open();
  page.Draw(fixture.menu);
  const std::uint32_t back = first();
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  page.Draw(fixture.menu);
  EXPECT_NE(first(), back);
  EXPECT_EQ(fixture.Press(Action::kBack), Took::kChanged);
  EXPECT_EQ(fixture.Select(2), Took::kChanged);
  ASSERT_TRUE(fixture.menu.LightOpen());
  page.Draw(fixture.menu);
  EXPECT_EQ(first(), back);
}

TEST(BookMenu, LeavesItsScreenToDrawAChangeThatAPressReturns) {
  Fixture fixture;
  Page page;
  fixture.menu.Open();
  page.Draw(fixture.menu);
  EXPECT_FALSE(fixture.menu.Dirty());
  EXPECT_FALSE(fixture.menu.RedrawDue());
  EXPECT_FALSE(fixture.menu.TakesEvents());

  // Take() returns the change, and the screen draws the menu after it, so
  // the menu does not report the change again.
  EXPECT_EQ(fixture.Press(Action::kNext), Took::kChanged);
  EXPECT_FALSE(fixture.menu.Dirty());
  EXPECT_FALSE(fixture.menu.RedrawDue());
}

TEST(BookMenu, OpensTheLightsPageWhereTheLightIsAndStepsItAtEachPress) {
  Fixture fixture;
  fixture.light.level = bn::core::LightAt(50);
  fixture.device.UseLight(&fixture.light);
  fixture.menu.UseButtonRow(true);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(2), Took::kChanged);
  ASSERT_TRUE(fixture.menu.LightOpen());
  EXPECT_EQ(fixture.menu.LightAt(), 50);
  fixture.menu.LogShown();
  // Previous, the upper button, raises the slider by 5.
  EXPECT_EQ(fixture.Press(Action::kPrevious), Took::kChanged);
  EXPECT_EQ(fixture.menu.LightAt(), 55);
  EXPECT_EQ(fixture.Choices().light, 55);
  EXPECT_EQ(fixture.light.level, bn::core::LightAt(55));
  EXPECT_EQ(fixture.Press(Action::kNext), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kNext), Took::kChanged);
  EXPECT_EQ(fixture.light.level, bn::core::LightAt(45));
  EXPECT_EQ(fixture.Choices().light, 45);
  // Select has no other slider to go to.
  EXPECT_EQ(fixture.Press(Action::kSelect), Took::kNothing);
  // Back returns to the list, which shows where the light is.
  EXPECT_EQ(fixture.Press(Action::kBack), Took::kChanged);
  EXPECT_FALSE(fixture.menu.LightOpen());
  ASSERT_TRUE(fixture.menu.IsOpen());
  EXPECT_EQ(fixture.Rows()[2], "Light / 45");
  EXPECT_EQ(fixture.Lines(),
            (std::vector<std::string>{"book: menu: Light, at 50", "book: light set to 55 by a button",
                                      "book: light set to 50 by a button", "book: light set to 45 by a button"}));
}

TEST(BookMenu, StepsTheLightFromWhereAKeyLeftIt) {
  Fixture fixture;
  Page page;
  fixture.light.level = bn::core::LightAt(50);
  fixture.device.UseLight(&fixture.light);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(2), Took::kChanged);
  page.Draw(fixture.menu);
  fixture.menu.PanelShowed();
  // The key switches the light off, and on again at another level, each before
  // the screen has asked the menu to follow it.
  static_cast<void>(fixture.light.Toggle());
  EXPECT_EQ(fixture.Press(Action::kNextChapter), Took::kChanged);
  EXPECT_EQ(fixture.light.level, bn::core::LightAt(5));
  fixture.light.level = bn::core::LightAt(80);
  fixture.menu.TakeEvent({.button = bn::core::Button::kRight, .kind = bn::core::InputEventKind::kPress});
  EXPECT_EQ(fixture.light.level, bn::core::LightAt(85));
  fixture.light.level = bn::core::LightAt(20);
  page.Draw(fixture.menu);
  EXPECT_EQ(fixture.menu.LightAt(), 20);
  EXPECT_FALSE(fixture.menu.Dirty());
}

TEST(BookMenu, IsDrawnAgainForTheLightOnlyWhereItSaysWhereTheLightIs) {
  Fixture fixture;
  Page page;
  fixture.light.level = bn::core::LightAt(50);
  fixture.device.UseLight(&fixture.light);
  const auto follows = [&fixture, &page] {
    page.Draw(fixture.menu);
    static_cast<void>(fixture.light.Toggle());
    fixture.menu.SyncLight();
    const bool dirty = fixture.menu.Dirty();
    // It stays due until the menu is drawn.
    fixture.menu.SyncLight();
    EXPECT_EQ(fixture.menu.Dirty(), dirty);
    return dirty;
  };
  fixture.menu.Open();
  EXPECT_TRUE(follows()) << "the top list";
  EXPECT_EQ(fixture.Select(0), Took::kChanged);
  EXPECT_FALSE(follows()) << "the Text page";
  EXPECT_EQ(fixture.Press(Action::kBack), Took::kChanged);
  EXPECT_EQ(fixture.Select(1), Took::kChanged);
  ASSERT_EQ(fixture.menu.ShownTitle(), "Sleep screen");
  EXPECT_FALSE(follows()) << "a list of options";
  EXPECT_EQ(fixture.Press(Action::kBack), Took::kChanged);
  EXPECT_EQ(fixture.Select(1), Took::kChanged);
  ASSERT_TRUE(fixture.menu.LightOpen());
  EXPECT_TRUE(follows()) << "the light's page";
}

TEST(BookMenu, KeepsTheLightThatAFingerLeftWhereItsLiftWasLost) {
  for (const bool waited : {false, true}) {
    Fixture fixture;
    Page page;
    fixture.light.level = bn::core::LightAt(50);
    fixture.device.UseLight(&fixture.light);
    fixture.menu.NoteTouch();
    fixture.menu.Open();
    EXPECT_EQ(fixture.Select(2), Took::kChanged);
    page.Draw(fixture.menu);
    fixture.menu.PanelShowed();
    const bn::ui::PartSpots::Row row = fixture.menu.PageSpots().rows[0];
    fixture.menu.TakeEvent({.kind = bn::core::InputEventKind::kTouch,
                            .across = Page::Across(row.to),
                            .down = Page::Down((row.top + row.bottom) / 2)});
    EXPECT_FALSE(fixture.Choices().light.has_value());
    // The next touch is on Back, as it comes or from the presses that waited.
    if (waited) {
      EXPECT_EQ(fixture.menu.Take(TouchAt(390, 12)), Took::kChanged);
    } else {
      fixture.menu.TakeEvent(
          {.kind = bn::core::InputEventKind::kTouch, .across = Page::Across(390), .down = Page::Down(12)});
    }
    EXPECT_FALSE(fixture.menu.LightOpen());
    EXPECT_EQ(fixture.Choices().light, 100);
  }
}

TEST(BookMenu, FollowsAFingerOnTheLightsSliderAndIsDueOnlyOnceTheFingerLifts) {
  Fixture fixture;
  Page page;
  fixture.light.level = bn::core::LightAt(50);
  fixture.device.UseLight(&fixture.light);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(2), Took::kChanged);
  page.Draw(fixture.menu);
  // The page takes events as they come only once the panel has shown it.
  EXPECT_FALSE(fixture.menu.TakesEvents());
  fixture.menu.PanelShowed();
  ASSERT_TRUE(fixture.menu.TakesEvents());
  const bn::ui::PartSpots::Row row = fixture.menu.PageSpots().rows[0];
  const std::uint16_t down = Page::Down((row.top + row.bottom) / 2);
  // A finger lands past the end of the track, and slides to before its start.
  fixture.menu.TakeEvent({.kind = bn::core::InputEventKind::kTouch, .across = Page::Across(row.to + 2), .down = down});
  EXPECT_EQ(fixture.menu.LightAt(), bn::core::kLightMost);
  EXPECT_EQ(fixture.light.level, bn::core::kLightWhole);
  EXPECT_FALSE(fixture.menu.RedrawDue());
  fixture.menu.TakeEvent(
      {.kind = bn::core::InputEventKind::kTouchMove, .across = Page::Across(row.from - 2), .down = down});
  EXPECT_EQ(fixture.menu.LightAt(), 0);
  EXPECT_EQ(fixture.light.level, 0);
  EXPECT_FALSE(fixture.menu.RedrawDue());
  EXPECT_FALSE(fixture.Choices().light.has_value());
  fixture.menu.TakeEvent(
      {.kind = bn::core::InputEventKind::kTouchLift, .across = Page::Across(row.from - 2), .down = down});
  EXPECT_TRUE(fixture.menu.RedrawDue());
  EXPECT_EQ(fixture.Choices().light, 0);
  EXPECT_EQ(fixture.Lines(), std::vector<std::string>{"book: light set to 0 by a finger"});
  // The page drawn again has Back, since a finger has touched the panel, and
  // a touch on it returns to the list.
  page.Draw(fixture.menu);
  EXPECT_FALSE(fixture.menu.RedrawDue());
  EXPECT_TRUE(fixture.menu.PageSpots().Has(bn::ui::PartSpots::Part::kBack));
  fixture.menu.TakeEvent(
      {.kind = bn::core::InputEventKind::kTouch, .across = Page::Across(390), .down = Page::Down(12)});
  EXPECT_FALSE(fixture.menu.LightOpen());
  EXPECT_TRUE(fixture.menu.RedrawDue());
}

TEST(BookMenu, TakesATouchThatWaitedForTheLightsPageAsATap) {
  Fixture fixture;
  Page page;
  fixture.light.level = bn::core::LightAt(50);
  fixture.device.UseLight(&fixture.light);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(2), Took::kChanged);
  page.Draw(fixture.menu);
  const bn::ui::PartSpots::Row row = fixture.menu.PageSpots().rows[0];
  // The finger has lifted since, so the tap sets the slider and lets it go.
  EXPECT_EQ(fixture.menu.Take(TouchAt(row.to + 2, (row.top + row.bottom) / 2)), Took::kChanged);
  EXPECT_EQ(fixture.menu.LightAt(), bn::core::kLightMost);
  EXPECT_EQ(fixture.Choices().light, 100);
  EXPECT_EQ(fixture.Lines(), std::vector<std::string>{"book: light set to 100 by a finger"});
}

TEST(BookMenu, TapsOnWarmthButtonsApplyAndSaveOnceEvenWhenQueued) {
  Fixture fixture;
  Page page;
  fixture.light.warm = true;
  fixture.device.UseLight(&fixture.light);
  fixture.menu.Open();
  ASSERT_EQ(fixture.Select(2), Took::kChanged);
  page.Draw(fixture.menu);
  const auto row = fixture.menu.PageSpots().rows[1];
  const int y = (row.top + row.bottom) / 2;
  EXPECT_EQ(fixture.menu.Take(TouchAt(32, y)), Took::kChanged);
  fixture.menu.PanelShowed();
  using enum bn::core::InputEventKind;
  fixture.menu.TakeEvent({.kind = kTouch, .across = Page::Across(368), .down = Page::Down(y)});
  EXPECT_TRUE(fixture.menu.RedrawDue());
  fixture.menu.TakeEvent({.kind = kTouchLift, .across = 0, .down = Page::Down(y)});
  EXPECT_EQ(fixture.light.warmths, (std::vector<std::uint8_t>{49, 50}));
  EXPECT_EQ(fixture.Choices().warmth, 50);
  EXPECT_TRUE(fixture.light.sets.empty());
}

TEST(BookMenu, HasAWarmthSliderUnderBrightnessOnlyWhereTheLightHasTwoColors) {
  Fixture fixture;
  fixture.light.level = bn::core::LightAt(50);
  fixture.device.UseLight(&fixture.light);
  fixture.menu.UseButtonRow(true);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(2), Took::kChanged);
  ASSERT_TRUE(fixture.menu.LightOpen());
  EXPECT_EQ(fixture.Rows(), std::vector<std::string>{"Brightness / 50"});
  EXPECT_EQ(fixture.Press(Action::kBack), Took::kChanged);
  fixture.light.warm = true;
  fixture.light.warmth = 30;
  EXPECT_EQ(fixture.Press(Action::kSelect), Took::kChanged);
  ASSERT_TRUE(fixture.menu.LightOpen());
  EXPECT_EQ(fixture.Rows(), (std::vector<std::string>{"Brightness / 50", "Warmth / 30"}));
  EXPECT_EQ(fixture.menu.WarmthAt(), 30);
  fixture.menu.LogShown();
  EXPECT_EQ(fixture.Lines(), std::vector<std::string>{"book: menu: Light, at 50, warmth 30"});
}

TEST(BookMenu, SetsTheLightsWarmthFromItsSliderAndLeavesTheBrightnessAsItIs) {
  Fixture fixture;
  fixture.light.level = bn::core::LightAt(50);
  fixture.light.warm = true;
  fixture.device.UseLight(&fixture.light);
  fixture.menu.UseButtonRow(true);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(2), Took::kChanged);
  ASSERT_TRUE(fixture.menu.LightOpen());
  // Next marks the Warmth slider, and the next chapter's button raises it by
  // 5.
  EXPECT_EQ(fixture.Press(Action::kNext), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kNextChapter), Took::kChanged);
  EXPECT_EQ(fixture.menu.WarmthAt(), 55);
  EXPECT_EQ(fixture.light.warmth, 55);
  EXPECT_EQ(fixture.Press(Action::kPreviousChapter), Took::kChanged);
  EXPECT_EQ(fixture.Press(Action::kPreviousChapter), Took::kChanged);
  EXPECT_EQ(fixture.light.warmths, (std::vector<std::uint8_t>{55, 50, 45}));
  EXPECT_TRUE(fixture.light.sets.empty());
  EXPECT_EQ(fixture.menu.LightAt(), 50);
  EXPECT_EQ(fixture.Choices().warmth, 45);
  EXPECT_EQ(fixture.Lines(),
            (std::vector<std::string>{"book: warmth set to 55 by a button", "book: warmth set to 50 by a button",
                                      "book: warmth set to 45 by a button"}));
}

TEST(BookMenu, FollowsAFingerOnTheWarmthSliderAndPassesTheWarmthOnceTheFingerLifts) {
  Fixture fixture;
  Page page;
  fixture.light.level = bn::core::LightAt(50);
  fixture.light.warm = true;
  fixture.device.UseLight(&fixture.light);
  fixture.menu.Open();
  EXPECT_EQ(fixture.Select(2), Took::kChanged);
  page.Draw(fixture.menu);
  fixture.menu.PanelShowed();
  ASSERT_TRUE(fixture.menu.TakesEvents());
  ASSERT_EQ(fixture.menu.ShownCount(), 2U);
  const bn::ui::PartSpots::Row row = fixture.menu.PageSpots().rows[1];
  const std::uint16_t down = Page::Down((row.top + row.bottom) / 2);
  // A finger lands before the start of the track.
  fixture.menu.TakeEvent(
      {.kind = bn::core::InputEventKind::kTouch, .across = Page::Across(row.from - 2), .down = down});
  EXPECT_EQ(fixture.menu.WarmthAt(), 0);
  EXPECT_EQ(fixture.light.warmth, 0);
  EXPECT_FALSE(fixture.Choices().warmth.has_value());
  fixture.menu.TakeEvent(
      {.kind = bn::core::InputEventKind::kTouchLift, .across = Page::Across(row.from - 2), .down = down});
  EXPECT_EQ(fixture.Choices().warmth, 0);
  EXPECT_EQ(fixture.Lines(), std::vector<std::string>{"book: warmth set to 0 by a finger"});
  EXPECT_TRUE(fixture.light.sets.empty());
}

TEST(BookMenu, FollowsTheWarmthSliderWhenAVolumeKeyMarksBrightnessDuringADrag) {
  Fixture fixture;
  Page page;
  fixture.light.level = bn::core::LightAt(50);
  fixture.light.warm = true;
  fixture.device.UseLight(&fixture.light);
  fixture.menu.Open();
  ASSERT_EQ(fixture.Select(2), Took::kChanged);
  page.Draw(fixture.menu);
  fixture.menu.PanelShowed();
  ASSERT_TRUE(fixture.menu.TakesEvents());
  const auto row = fixture.menu.PageSpots().rows[1];
  const auto down = Page::Down((row.top + row.bottom) / 2);
  fixture.menu.TakeEvent(
      {.kind = bn::core::InputEventKind::kTouch, .across = Page::Across(row.from - 2), .down = down});
  ASSERT_EQ(fixture.light.warmth, 0);
  fixture.menu.TakeEvent({.button = bn::core::Button::kDown, .kind = bn::core::InputEventKind::kPress});
  fixture.menu.TakeEvent(
      {.kind = bn::core::InputEventKind::kTouchMove, .across = Page::Across(row.to + 2), .down = down});
  fixture.menu.TakeEvent(
      {.kind = bn::core::InputEventKind::kTouchLift, .across = Page::Across(row.to + 2), .down = down});
  EXPECT_EQ(fixture.menu.WarmthAt(), 100);
  EXPECT_EQ(fixture.light.warmth, 100);
  EXPECT_EQ(fixture.Choices().warmth, 100);
  EXPECT_TRUE(fixture.light.sets.empty());
}

TEST(BookMenu, NamesTheKindsOfFaces) {
  EXPECT_STREQ(bn::reader::FaceKindName(FaceRole::kSerif), "serif");
  EXPECT_STREQ(bn::reader::FaceKindName(FaceRole::kSans), "sans");
}

}  // namespace
