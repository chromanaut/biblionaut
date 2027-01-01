#include "checks/power_check.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "display_fakes.h"
#include "hw/plane_panel.h"
#include "input_fakes.h"
#include "power_fakes.h"
#include "settings/version.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "trace_fakes.h"
#include "trials/pattern_viewer.h"

namespace {

using bn::checks::PowerCheck;
using bn::core::Button;
using bn::core::InputEventKind;
using bn::core::PowerMode;
using bn::core::StorageStatus;
using State = bn::checks::PowerCheck::State;

constexpr std::uint64_t kSecond = 1'000'000;
constexpr std::uint64_t kMinute = 60 * kSecond;

struct PowerFixture {
  PowerFixture() {
    EXPECT_EQ(storage.Start(), StorageStatus::kOk);
    clock.now = 5 * kSecond;  // The check begins some time after the device starts.
  }

  void Make(const PowerCheck::Settings& settings = {}, bn::core::StartCause cause = bn::core::StartCause::kPowerOn,
            std::string_view startDetail = {}) {
    check = std::make_unique<PowerCheck>(storage, clock, power, input, viewer, stream, cause, settings, startDetail);
  }

  // Advances the clock by `us` and runs a turn of the check.
  void TickAfter(std::uint64_t us) {
    clock.now += us;
    check->Tick();
  }

  // Starts the viewer on a working panel, and lets it show its first picture.
  void StartViewer() {
    display.present = true;
    viewer.Start();
    TickBoth(0);
  }

  // Advances the clock by `us`, finishes the panel's work, and then runs the
  // viewer and the check, in the same order as the application.
  void TickBoth(std::uint64_t us) {
    clock.now += us;
    for (int turn = 0; turn < 4; ++turn) {
      display.busy = false;
      viewer.Tick();
    }
    if (check) {
      check->Tick();
    }
  }

  // Returns the lines of a file on the card.
  std::vector<std::string> FileLines(const std::string& path) const {
    const FakeStorageBytes& bytes = storage.Contents(path);
    std::vector<std::string> lines;
    std::string line;
    for (const std::uint8_t byte : bytes) {
      if (byte == '\n') {
        lines.push_back(line);
        line.clear();
      } else {
        line.push_back(static_cast<char>(byte));
      }
    }
    EXPECT_TRUE(line.empty()) << "every line ends in a newline";
    return lines;
  }

  // Returns every line of text on the stream so far.
  std::vector<std::string> Said() const { return bn::test::TextLines(sink.received); }
  bool SaidLineWith(const std::string& part) const {
    for (const std::string& line : Said()) {
      if (line.find(part) != std::string::npos) {
        return true;
      }
    }
    return false;
  }

  using FakeStorageBytes = bn::test::FakeStorage::Bytes;

