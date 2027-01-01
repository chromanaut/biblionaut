#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace bn::layout {

// The result of opening a table.
enum class HyphenStatus : std::uint8_t {
  kOk = 0,
  kNotOpen,       // Open() has not been called.
  kBadTable,      // The bytes are not a valid table.
  kOtherVersion,  // The table has another version of the format.
};

// Returns the name of a status, for diagnostics: "ok", "not open", ...
const char* HyphenStatusName(HyphenStatus status) noexcept;

// Finds a word's hyphenation points, the places where a line may end inside the
// word. The hyphenator uses a table of one language's hyphenation patterns.
// docs/hyphenation.md explains the method and the table's format.
//
// The hyphenator reads the table in place and allocates nothing. A damaged
// table cannot make it read outside the table, or do more work than
// MostWorkFor() returns.
//
// Used by one task.
class Hyphenator final {
 public:
  // The most characters in a word. A longer word has no hyphenation points.
  static constexpr std::size_t kMaxLetters = 63;
  // The most entries in a table's letter list, and the most letters in a
  // pattern, counting the ends of a word. Open() rejects a table that has more.
  static constexpr std::size_t kMaxListed = 1024;
  static constexpr std::size_t kMaxDeepest = kMaxLetters + 2;
  // The most bytes in a table's language tag.
  static constexpr std::size_t kMaxLanguageBytes = 32;

  Hyphenator() noexcept = default;

  // Opens a table that bn-hyphen built. The bytes must stay valid and in place
  // while the hyphenator uses them. If Open() fails, no table is open.
  [[nodiscard]] HyphenStatus Open(std::span<const std::uint8_t> table) noexcept;

  HyphenStatus Status() const noexcept { return status_; }
  // Returns the bytes of the open table, or an empty span if none is open.
  std::span<const std::uint8_t> Table() const noexcept { return table_; }

  // Returns the BCP 47 tag of the open table's language, as a view into the
  // table. The view is empty if no table is open or the table names no
  // language.
  std::string_view Language() const noexcept;

  // Finds the hyphenation points of `word`, which is UTF-8 without spaces.
  // Writes each one to `places` as the number of bytes before it, in ascending
  // order, and returns how many it wrote. kMaxLetters elements are always
  // enough. If `places` is shorter, Find() writes the first points that fit.
  //
  // A character that is not a letter of the language divides the word, and so
  // does a byte that is not valid UTF-8. Find() treats each side as a separate
  // word. It returns 0 if no table is open.
  std::size_t Find(std::string_view word, std::span<std::uint8_t> places) noexcept;

  // Return the fewest letters that the language allows before a break, and
  // after one.
  std::uint8_t LeftMin() const noexcept { return leftMin_; }
  std::uint8_t RightMin() const noexcept { return rightMin_; }

  // Returns the most work that Find() can do for any word of `letters`
  // characters with the open table. Work is the number of trie edges that
  // Find() examines plus the number of pattern values that it applies. It does
  // not include the binary search for a character's letter.
  std::uint32_t MostWorkFor(std::size_t letters) const noexcept;
  // Returns the work that the last call to Find() did.
  std::uint32_t LastWork() const noexcept { return work_; }

 private:
  // Finds the hyphenation points of the letters symbols_[first, end), and
  // appends them to the `count` points in `places`. Returns the new count.
  std::size_t FindIn(std::size_t first, std::size_t end, std::span<std::uint8_t> places, std::size_t count) noexcept;
  // Raises `levels` to the numbers of the pattern that matches the `length`
  // symbols from position `from`. `value` is one more than the offset of those
  // numbers in values_. Does nothing if they are not all inside values_.
  void Apply(std::uint16_t value, std::size_t from, std::size_t length, std::span<std::uint8_t> levels) noexcept;
  std::uint8_t LetterOf(std::uint32_t codePoint) const noexcept;

  HyphenStatus status_ = HyphenStatus::kNotOpen;
  std::span<const std::uint8_t> table_;  // The whole table. The next three are parts of it.
  std::span<const std::uint8_t> listed_;
  std::span<const std::uint8_t> edges_;
  std::span<const std::uint8_t> values_;
  std::uint8_t leftMin_ = 0;
  std::uint8_t rightMin_ = 0;
  std::uint8_t deepest_ = 0;
  std::uint8_t widest_ = 0;
  std::uint32_t work_ = 0;

  // For each character of the current word, its letter's number and its offset
  // in bytes.
  std::array<std::uint8_t, kMaxLetters> symbols_{};
  std::array<std::uint8_t, kMaxLetters + 1> offsets_{};
  // Two caches that Open() fills: LetterOf() for each character below 128, and
  // for each letter, one more than the index of the first state's edge for that
  // letter, or 0 if there is none.
  std::array<std::uint8_t, 128> plain_{};
  std::array<std::uint8_t, 256> first_{};
};

}  // namespace bn::layout
