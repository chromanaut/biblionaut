#include "core/wall_clock.h"

#include <cstdint>

#include "core/date_time.h"

// The time of the commit, in seconds since the start of 1970 in UTC, or 0 if
// the build does not know it (cmake/BnVersion.cmake).
#ifndef BN_COMMIT_TIME
#error "core/CMakeLists.txt defines BN_COMMIT_TIME for this file"
#endif

namespace bn::core {

namespace {

constexpr std::int64_t kCommitTime = BN_COMMIT_TIME;
// The start of 2000, also in seconds since 1970.
constexpr std::int64_t kStartOf2000 = 946684800;
constexpr std::int64_t kFurthestBehindUtc = 43200;
constexpr DateTime kWithoutCommit = {.year = 2026, .month = 1, .day = 1, .hour = 0, .minute = 0, .second = 0};

}  // namespace

const char* WallClockStatusName(WallClockStatus status) noexcept {
  switch (status) {
    case WallClockStatus::kOk:
      return "ok";
    case WallClockStatus::kNotSet:
      return "not set";
    case WallClockStatus::kNoAnswer:
      return "no answer";
    case WallClockStatus::kBadTime:
      return "bad time";
  }
  return "unknown";
}

DateTime EarliestWallTime() noexcept {
  constexpr std::int64_t kEarliest = kCommitTime - kFurthestBehindUtc - kStartOf2000;
  if constexpr (kEarliest <= 0 || kEarliest > UINT32_MAX) {
    return kWithoutCommit;
  } else {
    return TimeAfter2000(static_cast<std::uint32_t>(kEarliest));
  }
}

}  // namespace bn::core
