#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace bn::draw {

// A page can lend the unused end of its placement list to pictures.
// The list grows from the start and pictures from the end. A second
// resolution of the same page must keep earlier pictures in place.
class PageInk {
 public:
  // The owner offers the tail after the last placement, including
  // any pictures already kept there. All tails end at the same byte.
  void Offer(std::span<std::uint8_t> tail) noexcept {
    free_ = tail.first(tail.size() >= used_ ? tail.size() - used_ : 0);
  }

  [[nodiscard]] std::span<std::uint8_t> Take(std::size_t bytes) noexcept {
    if (bytes > free_.size()) {
      return {};
    }
    const auto ink = free_.last(bytes);
    free_ = free_.first(free_.size() - bytes);
    used_ += bytes;
    return ink;
  }

  std::size_t Used() const noexcept { return used_; }

 private:
  std::span<std::uint8_t> free_;
  std::size_t used_ = 0;
};

}  // namespace bn::draw
