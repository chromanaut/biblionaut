#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <type_traits>

namespace bn::draw {

// A page can lend the unused end of its placement list to glyph data.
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

  // Place a page-local object at the high end, leaving earlier loans
  // in place even if a picture ended on an odd address.
  template <typename T>
  [[nodiscard]] T* Create() noexcept {
    static_assert(std::is_trivially_destructible_v<T> && std::is_nothrow_default_constructible_v<T>);
    if (free_.size() < sizeof(T)) {
      return nullptr;
    }
    const auto end = reinterpret_cast<std::uintptr_t>(free_.data() + free_.size());
    const auto bytes = Take(sizeof(T) + end % alignof(T));
    return bytes.empty() ? nullptr : std::construct_at(reinterpret_cast<T*>(bytes.data()));
  }

  std::size_t Used() const noexcept { return used_; }

 private:
  std::span<std::uint8_t> free_;
  std::size_t used_ = 0;
};

}  // namespace bn::draw
