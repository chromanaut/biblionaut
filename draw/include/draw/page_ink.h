#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <type_traits>

namespace bn::draw {

// Lends glyph bitmaps the unused end of a page's list of placements
// (ui/glyph_panel.h). Placements fill the list from its start, and this class
// allocates memory from its end.
//
// The owner calls Offer() after it adds placements. The bitmaps do not move,
// even if the owner then offers fewer bytes.
class PageInk {
 public:
  // Offers the bytes after the last placement, which include the bytes already
  // taken. Every offer must end at the same byte.
  void Offer(std::span<std::uint8_t> tail) noexcept {
    free_ = tail.first(tail.size() >= used_ ? tail.size() - used_ : 0);
  }

  // Returns the last `bytes` free bytes, or an empty span if too few are free.
  [[nodiscard]] std::span<std::uint8_t> Take(std::size_t bytes) noexcept {
    if (bytes > free_.size()) {
      return {};
    }
    const auto ink = free_.last(bytes);
    free_ = free_.first(free_.size() - bytes);
    used_ += bytes;
    return ink;
  }

  // Constructs an aligned object in the last free bytes, or returns null if it
  // does not fit. The page never runs its destructor.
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
