#include "core/date_time.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "core/text.h"

namespace bn::core {

namespace {

constexpr std::uint32_t kSecondsPerDay = 86400;
constexpr std::uint32_t kDaysPerYear = 365;
constexpr std::uint8_t kMonths = 12;
constexpr std::uint8_t kFebruary = 2;
// The first of January 2000 was a Saturday.
constexpr std::uint32_t kFirstWeekday = 6;

// From 2000 to 2099 every fourth year is a leap year, 2000 included.
constexpr bool IsLeapYear(std::uint32_t year) noexcept { return year % 4 == 0; }

constexpr std::uint32_t DaysInYear(std::uint32_t year) noexcept { return kDaysPerYear + (IsLeapYear(year) ? 1U : 0U); }

// Returns the number of days from the start of 2000 to the date of a real time.
std::uint32_t DaysSince2000(const DateTime& time) noexcept {
  const std::uint32_t years = std::uint32_t{time.year} - kFirstYear;
  // One leap day for each leap year before this one.
  std::uint32_t days = (years * kDaysPerYear) + ((years + 3) / 4);
  for (std::uint8_t month = 1; month < time.month; ++month) {
    days += DaysInMonth(time.year, month);
  }
  return days + time.day - 1;
}

// A number in the text: its position, and how many digits it has.
struct TextField {
  std::uint8_t start;
  std::uint8_t digits;
};
constexpr std::array<TextField, 6> kFields = {{{0, 4}, {5, 2}, {8, 2}, {11, 2}, {14, 2}, {17, 2}}};
constexpr std::string_view kPattern = "0000-00-00 00:00:00";
static_assert(kPattern.size() + 1 == DateTimeText{}.size());

}  // namespace

std::uint8_t DaysInMonth(std::uint16_t year, std::uint8_t month) noexcept {
  constexpr std::array<std::uint8_t, kMonths> kDays = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (month < 1 || month > kMonths) {
    return 0;
  }
  return month == kFebruary && IsLeapYear(year) ? std::uint8_t{29} : kDays[std::size_t{month} - 1];
}

bool IsRealTime(const DateTime& time) noexcept {
  return time.year >= kFirstYear && time.year <= kLastYear && time.day >= 1 &&
         time.day <= DaysInMonth(time.year, time.month) && time.hour < 24 && time.minute < 60 && time.second < 60;
}

std::uint8_t WeekdayOf(const DateTime& time) noexcept {
  return static_cast<std::uint8_t>((DaysSince2000(time) + kFirstWeekday) % 7);
}

std::uint32_t SecondsSince2000(const DateTime& time) noexcept {
  return (DaysSince2000(time) * kSecondsPerDay) + (std::uint32_t{time.hour} * 3600) +
         (std::uint32_t{time.minute} * 60) + time.second;
}

DateTime TimeAfter2000(std::uint32_t seconds) noexcept {
  constexpr DateTime kLast = {.year = kLastYear, .month = 12, .day = 31, .hour = 23, .minute = 59, .second = 59};
  seconds = std::min(seconds, SecondsSince2000(kLast));
  std::uint32_t days = seconds / kSecondsPerDay;
  const std::uint32_t inDay = seconds % kSecondsPerDay;

  std::uint32_t year = kFirstYear;
  while (days >= DaysInYear(year)) {
    days -= DaysInYear(year);
    ++year;
  }
  DateTime time;
  time.year = static_cast<std::uint16_t>(year);
  time.month = 1;
  while (days >= DaysInMonth(time.year, time.month)) {
    days -= DaysInMonth(time.year, time.month);
    ++time.month;
  }
  time.day = static_cast<std::uint8_t>(days + 1);
  time.hour = static_cast<std::uint8_t>(inDay / 3600);
  time.minute = static_cast<std::uint8_t>(inDay / 60 % 60);
  time.second = static_cast<std::uint8_t>(inDay % 60);
  return time;
}

DateTimeText TextOfTime(const DateTime& time) noexcept {
  DateTimeText text{};
  std::ranges::copy(kPattern, text.begin());
  const std::array<std::uint32_t, kFields.size()> values = {time.year, time.month,  time.day,
                                                            time.hour, time.minute, time.second};
  for (std::size_t i = 0; i < kFields.size(); ++i) {
    std::uint32_t left = values[i];
    for (std::size_t digit = kFields[i].digits; digit > 0; --digit) {
      text[kFields[i].start + digit - 1] = static_cast<char>('0' + (left % 10));
      left /= 10;
    }
  }
  return text;
}

std::optional<DateTime> ParseTime(std::string_view text) noexcept {
  if (text.size() != kPattern.size()) {
    return std::nullopt;
  }
  // Requires a digit at each 0 of the pattern, and the pattern's own character
  // everywhere else.
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (kPattern[i] == '0' ? !IsAsciiDigit(text[i]) : text[i] != kPattern[i]) {
      return std::nullopt;
    }
  }
  std::array<std::uint32_t, kFields.size()> values{};
  for (std::size_t i = 0; i < kFields.size(); ++i) {
    for (std::size_t digit = 0; digit < kFields[i].digits; ++digit) {
      values[i] = (values[i] * 10) + static_cast<std::uint32_t>(text[kFields[i].start + digit] - '0');
    }
  }
  // The casts lose nothing: two digits fit in a byte, and four in two bytes.
  const DateTime time = {.year = static_cast<std::uint16_t>(values[0]),
                         .month = static_cast<std::uint8_t>(values[1]),
                         .day = static_cast<std::uint8_t>(values[2]),
                         .hour = static_cast<std::uint8_t>(values[3]),
                         .minute = static_cast<std::uint8_t>(values[4]),
                         .second = static_cast<std::uint8_t>(values[5])};
  return IsRealTime(time) ? std::optional(time) : std::nullopt;
}

}  // namespace bn::core
