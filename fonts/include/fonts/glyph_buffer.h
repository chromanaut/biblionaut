#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace bn::fonts {

// An array that the glyph code reuses for each glyph. It grows a vector, as the
// host tools need, until the caller binds storage of a fixed size. It then
// allocates nothing: if the storage is too small, Resize() fails, Append()
// drops the value, and Overflowed() returns true until the next Clear() or
// Resize().
template <class T>
class GlyphBuffer {
 public:
  GlyphBuffer() = default;
  GlyphBuffer(GlyphBuffer&&) noexcept = default;
  GlyphBuffer& operator=(GlyphBuffer&&) noexcept = default;
  // A copy would share the bound storage.
  GlyphBuffer(const GlyphBuffer&) = delete;
  GlyphBuffer& operator=(const GlyphBuffer&) = delete;
  ~GlyphBuffer() = default;

  void Bind(std::span<T> storage) {
    storage_ = storage;
    Clear();
  }
  void Clear() {
    count_ = 0;
    full_ = false;
    owned_.clear();
  }
  [[nodiscard]] bool Resize(std::size_t count) {
    full_ = false;
    if (storage_) {
      if (count > storage_->size()) {
        full_ = true;
        return false;
      }
      count_ = count;
    } else {
      owned_.resize(count);
    }
    return true;
  }
  void Append(const T& value) {
    if (!storage_) {
      owned_.push_back(value);
    } else if (count_ == storage_->size()) {
      full_ = true;
    } else {
      (*storage_)[count_++] = value;
    }
  }
  bool Overflowed() const { return full_; }
  std::size_t Capacity() const { return storage_ ? storage_->size() : owned_.capacity(); }
  std::span<T> Items() { return storage_ ? storage_->first(count_) : std::span(owned_); }
  std::span<const T> Items() const { return storage_ ? storage_->first(count_) : std::span<const T>(owned_); }
  // These make the buffer a contiguous range, which converts to a span.
  // NOLINTBEGIN(readability-identifier-naming)
  std::size_t size() const { return Items().size(); }
  auto begin() const { return Items().begin(); }
  auto end() const { return Items().end(); }
  // NOLINTEND(readability-identifier-naming)

 private:
  std::vector<T> owned_;
  std::optional<std::span<T>> storage_;
  std::size_t count_ = 0;
  bool full_ = false;
};

}  // namespace bn::fonts
