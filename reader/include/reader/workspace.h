#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <new>
#include <span>
#include <type_traits>
#include <utility>

namespace bn::reader {

// A group of objects with a common lifetime. Rewind only when the last
// owner has destroyed its object. The backing storage never moves.
class WorkspaceRegion final {
 public:
  WorkspaceRegion() = default;
  explicit WorkspaceRegion(std::span<std::byte> memory) noexcept : memory_(memory) {}
  ~WorkspaceRegion() = default;
  WorkspaceRegion(const WorkspaceRegion&) = delete;
  WorkspaceRegion& operator=(const WorkspaceRegion&) = delete;

  bool Empty() const noexcept { return live_ == 0; }
  std::size_t Available() const noexcept { return memory_.size() - used_; }
  void* Take(std::size_t bytes, std::size_t alignment) noexcept {
    if (bytes == 0 || bytes > Available()) {
      return nullptr;
    }
    void* next = memory_.data() + used_;
    std::size_t remaining = Available();
    if (std::align(alignment, bytes, next, remaining) == nullptr) {
      return nullptr;
    }
    used_ = memory_.size() - remaining + bytes;
    ++live_;
    return next;
  }

  void Release() noexcept {
    if (--live_ == 0) {
      used_ = 0;
    }
  }

 private:
  friend class ReaderWorkspace;
  std::span<std::byte> memory_;
  std::size_t used_ = 0;
  std::size_t live_ = 0;
};

// Standalone readers and devices with PSRAM use ordinary new and delete.
// A region always outlives its owners. No allocation can spill from a
// region onto the heap.
template <class T>
struct WorkspaceDelete {
  WorkspaceRegion* region = nullptr;

  void operator()(std::remove_extent_t<T>* p) const noexcept {
    if (region == nullptr) {
      std::default_delete<T>{}(p);
      return;
    }
    if constexpr (std::is_array_v<T>) {
      static_assert(std::is_trivially_destructible_v<std::remove_extent_t<T>>);
    } else {
      std::destroy_at(p);
    }
    region->Release();
  }
};

template <class T>
using WorkspacePtr = std::unique_ptr<T, WorkspaceDelete<T>>;

template <class T, class... Args>
WorkspacePtr<T> MakeIn(WorkspaceRegion* region, Args&&... args) noexcept {
  if (region == nullptr) {
    return WorkspacePtr<T>(new (std::nothrow) T(std::forward<Args>(args)...));
  }
  void* at = region->Take(sizeof(T), alignof(T));
  return WorkspacePtr<T>(at ? ::new (at) T(std::forward<Args>(args)...) : nullptr, WorkspaceDelete<T>{region});
}

template <class T, std::size_t Alignment = alignof(T)>
WorkspacePtr<T[]> ArrayIn(WorkspaceRegion* region, std::size_t count) noexcept {
  static_assert(std::is_trivially_destructible_v<T>);
  if (count > std::numeric_limits<std::size_t>::max() / sizeof(T)) {
    return {};
  }
  if (region == nullptr) {
    return WorkspacePtr<T[]>(new (std::nothrow) T[count]);
  }
  static_assert(Alignment >= alignof(T) && (Alignment & (Alignment - 1)) == 0);
  void* at = region->Take(count * sizeof(T), Alignment);
  return WorkspacePtr<T[]>(at ? ::new (at) T[count] : nullptr, WorkspaceDelete<T[]>{region});
}

// The shell owns the workspace blocks. The viewer can change their use only
// between page and import lifetimes, after every borrower has returned.
class ReaderWorkspace final {
 public:
  enum class Use : std::uint8_t { kPages, kImport };
  [[nodiscard]] bool Reserve(std::uint16_t pageWidth) noexcept;
  [[nodiscard]] bool SwitchTo(Use use) noexcept;
  // Drop a reservation after a failed startup, once all borrowers have returned.
  [[nodiscard]] bool Unreserve() noexcept;
  bool Reserved() const noexcept { return primary_ != nullptr; }
  std::size_t Bytes() const noexcept { return primaryBytes_ + secondaryBytes_ + auxiliary_.memory_.size(); }

  // Either ZIP / image decoding or a section lookup, never both.
  WorkspaceRegion& Scratch() noexcept { return split_ ? scratch_ : first_; }
  [[nodiscard]] bool PrepareDecoder() noexcept;
  WorkspaceRegion& Primary() noexcept { return first_; }
  // Layout and the painter, or an import's buffers.
  WorkspaceRegion& Secondary() noexcept { return second_; }
  // The buffers that a page's pictures are read and made with, while the workspace
  // is for pages. They have a region of their own because the viewer frees them
  // while the layout stays, and a region reuses its space only once all of it is
  // free.
  WorkspaceRegion& PictureBuffers() noexcept { return pictureBuffers_; }
  // The EPUB file block while decoding pictures, or the chapter's
  // character set during import. Neither needs a large allocation.
  WorkspaceRegion& Auxiliary() noexcept { return auxiliary_; }
  WorkspaceRegion& Check() noexcept { return check_; }
  WorkspaceRegion& Paths() noexcept { return paths_; }

 private:
  bool Empty() const noexcept {
    return scratch_.Empty() && first_.Empty() && second_.Empty() && auxiliary_.Empty() && pictureBuffers_.Empty() &&
           check_.Empty() && paths_.Empty();
  }

  std::unique_ptr<std::byte[]> primary_;
  std::unique_ptr<std::byte[]> secondary_;
  std::unique_ptr<std::byte[]> small_;
  std::size_t primaryBytes_ = 0;
  std::size_t secondaryBytes_ = 0;
  bool split_ = false;
  WorkspaceRegion scratch_;
  WorkspaceRegion first_;
  WorkspaceRegion second_;
  WorkspaceRegion auxiliary_;
  WorkspaceRegion pictureBuffers_;
  WorkspaceRegion check_;
  WorkspaceRegion paths_;
};

}  // namespace bn::reader
