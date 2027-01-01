#include "hw/late_tasks.h"

#include <gtest/gtest.h>

#include <initializer_list>
#include <string>
#include <string_view>

#include "core/crash.h"

namespace bn::hw {
namespace {

// Gives `late` the messages with which ESP-IDF's
// esp_task_wdt_print_triggered_tasks() lists `names`.
void List(LateTasks& late, std::initializer_list<std::string_view> names) {
  late.Take("Task watchdog got triggered. The following tasks/users did not reset the watchdog in time:");
  for (const std::string_view name : names) {
    late.Take("\n - ");
    late.Take(name);
    late.Take(" (CPU 0)");
  }
}

TEST(LateTasks, NamesTheTaskThatDidNotReport) {
  LateTasks late;
  List(late, {"main"});
  EXPECT_EQ(late.Reason(), "watchdog: main did not report in time");
}

TEST(LateTasks, NamesEachTaskThatDidNotReport) {
  LateTasks late;
  List(late, {"main", "IDLE1", "IDLE0"});
  EXPECT_EQ(late.Reason(), "watchdog: main, IDLE1, IDLE0 did not report in time");
}

TEST(LateTasks, SaysThatATaskWasLateIfTheListNamesNone) {
  LateTasks late;
  EXPECT_EQ(late.Reason(), "watchdog: a watched task did not report in time");
  List(late, {});
  EXPECT_EQ(late.Reason(), "watchdog: a watched task did not report in time");
}

TEST(LateTasks, LeavesOutANameThatWouldNotFitInAReportAndKeepsTheRest) {
  LateTasks late;
  const std::string longName(15, 'x');
  List(late, {longName, longName, longName, longName, "main"});
  const std::string expected =
      "watchdog: " + longName + ", " + longName + ", " + longName + ", main did not report in time";
  EXPECT_EQ(late.Reason(), expected);

  // The whole sentence fits in a report.
  core::CrashReport report{};
  core::SetCrashText(report.reason, late.Reason());
  EXPECT_EQ(core::CrashText(report.reason), expected);
}

}  // namespace
}  // namespace bn::hw
