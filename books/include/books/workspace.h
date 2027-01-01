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

// Allocates objects one after another in a block of memory, which must outlast
// all of them. The region reuses its space only after every object in it is
// destroyed.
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

// Destroys an object and releases its space in `region`, or deletes the object
// if there is no region.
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

// Creates a T in `region`, or on the heap if `region` is null. Returns null if
// there is too little room. If the region is full, MakeIn() does not use the
// heap instead.
template <class T, class... Args>
WorkspacePtr<T> MakeIn(WorkspaceRegion* region, Args&&... args) noexcept {
  if (region == nullptr) {
    return WorkspacePtr<T>(new (std::nothrow) T(std::forward<Args>(args)...));
  }
  void* at = region->Take(sizeof(T), alignof(T));
  return WorkspacePtr<T>(at ? ::new (at) T(std::forward<Args>(args)...) : nullptr, WorkspaceDelete<T>{region});
}

// Creates an array in the same way. Its elements are not initialized.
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

// The sizes of a workspace's three blocks, and how each use divides the first
// two, in bytes. The reader part computes them (reader/workspace_sizes.h) from
// the sizes of the classes that use the workspace, so that this header does not
// include those classes.
struct WorkspaceSizes {
  std::size_t first = 0;   // The first block.
  std::size_t second = 0;  // The second block.
  std::size_t small = 0;   // The third block, which Auxiliary() returns in both uses.
  // For pages: the part of the first block that PrepareDecoder() makes
  // Scratch().
  std::size_t scratch = 0;
  // For an import: the part of the first block for Primary(). Paths() has the
  // rest.
  std::size_t importer = 0;
  // For pages: the parts of the second block for Secondary() and Check().
  // PictureBuffers() has the space between them.
  std::size_t layout = 0;
  std::size_t check = 0;

  // For pages: how much of the first block PageCache() must leave, including
  // Scratch(). If this is 0, PageCache() returns an empty span.
  std::size_t decoder = 0;

  // Returns whether each block has a size, and each part fits in its block.
  bool Fit() const noexcept {
    return first > 0 && second > 0 && small > 0 && scratch <= first && decoder <= first && importer <= first &&
           layout <= second && check <= second - layout;
  }
};

// The memory that a device without PSRAM reserves at startup, and uses either
// for the pages of a book or for an import. docs/import-memory.md lists what
// borrows from each region.
//
// The screen switcher owns the workspace. SwitchTo() changes its use, and fails
// while any object is still in a region. Used by one task.
class ReaderWorkspace final {
 public:
  enum class Use : std::uint8_t { kPages, kImport };
  // Allocates the blocks, and divides them for pages. Returns false and
  // allocates nothing if the workspace is already reserved, if the sizes do not
  // fit (WorkspaceSizes::Fit()), or if the heap has too little room.
  [[nodiscard]] bool Reserve(const WorkspaceSizes& sizes) noexcept;
  [[nodiscard]] bool SwitchTo(Use use) noexcept;
  // Frees the blocks. Returns false if an object is still in a region.
  [[nodiscard]] bool Unreserve() noexcept;
  bool Reserved() const noexcept { return primary_ != nullptr; }
  std::size_t Bytes() const noexcept { return sizes_.first + sizes_.second + sizes_.small; }

  // For one borrower at a time: the decoder of a picture, a search for the
  // sections of a book, or the library's title reader. Before PrepareDecoder(),
  // this is the same region as Primary().
  WorkspaceRegion& Scratch() noexcept { return split_ ? scratch_ : first_; }
  // Splits Scratch() from Primary(), if they are still joined. Returns false
  // if the workspace is not in use for pages, or if an object is in Scratch().
  [[nodiscard]] bool PrepareDecoder() noexcept;
  // Joins Scratch() and Primary() again. Returns false if the workspace is not
  // in use for pages, or if an object is in one of them. The other regions may
  // hold objects.
  [[nodiscard]] bool RejoinPrimary() noexcept;
  // Returns the last `bytes` bytes of the first block, for optional data about
  // pages. Returns an empty span if the rest of the block would be smaller than
  // `minimumPrimary`, or than a picture's decoder needs
  // (WorkspaceSizes::decoder).
  //
  // The first call must come while Primary() is empty and not split, and clears
  // the memory. Later calls must request the same size, and return the same
  // memory. SwitchTo() and Unreserve() invalidate the span, so call PageCache()
  // again before each use.
  std::span<std::uint8_t> PageCache(std::size_t bytes, std::size_t minimumPrimary) noexcept;
  // For pages, the decoder of a picture, the glyph source, or the library's
  // title reader. For an import, the importer, and the memory of the XML parser
  // and the chapter importer.
  WorkspaceRegion& Primary() noexcept { return first_; }
  // For pages, the layout and the painter. For an import, the inflater's
  // window, and the memory of the package reader and the table of rules.
  WorkspaceRegion& Secondary() noexcept { return second_; }
  // For pages, the buffers with which PagePictures reads and makes pictures.
  // They have a separate region because the viewer frees them while the layout
  // stays in Secondary().
  WorkspaceRegion& PictureBuffers() noexcept { return pictureBuffers_; }
  // For pages, the buffer for the EPUB's file while PagePictures makes a
  // picture. For an import, the characters of a chapter.
  WorkspaceRegion& Auxiliary() noexcept { return auxiliary_; }
  // For pages, the book shelf's check of an EPUB, or the library's index.
  WorkspaceRegion& Check() noexcept { return check_; }
  // For an import, the table of a book's paths and the picture-size reader.
  WorkspaceRegion& Paths() noexcept { return paths_; }

 private:
  bool Empty() const noexcept {
    return scratch_.Empty() && first_.Empty() && second_.Empty() && auxiliary_.Empty() && pictureBuffers_.Empty() &&
           check_.Empty() && paths_.Empty();
  }

  std::unique_ptr<std::byte[]> primary_;
  std::unique_ptr<std::byte[]> secondary_;
  std::unique_ptr<std::byte[]> small_;
  WorkspaceSizes sizes_;
  std::size_t cacheBytes_ = 0;
  Use use_ = Use::kPages;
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
