#pragma once

#include <gtest/gtest.h>

#include <cstdint>
#include <span>
#include <vector>

#include "draw/row_sink.h"

namespace bn::test {

// A sink that stores the rows that a reader passes it. It expects them in
// order, each `width` pixels wide.
class OrderedRows final : public draw::RowSink {
 public:
  void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override {
    EXPECT_EQ(y, count);
    EXPECT_EQ(gray.size(), width);
    pixels.insert(pixels.end(), gray.begin(), gray.end());
    ++count;
  }

  std::uint32_t width = 0;
  std::uint32_t count = 0;
  std::vector<std::uint8_t> pixels;
};

}  // namespace bn::test
