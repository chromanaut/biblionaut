#include "core/date_time.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string_view>

namespace {

using bn::core::DateTime;
using bn::core::DaysInMonth;
using bn::core::IsRealTime;
using bn::core::ParseTime;
using bn::core::SecondsSince2000;
using bn::core::TextOfTime;
using bn::core::TimeAfter2000;
using bn::core::WeekdayOf;

constexpr DateTime kLast = {.year = 2099, .month = 12, .day = 31, .hour = 23, .minute = 59, .second = 59};

TEST(DateTime, AgreesWithTheStandardLibraryAboutEveryDayOfTheCentury) {
  using std::chrono::sys_days;
  const sys_days first = std::chrono::year{2000} / 1 / 1;
  const sys_days last = std::chrono::year{2099} / 12 / 31;
  std::uint32_t days = 0;
  for (sys_days day = first; day <= last; day += std::chrono::days{1}, ++days) {
    const std::chrono::year_month_day date = day;
    // Each day tests another second, including the first and the last of a day.
    const std::uint32_t inDay = days % 86400;
    const DateTime time = {.year = static_cast<std::uint16_t>(int{date.year()}),
                           .month = static_cast<std::uint8_t>(unsigned{date.month()}),
                           .day = static_cast<std::uint8_t>(unsigned{date.day()}),
                           .hour = static_cast<std::uint8_t>(inDay / 3600),
                           .minute = static_cast<std::uint8_t>(inDay / 60 % 60),
                           .second = static_cast<std::uint8_t>(inDay % 60)};
    ASSERT_TRUE(IsRealTime(time)) << TextOfTime(time).data();
    ASSERT_EQ(SecondsSince2000(time), (days * 86400) + inDay) << TextOfTime(time).data();
    ASSERT_EQ(TimeAfter2000((days * 86400) + inDay), time) << TextOfTime(time).data();
    ASSERT_EQ(WeekdayOf(time), std::chrono::weekday{day}.c_encoding()) << TextOfTime(time).data();
  }
  EXPECT_EQ(days, 36525u);
}

TEST(DateTime, KnowsHowLongEachMonthIs) {
  EXPECT_EQ(DaysInMonth(2026, 1), 31);
  EXPECT_EQ(DaysInMonth(2026, 2), 28);
  EXPECT_EQ(DaysInMonth(2028, 2), 29);
  EXPECT_EQ(DaysInMonth(2000, 2), 29);
  EXPECT_EQ(DaysInMonth(2026, 4), 30);
  EXPECT_EQ(DaysInMonth(2026, 12), 31);
  EXPECT_EQ(DaysInMonth(2026, 0), 0);
  EXPECT_EQ(DaysInMonth(2026, 13), 0);
  EXPECT_EQ(DaysInMonth(2026, 255), 0);
}

TEST(DateTime, RejectsTimesThatNoClockShows) {
  const DateTime real = {.year = 2026, .month = 12, .day = 24, .hour = 13, .minute = 45, .second = 10};
  EXPECT_TRUE(IsRealTime(real));
  const auto with = [&real](auto change) {
    DateTime time = real;
    change(time);
    return IsRealTime(time);
  };
  EXPECT_FALSE(with([](DateTime& time) { time.year = 1999; }));
  EXPECT_FALSE(with([](DateTime& time) { time.year = 2100; }));
  EXPECT_FALSE(with([](DateTime& time) { time.month = 0; }));
  EXPECT_FALSE(with([](DateTime& time) { time.month = 13; }));
  EXPECT_FALSE(with([](DateTime& time) { time.day = 0; }));
  EXPECT_FALSE(with([](DateTime& time) { time.day = 32; }));
  EXPECT_FALSE(with([](DateTime& time) {
    time.month = 2;
    time.day = 29;
  }));
  EXPECT_FALSE(with([](DateTime& time) { time.hour = 24; }));
  EXPECT_FALSE(with([](DateTime& time) { time.minute = 60; }));
  EXPECT_FALSE(with([](DateTime& time) { time.second = 60; }));
  EXPECT_FALSE(IsRealTime({}));
}

TEST(DateTime, PutsTheEarlierTimeFirst) {
  const DateTime time = {.year = 2026, .month = 12, .day = 24, .hour = 13, .minute = 45, .second = 10};
  EXPECT_LT(TimeAfter2000(SecondsSince2000(time) - 1), time);
  EXPECT_GT(TimeAfter2000(SecondsSince2000(time) + 1), time);
  // A later month with an earlier day, and a later year with an earlier month.
  EXPECT_LT((DateTime{.year = 2026, .month = 11, .day = 30}), (DateTime{.year = 2026, .month = 12, .day = 1}));
  EXPECT_LT((DateTime{.year = 2026, .month = 12, .day = 31}), (DateTime{.year = 2027, .month = 1, .day = 1}));
}

TEST(DateTime, StopsAtTheEndOf2099) {
  EXPECT_EQ(TimeAfter2000(SecondsSince2000(kLast)), kLast);
  EXPECT_EQ(TimeAfter2000(SecondsSince2000(kLast) + 1), kLast);
  EXPECT_EQ(TimeAfter2000(UINT32_MAX), kLast);
}

TEST(DateTime, WritesATimeAsTextAndReadsItBack) {
  const DateTime time = {.year = 2026, .month = 2, .day = 3, .hour = 4, .minute = 5, .second = 6};
  EXPECT_STREQ(TextOfTime(time).data(), "2026-02-03 04:05:06");
  EXPECT_EQ(ParseTime("2026-02-03 04:05:06"), std::optional(time));
  EXPECT_STREQ(TextOfTime(kLast).data(), "2099-12-31 23:59:59");
  EXPECT_EQ(ParseTime("2099-12-31 23:59:59"), std::optional(kLast));
}

TEST(DateTime, ReadsNoTimeFromTextOfAnotherForm) {
  for (const std::string_view text :
       {"", "2026-12-24", "2026-12-24 13:45", "2026-12-24 13:45:1", "2026-12-24 13:45:10 ", " 2026-12-24 13:45:10",
        "2026-12-24T13:45:10", "2026/12/24 13:45:10", "24-12-2026 13:45:10", "2026-1x-24 13:45:10",
        "2026-12-24 -1:45:10", "2026-12-24 13:45:1\n", "2026-13-24 13:45:10", "2026-12-32 13:45:10",
        "2026-02-29 13:45:10", "2026-12-24 24:00:00", "1999-12-31 23:59:59", "2100-01-01 00:00:00", "now"}) {
    EXPECT_EQ(ParseTime(text), std::nullopt) << '"' << text << '"';
  }
}

}  // namespace
