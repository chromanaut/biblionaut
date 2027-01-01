#pragma once

#include <cstddef>
#include <cstdint>

namespace bn::core {

// Reports failed allocations from the general heap. The library bn_core_runtime
// replaces the global operator new and delete:
//
// - `new (std::nothrow)` returns nullptr if there is not enough memory. The
//   toolchain's version would abort, because it relies on an exception from the
//   throwing form, and exceptions are disabled.
// - Plain `new` cannot report a failure without exceptions, so it calls the
//   handler, and then aborts.

struct HeapFailure {
  std::size_t size;
  std::size_t alignment;
  bool fatal;  // Whether the program aborts when the handler returns, as it does for plain `new`.
};

using HeapFailureHandler = void (*)(const HeapFailure&) noexcept;

// Sets the function to call after every failed operator new, and returns the
// previous one. The handler must not allocate memory.
HeapFailureHandler SetHeapFailureHandler(HeapFailureHandler handler) noexcept;

// Returns the number of failed calls to operator new since the start, fatal or
// not.
std::uint32_t HeapFailureCount() noexcept;

}  // namespace bn::core
