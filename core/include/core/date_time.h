#pragma once

#include <array>
#include <compare>  // IWYU pragma: keep (the defaulted operator<=>)
#include <cstdint>
#include <optional>
#include <string_view>

// A date and a time of day in the reader's local time, without a time zone. The
// years are 2000 to 2099, because the clock chips store two digits of the year
// (core/wall_clock.h).

namespace bn::core {

struct DateTime {
  std::uint16_t year = 0;  // 2000 to 2099.
  std::uint8_t month = 0;  // 1 to 12.
  std::uint8_t day = 0;    // 1 to the last of the month.
  std::uint8_t hour = 0;   // 0 to 23.
  std::uint8_t minute = 0;
  std::uint8_t second = 0;

  // An earlier time is less than a later one.
  constexpr auto operator<=>(const DateTime&) const noexcept = default;
};

inline constexpr std::uint16_t kFirstYear = 2000;
inline constexpr std::uint16_t kLastYear = 2099;

// Returns the number of days in a month of a year from kFirstYear to kLastYear,
// or 0 if `month` is not 1 to 12.
std::uint8_t DaysInMonth(std::uint16_t year, std::uint8_t month) noexcept;

// Returns whether `time` is a date that exists, from kFirstYear to kLastYear,
// and a valid time of day. The functions below call such a time real.
bool IsRealTime(const DateTime& time) noexcept;

// Returns the day of the week of a real time, from 0 for Sunday to 6 for
// Saturday.
std::uint8_t WeekdayOf(const DateTime& time) noexcept;

// Returns the number of seconds from the start of 2000 to a real time.
std::uint32_t SecondsSince2000(const DateTime& time) noexcept;

// Returns the time `seconds` seconds after the start of 2000, or the last
// second of 2099 if that is earlier.
DateTime TimeAfter2000(std::uint32_t seconds) noexcept;

// Returns a real time as text, such as `2026-12-24 13:45:10`, with a zero byte
// at its end.
using DateTimeText = std::array<char, 20>;
DateTimeText TextOfTime(const DateTime& time) noexcept;

// Reads a time from text in exactly that form. Returns nothing if the text has
// another form or the time is not real.
std::optional<DateTime> ParseTime(std::string_view text) noexcept;

}  // namespace bn::core