  bn::test::TraceFixture<64> trace;
  bn::test::FakeSink sink;
  bn::core::TraceStream stream{trace.tracer, sink};
  bn::test::FakeStorage storage;
  bn::test::FakeClock clock;
  bn::test::FakePower power;
  bn::test::FakeInput input;
  bn::test::FakeDisplay display;  // The panel is absent unless a test sets `present`.
  bn::hw::PlanePanel panel{display, clock};
  bn::reader::PatternViewer viewer{panel, clock};
  std::unique_ptr<PowerCheck> check;
};

std::string FirstLine(const std::string& build) {
  return "power check: version " + std::string(bn::reader::Version()) + ", build " + build +
         ", started by power on, a line every 60 s, off under 3400 mV";
}

bn::test::FakeStorage::Bytes BytesOf(const std::string& text) { return {text.begin(), text.end()}; }

TEST(PowerCheck, DoesNothingUntilItIsBegun) {
  PowerFixture fixture;
  fixture.Make();
  fixture.TickAfter(2 * kMinute);
  EXPECT_EQ(fixture.check->CurrentState(), State::kIdle);
  EXPECT_FALSE(fixture.check->Working());
  EXPECT_EQ(fixture.power.starts, 0);
  EXPECT_TRUE(fixture.Said().empty());
  EXPECT_EQ(fixture.storage.entries.count("/biblionaut-power"), 0U);
}

TEST(PowerCheck, CreatesAFileOfItsOwnAndSetsTheDeviceToTheGivenMode) {
  PowerFixture fixture;
  fixture.Make({.mode = PowerMode::kLightSleep});
  fixture.check->Begin();
  EXPECT_EQ(fixture.check->CurrentState(), State::kRunning);
  EXPECT_EQ(fixture.power.starts, 1);
  EXPECT_EQ(fixture.power.modesAsked, std::vector<PowerMode>{PowerMode::kLightSleep});
  EXPECT_EQ(fixture.check->FileNumber(), 1U);
  EXPECT_EQ(fixture.FileLines("/biblionaut-power/0001.log"), std::vector<std::string>{FirstLine("light")});
  EXPECT_EQ(fixture.Said(), std::vector<std::string>{FirstLine("light")});

  // A press of Power calls Begin() again during the run, which changes nothing.
  fixture.check->Begin();
  EXPECT_EQ(fixture.power.starts, 1);
  EXPECT_EQ(fixture.check->FileNumber(), 1U);
  EXPECT_EQ(fixture.FileLines("/biblionaut-power/0001.log").size(), 1U);
}

TEST(PowerCheck, WritesWhatTheHardwareReportsOfTheStartOnTheLineAfterTheFirst) {
  PowerFixture fixture;
  fixture.Make({.mode = PowerMode::kLightSleep}, bn::core::StartCause::kWatchdog,
               "chip reset 0x10: RTC watchdog, the core and the RTC; in light sleep");
  fixture.check->Begin();
  const std::vector<std::string> expected = {
      "power check: version " + std::string(bn::reader::Version()) +
          ", build light, started by a watchdog, a line every 60 s, off under 3400 mV",
      "power check: chip reset 0x10: RTC watchdog, the core and the RTC; in light sleep"};
  EXPECT_EQ(fixture.FileLines("/biblionaut-power/0001.log"), expected);
  EXPECT_EQ(fixture.Said(), expected);
}

TEST(PowerCheck, PicksTheFirstUnusedNumberHoweverManyFilesThereAre) {
  for (const int already : {1, 2, 3, 4, 7, 8, 37, 100}) {
    PowerFixture fixture;
    for (int number = 1; number <= already; ++number) {
      char name[40];
      std::snprintf(name, sizeof(name), "/biblionaut-power/%04d.log", number);
      fixture.storage.Put(name, BytesOf("an earlier run\n"));
    }
    fixture.Make();
    fixture.check->Begin();
    EXPECT_EQ(fixture.check->FileNumber(), static_cast<std::uint32_t>(already + 1)) << already;
    // Only the new file is open.
    EXPECT_EQ(fixture.storage.OpenCount(), 1) << already;
  }

  // The check uses a gap in the numbers, and changes no existing file.
  PowerFixture gap;
  for (const char* name : {"/biblionaut-power/0001.log", "/biblionaut-power/0002.log", "/biblionaut-power/0003.log",
                           "/biblionaut-power/0005.log"}) {
    gap.storage.Put(name, BytesOf("kept\n"));
  }
  gap.Make();
  gap.check->Begin();
  EXPECT_EQ(gap.check->FileNumber(), 4U);
  EXPECT_EQ(gap.storage.Contents("/biblionaut-power/0005.log"), BytesOf("kept\n"));
  EXPECT_EQ(gap.storage.Contents("/biblionaut-power/0003.log"), BytesOf("kept\n"));
}

TEST(PowerCheck, WritesALineAtEachIntervalWithWhatHasHappenedSinceTheLast) {
  PowerFixture fixture;
  fixture.power.external = false;
  fixture.Make({.mode = PowerMode::kLightSleep});
  fixture.check->Begin();

  // The loop has three turns, at most 31 ms apart, and a fourth when the line
  // is due. The device sleeps for 50 of the 60 seconds, in 1,900 sleeps. The
  // firmware reads the buttons 2,000 times, and one change does not settle.
  fixture.TickAfter(30'000);
  fixture.TickAfter(31'000);
  fixture.TickAfter(29'000);
  fixture.power.sleeping = {.asleepUs = 50 * kSecond, .sleeps = 1900};
  fixture.input.stats = {.readings = 2000, .unsettled = 1, .longestGapUs = 31'150};
  fixture.power.battery = {.ok = true, .calibrated = true, .millivolts = 3987, .least = 3981, .most = 3992};
  fixture.clock.now = 5 * kSecond + kMinute;
  fixture.check->Tick();
  std::vector<std::string> lines = fixture.FileLines("/biblionaut-power/0001.log");
  ASSERT_EQ(lines.size(), 2U);
  EXPECT_EQ(lines[1],
            "t=60 usb=0 mv=3987 lo=3981 hi=3992 asleep_ms=50000 awake_ms=10000 sleeps=1900 turns=4 "
            "turn_gap_us=59910000 reads=2000 read_gap_us=31150 unsettled=1 events=0 refreshes=0");
  EXPECT_EQ(fixture.check->Lines(), 1U);
  EXPECT_EQ(fixture.power.batteryReads, 1);
  // The prefix marks the check's line on the stream.
  EXPECT_EQ(fixture.Said().back(), "power: " + lines[1]);

  // The next line counts only what came after this one.
  fixture.TickAfter(30'000);
  fixture.power.sleeping = {.asleepUs = 107 * kSecond, .sleeps = 3800};
  fixture.input.stats = {.readings = 4100, .unsettled = 1, .longestGapUs = 30'400};
  fixture.clock.now = 5 * kSecond + (2 * kMinute);
  fixture.check->Tick();
  lines = fixture.FileLines("/biblionaut-power/0001.log");
  ASSERT_EQ(lines.size(), 3U);
  EXPECT_EQ(lines[2],
            "t=120 usb=0 mv=3987 lo=3981 hi=3992 asleep_ms=57000 awake_ms=3000 sleeps=1900 turns=2 "
            "turn_gap_us=59970000 reads=2100 read_gap_us=30400 unsettled=0 events=0 refreshes=0");

  // The next line is not due yet.
  fixture.TickAfter(59 * kSecond);
  EXPECT_EQ(fixture.FileLines("/biblionaut-power/0001.log").size(), 3U);
}

TEST(PowerCheck, RecordsWhenTheBatteryCouldNotBeReadOrWasReadWithoutCalibration) {
  PowerFixture fixture;
  fixture.Make();
  fixture.check->Begin();
  fixture.power.battery = {};
  fixture.TickAfter(kMinute);
  EXPECT_TRUE(fixture.FileLines("/biblionaut-power/0001.log").back().ends_with(" refreshes=0 unread"));
  EXPECT_NE(fixture.FileLines("/biblionaut-power/0001.log").back().find(" mv=0 lo=0 hi=0 "), std::string::npos);
  fixture.power.battery = {.ok = true, .calibrated = false, .millivolts = 4100, .least = 4090, .most = 4110};
  fixture.TickAfter(kMinute);
  EXPECT_TRUE(fixture.FileLines("/biblionaut-power/0001.log").back().ends_with(" refreshes=0 uncalibrated"));
}

TEST(PowerCheck, WritesWhatTheGaugeMeasuredOnALineOfItsOwnAfterEachIntervalLine) {
  PowerFixture fixture;
  fixture.power.external = false;
  fixture.power.current = {
      .ok = true, .milliamps = -40, .remainingMah = 1200, .fullMah = 1500, .percent = 80, .countedOutMah = 300};
  fixture.Make();
  fixture.check->Begin();

  // The loop has four turns a second, and the check reads the gauge once a
  // second. The first 30 readings are 40 mA from the battery and the last 30
  // are 45 mA. The gauge counts one milliamp hour between them.
  for (int turn = 1; turn <= 240; ++turn) {
    if (turn == 121) {
      fixture.power.current = {
          .ok = true, .milliamps = -45, .remainingMah = 1199, .fullMah = 1500, .percent = 80, .countedOutMah = 301};
    }
    fixture.TickAfter(250'000);
  }
  EXPECT_EQ(fixture.power.currentReads, 60);
  std::vector<std::string> lines = fixture.FileLines("/biblionaut-power/0001.log");
  ASSERT_EQ(lines.size(), 3U);
  EXPECT_TRUE(lines[1].starts_with("t=60 usb=0 mv=4000 "));
  // The mean is 42.5 mA, and the check rounds a half away from zero. The
  // charges and the percentage are from the last reading. The level needs a
  // model of the battery, which this device lacks.
  EXPECT_EQ(lines[2],
            "t=60 gauge ma=-43 lo=-45 hi=-40 readings=60 mah=1199 full_mah=1500 percent=80 counted_mah=301 level=-");
  EXPECT_EQ(fixture.Said().back(), "power: " + lines[2]);

  // The next line counts only what came after this one. The current is positive
  // while the battery charges.
  fixture.power.current = {
      .ok = true, .milliamps = 250, .remainingMah = 1210, .fullMah = 1490, .percent = 82, .countedOutMah = 290};
  fixture.TickAfter(kMinute / 2);
  fixture.TickAfter(kMinute / 2);
  lines = fixture.FileLines("/biblionaut-power/0001.log");
  ASSERT_EQ(lines.size(), 5U);
  EXPECT_EQ(lines[4],
            "t=120 gauge ma=250 lo=250 hi=250 readings=2 mah=1210 full_mah=1490 percent=82 counted_mah=290 level=-");

  // The line records that the gauge stopped answering.
  fixture.power.current = {};
  fixture.TickAfter(kMinute);
  lines = fixture.FileLines("/biblionaut-power/0001.log");
  ASSERT_EQ(lines.size(), 7U);
  EXPECT_EQ(lines[6], "t=180 gauge unread");
}

TEST(PowerCheck, WritesTheLevelTheApplicationWorksOutAndWhenTheChargerReportsTheChargeDone) {
  // A battery of 1,000 mAh. Its voltage falls by 10 mV for each tenth of its
  // charge, from 4,100 mV when full to 4,000 mV when empty.
  constexpr bn::core::BatteryModel kBattery = {
      .capacityMah = 1000,
      .millivoltsAtTenths = {4000, 4010, 4020, 4030, 4040, 4050, 4060, 4070, 4080, 4090, 4100},
  };
  PowerFixture fixture;
  fixture.power.model = &kBattery;
  fixture.power.external = true;
  fixture.power.battery.millivolts = 4150;
  fixture.power.current = {
      .ok = true, .milliamps = 900, .remainingMah = 1000, .fullMah = 3000, .percent = 33, .countedOutMah = 200};
  fixture.Make();
  fixture.check->Begin();
  fixture.TickAfter(kMinute);
  // The battery is charging and has not been full yet, so there is no level.
  EXPECT_TRUE(fixture.FileLines("/biblionaut-power/0001.log").back().ends_with(" counted_mah=200 level=-"));

  // The battery is full. The gauge has counted more charge in than out, so its
  // count is negative.
  fixture.power.chargeDone = true;
  fixture.power.current.countedOutMah = -20;
  fixture.TickAfter(kSecond);
  EXPECT_EQ(fixture.FileLines("/biblionaut-power/0001.log").back(), "t=61 the charger reports the charge done");
  fixture.TickAfter(kMinute - kSecond);
  EXPECT_TRUE(fixture.FileLines("/biblionaut-power/0001.log").back().ends_with(" counted_mah=-20 level=100"));

  // On the battery, the level falls with the charge that the gauge counts out.
  fixture.power.chargeDone = false;
  fixture.power.external = false;
  fixture.power.battery.millivolts = 4080;
  fixture.power.current.countedOutMah = 230;
  fixture.TickAfter(kMinute);
  const std::vector<std::string> lines = fixture.FileLines("/biblionaut-power/0001.log");
  EXPECT_TRUE(lines.back().ends_with(" counted_mah=230 level=75")) << lines.back();
  EXPECT_EQ(std::count(lines.begin(), lines.end(), "t=61 the charger reports the charge done"), 1);
}

TEST(PowerCheck, WritesTheLevelFromTheVoltageOnADeviceWithoutAGauge) {
  constexpr bn::core::BatteryModel kBattery = {
      .capacityMah = 1000,
      .millivoltsAtTenths = {4000, 4010, 4020, 4030, 4040, 4050, 4060, 4070, 4080, 4090, 4100},
  };
  PowerFixture fixture;
  fixture.power.model = &kBattery;
  fixture.power.external = false;
  fixture.power.battery.millivolts = 4070;
  fixture.Make();
  fixture.check->Begin();
  fixture.TickAfter(kMinute);
  std::vector<std::string> lines = fixture.FileLines("/biblionaut-power/0001.log");
  ASSERT_EQ(lines.size(), 3U);
  EXPECT_TRUE(lines[1].starts_with("t=60 usb=0 mv=4070 "));
  EXPECT_EQ(lines[2], "t=60 battery level=70");
  EXPECT_EQ(fixture.Said().back(), "power: " + lines[2]);

  // The level stays the same if the check cannot read the voltage.
  fixture.power.battery = {};
  fixture.TickAfter(kMinute);
  EXPECT_EQ(fixture.FileLines("/biblionaut-power/0001.log").back(), "t=120 battery level=70");

  // There is no level on USB power.
  fixture.power.battery = {.ok = true, .calibrated = true, .millivolts = 4095, .least = 4095, .most = 4095};
  fixture.power.external = true;
  fixture.TickAfter(kMinute);
  EXPECT_EQ(fixture.FileLines("/biblionaut-power/0001.log").back(), "t=180 battery level=-");
}

TEST(PowerCheck, WritesThePercentageOfAGaugeThatKnowsItsBattery) {
  constexpr bn::core::BatteryModel kBattery = {
      .capacityMah = 1000,
      .millivoltsAtTenths = {4000, 4010, 4020, 4030, 4040, 4050, 4060, 4070, 4080, 4090, 4100},
  };
  PowerFixture fixture;
  fixture.power.model = &kBattery;
  fixture.power.external = false;
  fixture.power.gaugePercent = 41;
  fixture.Make();
  fixture.check->Begin();
  fixture.TickAfter(kMinute);
  EXPECT_EQ(fixture.FileLines("/biblionaut-power/0001.log").back(), "t=60 battery percent=41 level=41");
}

TEST(PowerCheck, WritesNoGaugeLineOnADeviceWithoutAGauge) {
  PowerFixture fixture;
  fixture.Make();
  fixture.check->Begin();
  fixture.TickAfter(kSecond);
  fixture.TickAfter(kMinute);
  const std::vector<std::string> lines = fixture.FileLines("/biblionaut-power/0001.log");
  ASSERT_EQ(lines.size(), 2U);
  EXPECT_TRUE(lines[1].starts_with("t=61 usb=1 "));
  EXPECT_GT(fixture.power.currentReads, 0);
}

TEST(PowerCheck, SyncsEveryLineAsItWritesItSoThatAPowerLossLosesNone) {
  PowerFixture fixture;
  fixture.Make();
  fixture.check->Begin();
  fixture.TickAfter(kMinute);
  fixture.TickAfter(kMinute);
  // The power fails while the file is open. The file still has every line.
  fixture.storage.PowerOff();
  EXPECT_EQ(fixture.FileLines("/biblionaut-power/0001.log").size(), 3U);
}

TEST(PowerCheck, RecordsEachButtonEventAtTheNextTurnWithHowLongTheLoopTookToReceiveIt) {
  PowerFixture fixture;
  fixture.Make();
  fixture.check->Begin();
  fixture.TickAfter(8 * kSecond);
  // The firmware first read the press 5.2 ms ago, and the release 1 ms ago.
  fixture.check->OnInput(
      {.timeUs = fixture.clock.now - 5'200, .button = Button::kBack, .kind = InputEventKind::kPress});
  fixture.clock.now += 100;
  fixture.check->OnInput(
      {.timeUs = fixture.clock.now - 1'000, .button = Button::kBack, .kind = InputEventKind::kRelease});
  // OnInput() writes nothing to the card, because the application responds to
  // the press first.
  EXPECT_EQ(fixture.FileLines("/biblionaut-power/0001.log").size(), 1U);
  fixture.TickAfter(300);
  std::vector<std::string> lines = fixture.FileLines("/biblionaut-power/0001.log");
  ASSERT_EQ(lines.size(), 3U);
  EXPECT_EQ(lines[1], "t=8 press back, received by the loop 5200 us after the reading that first showed it");
  EXPECT_EQ(lines[2], "t=8 release back, received by the loop 1000 us after the reading that first showed it");

  fixture.check->OnInput({.timeUs = fixture.clock.now, .button = Button::kPower, .kind = InputEventKind::kHold});
  fixture.TickAfter(10'000);
  EXPECT_EQ(fixture.FileLines("/biblionaut-power/0001.log").back(),
            "t=8 hold power, received by the loop 0 us after the reading that first showed it");

  // The interval line has the number of events.
  fixture.clock.now = 5 * kSecond + kMinute;
  fixture.check->Tick();
  EXPECT_NE(fixture.FileLines("/biblionaut-power/0001.log").back().find(" events=3 "), std::string::npos);
}

TEST(PowerCheck, RecordsEachRefreshAndHowLongItTook) {
  PowerFixture fixture;
  fixture.display.present = true;
  fixture.viewer.Start();
  fixture.viewer.Tick();  // Shows the first picture, and starts its refresh.
  fixture.Make();
  fixture.check->Begin();
  fixture.TickAfter(100'000);
  EXPECT_EQ(fixture.FileLines("/biblionaut-power/0001.log").size(), 1U);

  // The panel finishes 1.5 s after the viewer requested the refresh.
  fixture.clock.now += 1'400'000;
  fixture.display.busy = false;
  fixture.viewer.Tick();
  ASSERT_EQ(fixture.viewer.Refreshes(), 1U);
  EXPECT_EQ(fixture.viewer.LastRefreshUs(), 1'500'000U);
  fixture.check->Tick();
  EXPECT_EQ(fixture.FileLines("/biblionaut-power/0001.log").back(), "t=1 refresh 1 took 1500000 us");

  fixture.clock.now = 5 * kSecond + kMinute;
  fixture.check->Tick();
  EXPECT_TRUE(fixture.FileLines("/biblionaut-power/0001.log").back().ends_with(" events=0 refreshes=1"));
}

TEST(PowerCheck, TurnsPagesInEveryOtherPhaseAndRecordsWhereEachPhaseBegins) {
  PowerFixture fixture;
  fixture.StartViewer();
  fixture.Make({.turnEveryUs = 10 * kSecond, .phaseUs = kMinute});
  fixture.check->Begin();
  for (int second = 0; second < 185; ++second) {
    fixture.TickBoth(kSecond);
  }

  const std::vector<std::string> lines = fixture.FileLines("/biblionaut-power/0001.log");
  ASSERT_GE(lines.size(), 2U);
  EXPECT_EQ(lines[1], "power check: alternately 60 s with no page turns and 60 s with a page turned every 10 s");
  // The record has the start of each phase and the refreshes between them. The
  // first and third minutes have none, the second has one every 10 s, and the
  // fourth has just begun with one.
  std::vector<std::string> phases;
  std::vector<std::string> refreshes;
  std::vector<std::string> intervals;
  for (const std::string& line : lines) {
    if (line.find(" the check turns ") != std::string::npos) {
      phases.push_back(line);
    } else if (line.find(" refresh ") != std::string::npos) {
      refreshes.push_back(line);
    } else if (line.find(" usb=") != std::string::npos) {
      intervals.push_back(line);
    }
  }
  EXPECT_EQ(phases, (std::vector<std::string>{"t=60 the check turns a page every 10 s from now",
                                              "t=120 the check turns no pages from now",
                                              "t=180 the check turns a page every 10 s from now"}));
  ASSERT_EQ(refreshes.size(), 7U);
  for (std::size_t i = 0; i < 6; ++i) {
    EXPECT_TRUE(
        refreshes[i].starts_with("t=" + std::to_string(61 + (10 * i)) + " refresh " + std::to_string(i + 2) + " took "))
        << refreshes[i];
  }
  EXPECT_TRUE(refreshes[6].starts_with("t=181 refresh 8 took ")) << refreshes[6];
  ASSERT_EQ(intervals.size(), 3U);
  EXPECT_TRUE(intervals[0].ends_with(" refreshes=0")) << intervals[0];
  EXPECT_TRUE(intervals[1].ends_with(" refreshes=6")) << intervals[1];
  EXPECT_TRUE(intervals[2].ends_with(" refreshes=0")) << intervals[2];
  EXPECT_EQ(fixture.viewer.Picture(), 4);  // The seventh picture after the first.
}

TEST(PowerCheck, TurnsNoPagesWithoutThemInItsSettings) {
  PowerFixture fixture;
  fixture.StartViewer();
  fixture.Make();
  fixture.check->Begin();
  for (int second = 0; second < 35 * 60; second += 5) {
    fixture.TickBoth(5 * kSecond);
  }
  EXPECT_EQ(fixture.viewer.Refreshes(), 1U);
  for (const std::string& line : fixture.FileLines("/biblionaut-power/0001.log")) {
    EXPECT_EQ(line.find("page"), std::string::npos) << line;
  }
}

// Replaces hw::KeepProcessorBusy(), and records the check's calls.
struct FakeLoad {
  static inline bool works = true;
  static inline bool busy = false;
  static inline int calls = 0;
  static bool Keep(bool wanted) noexcept {
    ++calls;
    busy = wanted && works;
    return works;
  }
  static void Reset() {
    works = true;
    busy = false;
    calls = 0;
  }
};

// The lines in the record that report a change of load, and the times of the
// interval lines that the check wrote while the processor was busy.
struct Loads {
  explicit Loads(const std::vector<std::string>& lines) {
    bool busy = false;
    for (const std::string& line : lines) {
      if (line.find(" from now") != std::string::npos) {
        changes.push_back(line);
        busy = line.find("keeps the processor busy") != std::string::npos;
      } else if (busy && line.find(" usb=") != std::string::npos) {
        busyLines.push_back(line.substr(0, line.find(' ')));
      }
    }
  }
  std::vector<std::string> changes;
  std::vector<std::string> busyLines;
};

TEST(PowerCheck, KeepsTheProcessorBusyForMostLinesOnTheBatteryAndIdleForAFew) {
  FakeLoad::Reset();
  PowerFixture fixture;
  fixture.power.external = false;
  fixture.Make({.keepBusy = &FakeLoad::Keep, .idleLines = 2, .busyLines = 3});
  fixture.check->Begin();
  EXPECT_EQ(fixture.FileLines("/biblionaut-power/0001.log").back(),
            "power check: on the battery, in turn 2 lines with the processor idle and 3 with it kept busy");
  for (int line = 1; line <= 11; ++line) {
    fixture.TickAfter(kMinute);
    EXPECT_EQ(FakeLoad::busy, line % 5 >= 2) << line;
  }
  // The load changes just after a line, and the check calls `keepBusy` only to
  // change the load.
  const Loads loads(fixture.FileLines("/biblionaut-power/0001.log"));
  EXPECT_EQ(loads.changes, (std::vector<std::string>{"t=120 the check keeps the processor busy from now",
                                                     "t=300 the check leaves the processor idle from now",
                                                     "t=420 the check keeps the processor busy from now",
                                                     "t=600 the check leaves the processor idle from now"}));
  EXPECT_EQ(loads.busyLines, (std::vector<std::string>{"t=180", "t=240", "t=300", "t=480", "t=540", "t=600"}));
  EXPECT_EQ(FakeLoad::calls, 4);
}

TEST(PowerCheck, LeavesTheProcessorIdleUnlessTheBatteryPowersTheDevice) {
  FakeLoad::Reset();
  PowerFixture fixture;  // The device is on USB power.
  fixture.Make({.keepBusy = &FakeLoad::Keep, .idleLines = 1, .busyLines = 4});
  fixture.check->Begin();
  for (int line = 0; line < 6; ++line) {
    fixture.TickAfter(kMinute);
  }
  EXPECT_EQ(FakeLoad::calls, 0);

  // After the device is unplugged, the check begins with its idle line. After
  // the device is plugged in again, the next line ends the busy phase.
  fixture.power.external = false;
  fixture.TickAfter(kMinute);
  EXPECT_TRUE(FakeLoad::busy);
  fixture.TickAfter(kMinute);
  EXPECT_TRUE(FakeLoad::busy);
  fixture.power.external = true;
  fixture.TickAfter(kMinute);
  EXPECT_FALSE(FakeLoad::busy);

  // This device cannot detect USB power. On USB power, its battery has no
  // current when full, and a positive current while it charges.
  FakeLoad::Reset();
  PowerFixture unseen;
  unseen.power.external = false;
  unseen.power.current = {.ok = true, .milliamps = 0, .remainingMah = 600, .fullMah = 600, .percent = 100};
  unseen.Make({.keepBusy = &FakeLoad::Keep, .idleLines = 1, .busyLines = 4});
  unseen.check->Begin();
  unseen.TickAfter(kMinute);
  unseen.power.current.milliamps = 200;
  unseen.TickAfter(kMinute);
  EXPECT_EQ(FakeLoad::calls, 0);
  unseen.power.current.milliamps = -21;
  unseen.TickAfter(kMinute);
  EXPECT_TRUE(FakeLoad::busy);
  unseen.power.current.milliamps = 0;
  unseen.TickAfter(kMinute);
  EXPECT_FALSE(FakeLoad::busy);
}

TEST(PowerCheck, EndsTheBusyPhasesAtTheFirstLowLineAndDoesNotCountALineOfABusyProcessor) {
  FakeLoad::Reset();
  PowerFixture fixture;
  fixture.power.external = false;
  fixture.Make({.keepBusy = &FakeLoad::Keep, .idleLines = 1, .busyLines = 4});
  fixture.check->Begin();
  fixture.TickAfter(kMinute);
  ASSERT_TRUE(FakeLoad::busy);
  // The load lowers the voltage below the stop voltage.
  fixture.power.battery.millivolts = 3395;
  fixture.TickAfter(kMinute);
  EXPECT_FALSE(FakeLoad::busy);
  EXPECT_EQ(fixture.FileLines("/biblionaut-power/0001.log").back(),
            "t=120 the check leaves the processor idle from now");
  // The voltage recovers without the load, and the processor stays idle for the
  // rest of the run.
  fixture.power.battery.millivolts = 3405;
  for (int line = 0; line < 10; ++line) {
    fixture.TickAfter(kMinute);
  }
  EXPECT_FALSE(FakeLoad::busy);
  fixture.power.battery.millivolts = 3399;
  fixture.TickAfter(kMinute);
  fixture.TickAfter(kMinute);
  EXPECT_EQ(fixture.power.switchedOff, 0);
  fixture.TickAfter(kMinute);
  EXPECT_EQ(fixture.power.switchedOff, 1);
  EXPECT_FALSE(FakeLoad::busy);
  EXPECT_EQ(FakeLoad::calls, 2);

  // A low line with the processor idle counts, and also ends the busy phases.
  FakeLoad::Reset();
  PowerFixture idle;
  idle.power.external = false;
  idle.power.battery.millivolts = 3399;
  idle.Make({.keepBusy = &FakeLoad::Keep, .idleLines = 1, .busyLines = 4});
  idle.check->Begin();
  for (int line = 0; line < PowerCheck::kStopAfterLines; ++line) {
    idle.TickAfter(kMinute);
  }
  EXPECT_EQ(idle.power.switchedOff, 1);
  EXPECT_EQ(FakeLoad::calls, 0);
}

TEST(PowerCheck, RecordsThatItCannotKeepTheProcessorBusyAndDoesNotTryAgain) {
  FakeLoad::Reset();
  FakeLoad::works = false;
  PowerFixture fixture;
  fixture.power.external = false;
  fixture.Make({.keepBusy = &FakeLoad::Keep, .idleLines = 1, .busyLines = 1});
  fixture.check->Begin();
  fixture.TickAfter(kMinute);
  EXPECT_EQ(fixture.FileLines("/biblionaut-power/0001.log").back(),
            "t=60 the check cannot keep the processor busy, so it leaves it idle");
  for (int line = 0; line < 5; ++line) {
    fixture.TickAfter(kMinute);
  }
  EXPECT_EQ(FakeLoad::calls, 1);
  EXPECT_TRUE(Loads(fixture.FileLines("/biblionaut-power/0001.log")).changes.empty());
}

TEST(PowerCheck, NeverKeepsTheProcessorBusyWithNoBusyLines) {
  FakeLoad::Reset();
  PowerFixture fixture;
  fixture.power.external = false;
  fixture.Make({.keepBusy = &FakeLoad::Keep, .busyLines = 0});
  fixture.check->Begin();
  for (int line = 0; line < 40; ++line) {
    fixture.TickAfter(kMinute);
  }
  EXPECT_EQ(FakeLoad::calls, 0);
  for (const std::string& line : fixture.FileLines("/biblionaut-power/0001.log")) {
    EXPECT_EQ(line.find("processor"), std::string::npos) << line;
  }
}

TEST(PowerCheck, HonorsThePortsBatteryRequirementEvenWithAReadableKey) {
  for (const bool external : {false, true}) {
    PowerFixture fixture;
    fixture.power.external = external;
    fixture.power.canSleep = true;
    fixture.power.requireBatteryForFallback = true;
    fixture.power.battery.millivolts = 3100;
    fixture.Make();
    fixture.check->Begin();
    for (int line = 0; line < PowerCheck::kStopAfterLines; ++line) {
      fixture.TickAfter(kMinute);
    }
    EXPECT_EQ(fixture.power.switchedOff, 1);
    EXPECT_EQ(fixture.power.sleeps, external ? 0 : 1);
  }
}

TEST(PowerCheck, AllowsSleepOnUsbWhenThePortAllowsItEvenWithAWakeOnlyKey) {
  PowerFixture fixture;
  fixture.power.external = true;
  fixture.power.canSleep = true;
  fixture.power.controls.key = bn::core::PowerKey::kWakeOnly;
  fixture.power.battery.millivolts = 3100;
  fixture.Make();
  fixture.check->Begin();
  for (int line = 0; line < PowerCheck::kStopAfterLines; ++line) {
    fixture.TickAfter(kMinute);
  }
  EXPECT_EQ(fixture.power.switchedOff, 1);
  EXPECT_EQ(fixture.power.sleeps, 1);
}

TEST(PowerCheck, SleepsIfSwitchingOffReturnsWithOrWithoutAPanel) {
  for (const bool panel : {false, true}) {
    PowerFixture fixture;
    fixture.power.external = false;
    fixture.power.canSleep = true;
    fixture.power.battery.millivolts = 3399;
    if (panel) {
      fixture.StartViewer();
    }
    fixture.Make();
    fixture.check->Begin();
    for (int line = 0; line < PowerCheck::kStopAfterLines; ++line) {
      fixture.TickBoth(kMinute);
    }
    if (panel) {
      EXPECT_EQ(fixture.power.sleeps, 0);
      fixture.TickBoth(100'000);
      fixture.TickBoth(100'000);
    }
    fixture.TickAfter(kMinute);
    EXPECT_EQ(fixture.storage.OpenCount(), 0);
    EXPECT_EQ(fixture.power.switchedOff, 1);
    EXPECT_EQ(fixture.power.sleeps, 1);
  }
}

TEST(PowerCheck, WaitsForABusyPanelBeforeFallingBackToSleep) {
  PowerFixture fixture;
  fixture.power.external = false;
  fixture.power.canSleep = true;
  fixture.power.battery.millivolts = 3399;
  fixture.StartViewer();
  fixture.Make();
  fixture.check->Begin();
  for (int line = 0; line < PowerCheck::kStopAfterLines; ++line) {
    fixture.TickBoth(kMinute);
  }
  fixture.TickAfter(PowerCheck::kClosingAtMostUs);
  EXPECT_EQ(fixture.power.switchedOff, 1);
  EXPECT_EQ(fixture.power.sleeps, 0);
  fixture.TickBoth(100'000);
  fixture.TickBoth(100'000);
  EXPECT_EQ(fixture.power.sleeps, 1);
}

TEST(PowerCheck, ShowsABlackScreenBeforeItSwitchesTheDeviceOff) {
  PowerFixture fixture;
  fixture.power.external = false;
  fixture.StartViewer();
  fixture.Make();
  fixture.check->Begin();
  fixture.power.battery.millivolts = 3399;
  for (int second = 0; second < 180; ++second) {
    fixture.TickBoth(kSecond);
    if (fixture.check->CurrentState() != State::kRunning) {
      break;
    }
  }
  // The check writes what it is about to do, and closes the file before the
  // viewer shows the screen.
  EXPECT_EQ(fixture.FileLines("/biblionaut-power/0001.log").back(),
            "t=180 the battery has read too low on 3 lines in a row: the check shows a black screen and switches the "
            "device off");
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
  EXPECT_EQ(fixture.check->CurrentState(), State::kClosing);
  EXPECT_EQ(fixture.power.switchedOff, 0);
  EXPECT_TRUE(fixture.check->Working());

  // The check waits until the panel has shown the screen and the viewer has put
  // the panel to sleep.
  fixture.TickBoth(100'000);
  fixture.TickBoth(100'000);
  EXPECT_EQ(fixture.viewer.CurrentState(), bn::reader::PatternViewer::State::kAsleep);
  EXPECT_EQ(fixture.display.shown,
            std::vector<std::uint8_t>(fixture.display.size.RowBytes() * fixture.display.size.height, 0));
  EXPECT_EQ(fixture.power.switchedOff, 1);
  EXPECT_EQ(fixture.check->CurrentState(), State::kSwitchedOff);
  EXPECT_FALSE(fixture.check->Working());
}

TEST(PowerCheck, SwitchesTheDeviceOffAMinuteAfterAskingForTheBlackScreenWhateverThePanelDoes) {
  PowerFixture fixture;
  fixture.power.external = false;
  fixture.StartViewer();
  fixture.Make();
  fixture.check->Begin();
  fixture.power.battery.millivolts = 3399;
  for (int line = 0; line < 3; ++line) {
    fixture.TickBoth(kMinute);
  }
  ASSERT_EQ(fixture.check->CurrentState(), State::kClosing);

  // The viewer gets no turns here, so it never shows the screen.
  fixture.TickAfter(PowerCheck::kClosingAtMostUs - 1);
  EXPECT_EQ(fixture.power.switchedOff, 0);
  fixture.TickAfter(1);
  EXPECT_EQ(fixture.power.switchedOff, 1);
  EXPECT_EQ(fixture.check->CurrentState(), State::kSwitchedOff);
}

TEST(PowerCheck, RecordsWhenUsbPowerIsDisconnectedAndReconnected) {
  PowerFixture fixture;
  fixture.Make();
  fixture.check->Begin();
  fixture.TickAfter(90 * kSecond);
  const std::size_t before = fixture.FileLines("/biblionaut-power/0001.log").size();
  fixture.power.external = false;
  fixture.TickAfter(2 * kSecond);
  fixture.TickAfter(2 * kSecond);
  fixture.power.external = true;
  fixture.TickAfter(40 * kSecond);
  const std::vector<std::string> lines = fixture.FileLines("/biblionaut-power/0001.log");
  ASSERT_GE(lines.size(), before + 2);
  EXPECT_EQ(lines[before], "t=92 USB power disconnected");
  EXPECT_EQ(lines[before + 1], "t=134 USB power connected");
}

TEST(PowerCheck, HoldsTheDeviceAwakeOnUsbPowerAndForAWhileAfterTheStartAndNotOtherwise) {
  PowerFixture fixture;
  fixture.power.external = false;
  fixture.Make({.awakeAtStartUs = 20 * kSecond});
  EXPECT_FALSE(fixture.check->Working());
  fixture.check->Begin();
  EXPECT_TRUE(fixture.check->Working()) << "from the start";
  EXPECT_FALSE(fixture.check->WorkWaiting()) << "it waits for the clock, so the loop pauses before every turn";
  fixture.TickAfter(19 * kSecond);
  EXPECT_TRUE(fixture.check->Working());
  fixture.TickAfter(1 * kSecond);
  EXPECT_FALSE(fixture.check->Working())
      << "on battery, once the time awake at start is over, the check stops holding the device awake";
  fixture.TickAfter(kMinute);
  EXPECT_FALSE(fixture.check->Working())
      << "writing a line does not hold the device awake past the turn that writes it";

  fixture.power.external = true;
  fixture.TickAfter(30'000);
  EXPECT_TRUE(fixture.check->Working()) << "on USB power, a computer may be connected";
  fixture.power.external = false;
  fixture.TickAfter(30'000);
  EXPECT_FALSE(fixture.check->Working());
}

TEST(PowerCheck, SwitchesTheDeviceOffWhenTheBatteryReadsLowForThreeLinesInARow) {
  PowerFixture fixture;
  fixture.power.external = false;
  fixture.Make();
  fixture.check->Begin();
  fixture.power.battery.millivolts = 3399;
  fixture.TickAfter(kMinute);
  fixture.TickAfter(kMinute);
  // A line with the battery at the stop voltage, and not under it, restarts the
  // count.
  fixture.power.battery.millivolts = 3400;
  fixture.TickAfter(kMinute);
  fixture.power.battery.millivolts = 3390;
  fixture.TickAfter(kMinute);
  fixture.TickAfter(kMinute);
  EXPECT_EQ(fixture.power.switchedOff, 0);
  EXPECT_EQ(fixture.check->CurrentState(), State::kRunning);
  fixture.TickAfter(kMinute);
  EXPECT_EQ(fixture.power.switchedOff, 1);
  EXPECT_EQ(fixture.check->CurrentState(), State::kSwitchedOff);
  // The check writes the reason, and closes the file before it switches off.
  const std::vector<std::string> lines = fixture.FileLines("/biblionaut-power/0001.log");
  EXPECT_EQ(lines.back(), "t=360 the battery has read too low on 3 lines in a row: the check switches the device off");
  EXPECT_EQ(lines.size(), 8U);
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
  EXPECT_FALSE(fixture.check->Working());

  // Nothing more happens if the device stays on.
  fixture.TickAfter(5 * kMinute);
  fixture.check->Begin();
  EXPECT_EQ(fixture.power.switchedOff, 1);
  EXPECT_EQ(fixture.FileLines("/biblionaut-power/0001.log").size(), 8U);
}

TEST(PowerCheck, LeavesADeviceOnUsbPowerOnUnlessItsBatteryReadsFarTooLow) {
  PowerFixture fixture;  // The device is on USB power.
  fixture.Make();
  fixture.check->Begin();
  fixture.power.battery.millivolts = 3300;  // The voltage is under the stop voltage, but the battery is charging.
  for (int line = 0; line < 5; ++line) {
    fixture.TickAfter(kMinute);
  }
  EXPECT_EQ(fixture.power.switchedOff, 0);
  // At this voltage the check does not trust the report of USB power.
  fixture.power.battery.millivolts = 3199;
  for (int line = 0; line < 3; ++line) {
    fixture.TickAfter(kMinute);
  }
  EXPECT_EQ(fixture.power.switchedOff, 1);

  // The check never switches off without a stop voltage.
  PowerFixture never;
  never.power.external = false;
  never.Make({.stopMillivolts = 0});
  never.check->Begin();
  never.power.battery.millivolts = 2500;
  for (int line = 0; line < 5; ++line) {
    never.TickAfter(kMinute);
  }
  EXPECT_EQ(never.power.switchedOff, 0);
  // A failed reading does not count as low.
  PowerFixture unread;
  unread.power.external = false;
  unread.Make();
  unread.check->Begin();
  unread.power.battery = {};
  for (int line = 0; line < 5; ++line) {
    unread.TickAfter(kMinute);
  }
  EXPECT_EQ(unread.power.switchedOff, 0);
}

TEST(PowerCheck, SendsTheLastLinesOfThePreviousFileOnTheStreamAndStaysAwakeUntilDone) {
  PowerFixture fixture;
  fixture.power.external = false;
  // The file is longer than the part that the check keeps. The check sends the
  // lines from the first one that it kept completely.
  std::string before;
  for (int line = 1; line <= 50; ++line) {
    before += "t=" + std::to_string(line * 60) + " usb=0 mv=3900 a line from the run before, number " +
              std::to_string(line) + "\n";
  }
  ASSERT_GT(before.size(), PowerCheck::kTailBytes);
  fixture.storage.Put("/biblionaut-power/0001.log", BytesOf(before));
  fixture.Make({.awakeAtStartUs = 0});
  fixture.check->Begin();
  EXPECT_EQ(fixture.check->FileNumber(), 2U);
  int turns = 0;
  while (fixture.check->Working() && turns < 100) {
    fixture.TickAfter(10'000);
    ++turns;
  }
  EXPECT_GT(turns, 3) << "the check sends a few lines a turn";
  EXPECT_LT(turns, 30);

  const std::vector<std::string> said = fixture.Said();
  ASSERT_GT(said.size(), 4U);
  EXPECT_EQ(said[0], FirstLine("awake"));
  EXPECT_EQ(said[1], "power check: the last lines of /biblionaut-power/0001.log:");
  // The check sends only complete lines, in order, up to the last one.
  for (std::size_t i = 2; i < said.size(); ++i) {
    EXPECT_TRUE(said[i].starts_with("power: | t=")) << said[i];
    EXPECT_NE(said[i].find(" a line from the run before, number "), std::string::npos) << said[i];
  }
  EXPECT_TRUE(said.back().ends_with(" number 50")) << said.back();
  EXPECT_TRUE(said[2].ends_with(" number " + std::to_string(50 - (said.size() - 3)))) << said[2];
  // The earlier file is unchanged and closed.
  EXPECT_EQ(fixture.storage.Contents("/biblionaut-power/0001.log"), BytesOf(before));
  EXPECT_EQ(fixture.storage.OpenCount(), 1);
}

TEST(PowerCheck, SendsAShortPreviousFileWholeWithNonTextBytesAsQuestionMarks) {
  PowerFixture fixture;
  bn::test::FakeStorage::Bytes before = BytesOf("power check: version x, build light\nt=60 usb=0 mv=3900\n");
  // A power loss can cut a line short, and the card can leave other bytes at
  // its end.
  for (const std::uint8_t byte : {std::uint8_t{'t'}, std::uint8_t{'='}, std::uint8_t{0x00}, std::uint8_t{0xFF},
                                  std::uint8_t{'\r'}, std::uint8_t{0x7F}}) {
    before.push_back(byte);
  }
  fixture.storage.Put("/biblionaut-power/0001.log", before);
  fixture.power.external = false;
  fixture.Make({.awakeAtStartUs = 0});
  fixture.check->Begin();
  for (int turn = 0; turn < 10; ++turn) {
    fixture.TickAfter(10'000);
  }
  const std::vector<std::string> said = fixture.Said();
  ASSERT_EQ(said.size(), 5U);
  EXPECT_EQ(said[1], "power check: the last lines of /biblionaut-power/0001.log:");
  EXPECT_EQ(said[2], "power: | power check: version x, build light") << "from the file's first line";
  EXPECT_EQ(said[3], "power: | t=60 usb=0 mv=3900");
  EXPECT_EQ(said[4], "power: | t=????") << "the check also sends a last line that has no newline";
  EXPECT_FALSE(fixture.check->Working());

  // An empty earlier file has no lines to send.
  PowerFixture empty;
  empty.storage.Put("/biblionaut-power/0001.log", {});
  empty.Make({.awakeAtStartUs = 0});
  empty.check->Begin();
  empty.TickAfter(10'000);
  EXPECT_EQ(empty.Said().size(), 1U);
  EXPECT_EQ(empty.check->FileNumber(), 2U);
}

TEST(PowerCheck, ContinuesWithoutACardAndUsesOneWhenItIsBegunAgain) {
  PowerFixture fixture;
  fixture.storage.present = false;
  fixture.storage.started = false;
  fixture.Make();
  fixture.check->Begin();
  EXPECT_EQ(fixture.check->CurrentState(), State::kRunning);
  EXPECT_EQ(fixture.check->FileNumber(), 0U);
  EXPECT_TRUE(
      fixture.SaidLineWith("power check: the check has no file on the card: it cannot create its folder (absent)"));
  // The check still sends its lines on the stream.
  EXPECT_TRUE(fixture.SaidLineWith(FirstLine("awake")));
  fixture.TickAfter(kMinute);
  EXPECT_TRUE(fixture.SaidLineWith("power: t=60 usb=1 mv=4000 "));

  // The card is still missing when the run begins again, so the check logs that
  // again and nothing more.
  const std::size_t said = fixture.Said().size();
  fixture.check->Begin();
  EXPECT_EQ(fixture.Said().size(), said + 1);
  EXPECT_EQ(fixture.power.starts, 1);

  // The card is inserted, and Power is pressed.
  fixture.storage.present = true;
  ASSERT_EQ(fixture.storage.Start(), StorageStatus::kOk);
  fixture.check->Begin();
  EXPECT_EQ(fixture.check->FileNumber(), 1U);
  EXPECT_EQ(fixture.power.starts, 1) << "the check continues the same run";
  fixture.TickAfter(kMinute);
  const std::vector<std::string> lines = fixture.FileLines("/biblionaut-power/0001.log");
  ASSERT_EQ(lines.size(), 2U);
  EXPECT_EQ(lines[0], FirstLine("awake"));
  EXPECT_TRUE(lines[1].starts_with("t=120 usb=1 ")) << lines[1];
}

TEST(PowerCheck, StopsUsingAFileThatCannotBeWrittenAndLogsThat) {
  PowerFixture fixture;
  fixture.Make();
  fixture.check->Begin();
  fixture.TickAfter(kMinute);
  fixture.storage.failWrites = StorageStatus::kNoSpace;
  fixture.TickAfter(kMinute);
  EXPECT_EQ(fixture.check->FileNumber(), 0U);
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
  EXPECT_TRUE(fixture.SaidLineWith(
      "power check: the check cannot write its file (no space). It sends its lines only on the stream."));
  EXPECT_TRUE(fixture.SaidLineWith("power: t=120 "));
  // The check sends the lines after the failure only on the stream.
  fixture.storage.failWrites = StorageStatus::kOk;
  fixture.TickAfter(kMinute);
  EXPECT_TRUE(fixture.SaidLineWith("power: t=180 "));
  EXPECT_EQ(fixture.FileLines("/biblionaut-power/0001.log").size(), 2U);
}

TEST(PowerCheck, RecordsWhenTheDeviceCannotUseTheModeOrReportItsPower) {
  PowerFixture fixture;
  fixture.power.modesWork = false;
  fixture.power.present = false;
  fixture.Make({.mode = PowerMode::kLowClock});
  fixture.check->Begin();
  const std::vector<std::string> lines = fixture.FileLines("/biblionaut-power/0001.log");
  ASSERT_EQ(lines.size(), 3U);
  EXPECT_EQ(lines[0], FirstLine("clock"));
  EXPECT_EQ(lines[1], "power check: this device does not report its power: every reading is 0");
  EXPECT_EQ(lines[2], "power check: this device does not support \"clock\", so it stays awake");
}

}  // namespace
