#include <stdlib.h>  // NOLINT(modernize-deprecated-headers): posix_memalign is POSIX, not part of <cstdlib>.
#ifdef _WIN32
#include <malloc.h>  // _aligned_malloc and _aligned_free, Windows' own.
#endif

#include <atomic>
#include <cstdlib>
#include <new>
#include <utility>

#include "core/heap.h"

// This file is the general heap's only gateway, so it is the one place that
// calls malloc and free directly.
// NOLINTBEGIN(cppcoreguidelines-no-malloc)

namespace {

std::atomic<bn::core::HeapFailureHandler> failureHandler{nullptr};
std::atomic<std::uint32_t> failureCount{0};

constexpr std::size_t kDefaultAlignment = alignof(std::max_align_t);

// Which forms of new and delete allocate and free a block: the forms that
// take an alignment (std::align_val_t), or the others. C++ pairs them, so a
// block allocated by one form is never freed by the other.
enum class Form : bool { kPlain, kAligned };

void* Allocate(std::size_t size, std::size_t alignment, [[maybe_unused]] Form form) noexcept {
  if (size == 0) {
    size = 1;  // operator new must return a unique non-null pointer.
  }
#ifdef _WIN32
  // Windows has no posix_memalign, and a block from its _aligned_malloc
  // must be freed with _aligned_free, not free(). So the aligned forms
  // allocate from _aligned_malloc, whatever the alignment, and the plain
  // forms from malloc, as the C++ library's own code does: a block that the
  // library allocated with malloc can then be freed here.
  if (form == Form::kAligned) {
    return _aligned_malloc(size, alignment < kDefaultAlignment ? kDefaultAlignment : alignment);
  }
  return std::malloc(size);
#else
  if (alignment <= kDefaultAlignment) {
    return std::malloc(size);
  }
  // posix_memalign rather than std::aligned_alloc: the device's C++ library
  // does not expose the latter. The result is released with free().
  void* p = nullptr;
  return ::posix_memalign(&p, alignment, size) == 0 ? p : nullptr;
#endif
}

// Frees a block that Allocate() allocated in the same form.
void Release(void* p, [[maybe_unused]] Form form) noexcept {
#ifdef _WIN32
  if (form == Form::kAligned) {
    _aligned_free(p);
    return;
  }
#endif
  std::free(p);
}

void* AllocateOrReport(std::size_t size, std::size_t alignment, bool fatal, Form form) noexcept {
  void* p = Allocate(size, alignment, form);
  if (p) {
    return p;
  }
  failureCount.fetch_add(1, std::memory_order_relaxed);
  if (const auto handler = failureHandler.load(std::memory_order_relaxed)) {
    handler(bn::core::HeapFailure{size, alignment, fatal});
  }
  if (fatal) {
    std::abort();
  }
  return nullptr;
}

}  // namespace

namespace bn::core {

HeapFailureHandler SetHeapFailureHandler(HeapFailureHandler handler) noexcept {
  return failureHandler.exchange(handler, std::memory_order_relaxed);
}

std::uint32_t HeapFailureCount() noexcept { return failureCount.load(std::memory_order_relaxed); }

}  // namespace bn::core

// Every replaceable form is defined here so allocation and release always
// pair up (Allocate with Release, in the same Form), whichever forms the
// caller uses.

void* operator new(std::size_t size) { return AllocateOrReport(size, kDefaultAlignment, true, Form::kPlain); }
void* operator new[](std::size_t size) { return AllocateOrReport(size, kDefaultAlignment, true, Form::kPlain); }
void* operator new(std::size_t size, std::align_val_t alignment) {
  return AllocateOrReport(size, std::to_underlying(alignment), true, Form::kAligned);
}
void* operator new[](std::size_t size, std::align_val_t alignment) {
  return AllocateOrReport(size, std::to_underlying(alignment), true, Form::kAligned);
}

void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
  return AllocateOrReport(size, kDefaultAlignment, false, Form::kPlain);
}
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
  return AllocateOrReport(size, kDefaultAlignment, false, Form::kPlain);
}
void* operator new(std::size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept {
  return AllocateOrReport(size, std::to_underlying(alignment), false, Form::kAligned);
}
void* operator new[](std::size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept {
  return AllocateOrReport(size, std::to_underlying(alignment), false, Form::kAligned);
}

void operator delete(void* p) noexcept { Release(p, Form::kPlain); }
void operator delete[](void* p) noexcept { Release(p, Form::kPlain); }
void operator delete(void* p, std::size_t) noexcept { Release(p, Form::kPlain); }
void operator delete[](void* p, std::size_t) noexcept { Release(p, Form::kPlain); }
void operator delete(void* p, std::align_val_t) noexcept { Release(p, Form::kAligned); }
void operator delete[](void* p, std::align_val_t) noexcept { Release(p, Form::kAligned); }
void operator delete(void* p, std::size_t, std::align_val_t) noexcept { Release(p, Form::kAligned); }
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept { Release(p, Form::kAligned); }
void operator delete(void* p, const std::nothrow_t&) noexcept { Release(p, Form::kPlain); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { Release(p, Form::kPlain); }
void operator delete(void* p, std::align_val_t, const std::nothrow_t&) noexcept { Release(p, Form::kAligned); }
void operator delete[](void* p, std::align_val_t, const std::nothrow_t&) noexcept { Release(p, Form::kAligned); }

// NOLINTEND(cppcoreguidelines-no-malloc)
