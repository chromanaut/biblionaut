#pragma once

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>

#include "core/metrics.h"

namespace bn::test {

// The current value of one of the counters that register themselves
// (core/metrics.h), read from the metrics line. A test fails if no counter has
// the name.
inline std::uint32_t CounterNow(const std::string& name) {
  std::array<char, 2048> line{};
  core::DefaultMetrics().FormatLine(line);
  const std::string text(line.data());
  const std::size_t at = text.find(name + "=");
  EXPECT_NE(at, std::string::npos) << text;
  return at == std::string::npos
             ? 0
             : static_cast<std::uint32_t>(std::strtoul(text.c_str() + at + name.size() + 1, nullptr, 10));
}

}  // namespace bn::test
