// Tests that the standard library's own checks are on, as they must be in every
// build with a sanitizer or the fuzzing engine (BN_LIBRARY_CHECKS, in the root
// CMakeLists.txt). Each test makes a mistake that neither AddressSanitizer nor
// UndefinedBehaviorSanitizer reports, and expects the library to stop the
// program. Other builds compile nothing from this file.
#if defined(BN_LIBRARY_CHECKS)

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <expected>
#include <optional>
#include <span>

namespace {

// Returns `value`, but hides it from the compiler, which could otherwise reject
// or remove an access that is out of range.
std::size_t Hidden(std::size_t value) {
  const volatile std::size_t hidden = value;
  return hidden;
}

// Two arrays in one object. An index past the end of the first array reaches
// the second, so the access stays inside the object.
struct TwoArrays {
  std::array<int, 4> first{};
  std::array<int, 4> second{};
};

// Part of the message that each library prints: LLVM's prints "libc++ Hardening
// assertion ... failed", and GCC's "Assertion '...' failed". A sanitizer's
// report does not contain it, so a test passes only if the library's own check
// stopped the program.
constexpr const char* kLibraryReport = "ssertion";

using LibraryChecksDeathTest = testing::Test;

TEST_F(LibraryChecksDeathTest, StopsAtAnIndexPastAnArrayThatStaysInsideItsObject) {
  TwoArrays arrays;
  arrays.first[Hidden(3)] = 1;  // The last element.
  EXPECT_DEATH(arrays.first[Hidden(4)] = 1, kLibraryReport);
}

TEST_F(LibraryChecksDeathTest, StopsAtASpanMadeLongerThanItsMemory) {
  TwoArrays arrays;
  const std::span<int> whole(arrays.first);
  EXPECT_EQ(whole.first(Hidden(4)).size(), 4U);
  EXPECT_DEATH(static_cast<void>(whole.first(Hidden(5))), kLibraryReport);
  EXPECT_DEATH(static_cast<void>(whole.subspan(Hidden(5))), kLibraryReport);
}

TEST_F(LibraryChecksDeathTest, StopsAtAReadOfAnEmptyOptional) {
  const std::optional<int> empty;
  // NOLINTNEXTLINE(bugprone-unchecked-optional-access): the unchecked read is what the test is for.
  EXPECT_DEATH(static_cast<void>(*empty + static_cast<int>(Hidden(0))), kLibraryReport);
}

TEST_F(LibraryChecksDeathTest, StopsAtAReadOfTheValueOfAnExpectedThatHoldsAnError) {
  const std::expected<int, char> failed = std::unexpected('e');
  EXPECT_DEATH(static_cast<void>(*failed + static_cast<int>(Hidden(0))), kLibraryReport);
}

}  // namespace

#endif  // defined(BN_LIBRARY_CHECKS)
