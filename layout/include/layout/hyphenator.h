#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

// Finding where a word may be broken across two lines.
//
// The method is Liang's, the one TeX uses (Franklin Mark Liang, "Word
// Hy-phen-a-tion by Com-put-er", 1983). A language is a set of patterns:
// short runs of letters with a number at each position between them, such as
// hy3ph or 1tio. The hyphenator puts a mark for each end of a word around
// the word, and lays over the word every pattern that occurs anywhere in it.
// Each position between two letters receives the largest number that any
// pattern puts there, and the word may be broken where that number is odd.
// So one pattern can allow a break, and a longer one can forbid it again.
//
// This code reads the patterns as a table, which the bn-hyphen tool builds
// from a language's patterns. The hyphenator reads the table in place,
// wherever its bytes are: it copies nothing out of it and allocates nothing.
// The table names its language with a tag (Language()). The hyphenator does
// not trust the table. Whatever its bytes are, the hyphenator finds the places
// in a word within a bound that the table itself states (MostWorkFor()), and
// reads nothing outside the table.
//
// The table, whose numbers are little-endian:
//
//   header, 16 bytes:
//     "BNHY"
//     version         2
//     left            the fewest letters before a break
//     right           the fewest letters after a break
//     deepest         the most letters in a pattern, counting a word's ends
//     letters   (2)   how many entries the letter list has
//     edges     (2)   how many edges there are
//     values    (2)   how many bytes of values there are
//     widest          the most edges that leave one state
//     language        how many bytes the language's tag has, up to
//                     kMaxLanguageBytes
//   the language's tag, in BCP 47 form (`de-1996`): bytes that are only
//     ever compared, whatever they are
//   the letter list, 4 bytes per entry, in order of code point:
//     code point (3)  a character that counts as a letter
//     letter          which letter: 1 to 254. Uppercase letters have their
//                     own entries, which name the same letter as their
//                     lowercase forms.
//   the edges, 5 bytes each. The patterns form a trie, read one letter at a
//   time from a pattern's first letter; bn-hyphen stores identical branches
//   once. A state is a run of edges, and the first state begins at edge 0:
//     letter          the letter this edge is taken on; 0 is a word's end
//     next      (2)   the edge where the state it leads to begins; 0xFFFF
//                     if no pattern continues from here
//     value     (2)   bit 15: this is the last edge of its state. The rest:
//                     0 if no pattern ends with this edge; otherwise one
//                     more than where its numbers begin among the values
//   The hyphenator walks a state's edges in order, up to the one marked
//   last and no further than `widest` of them, and follows the first
//   edge on the wanted letter. It does so for a table whose states are not
//   what bn-hyphen would write, and in the first state as in any other.
//   the values. A pattern's numbers, leaving out the positions whose number
//   is zero:
//     count           how many there are
//     count times:
//       back          how many letters back from the pattern's end the
//                     position is
//       number        1 to 15

namespace bn::layout {

// The result of opening a table.
enum class HyphenStatus : std::uint8_t {
  kOk = 0,
  kNotOpen,       // Open() has not been called.
  kBadTable,      // The bytes are not a table.
  kOtherVersion,  // They begin like a table in another version of the format.
};

// The name of a status, for diagnostics: "ok", "not open", ...
const char* HyphenStatusName(HyphenStatus status) noexcept;

// Finds the places where a word may be broken, using one language's table.
//
// Used by one task.
class Hyphenator final {
 public:
  // The longest word the hyphenator looks at, in characters. It returns no
  // places for a longer one.
  static constexpr std::size_t kMaxLetters = 63;
  // The most entries a table's letter list may have, and the most letters a
  // pattern may have: the hyphenator rejects a table that states more.
  static constexpr std::size_t kMaxListed = 1024;
  static constexpr std::size_t kMaxDeepest = kMaxLetters + 2;
  // The longest language tag a table may have.
  static constexpr std::size_t kMaxLanguageBytes = 32;

  Hyphenator() noexcept = default;

  // Opens `table` as the language's patterns. The hyphenator uses the bytes
  // where they lie, and they must stay there for as long as the caller looks
  // up words. Open() reads the letter list once and the edges of the
  // first state, and reads nothing else of the table. It caches which letter
  // each character below 128 is, and which edge of the first state is taken
  // on each letter, since Find() needs those at every letter of every word.
  [[nodiscard]] HyphenStatus Open(std::span<const std::uint8_t> table) noexcept;

  HyphenStatus Status() const noexcept { return status_; }
  // The bytes passed to Open(), or none if no table is open.
  std::span<const std::uint8_t> Table() const noexcept { return table_; }

  // The tag of the open table's language, where it lies in the table. Empty
  // if no table is open, or if the table names no language.
  std::string_view Language() const noexcept;

  // Finds where `word` may be broken. `word` is UTF-8: a run of characters
  // with no space in it. Writes each place to `places` as the number of
  // bytes of the word that come before the break, smallest first, and
  // returns how many it wrote. kMaxLetters places are always enough room.
  // With room for fewer, it writes the first ones.
  //
  // Uppercase letters count as their lowercase forms. A character that the
  // language has no letter for divides the word: the hyphenator treats each
  // side as a word of its own, and puts no break next to the character. The
  // same goes for bytes that are not UTF-8. Without a table there are no
  // places.
  std::size_t Find(std::string_view word, std::span<std::uint8_t> places) noexcept;

  // The fewest letters this language leaves before a break, and after one.
  std::uint8_t LeftMin() const noexcept { return leftMin_; }
  std::uint8_t RightMin() const noexcept { return rightMin_; }

  // The most work Find() does for a word of `letters` characters, with the
  // open table, whatever the word and whatever else the table holds. Work
  // is counted in edges examined and numbers laid over the word. Find()
  // starts from each of the word's letters, and from each end of each
  // stretch of letters. From each start it goes no further than the longest
  // pattern, and at each step it examines no more edges than leave one
  // state and no more numbers than a pattern has places. (It finds the
  // first state's edge in one lookup, because Open() cached it.) Finding
  // which letter a character is takes ten steps at most, and is not counted.
  std::uint32_t MostWorkFor(std::size_t letters) const noexcept;
  // The work the last Find() did, counted the same way.
  std::uint32_t LastWork() const noexcept { return work_; }

 private:
  // Treats one stretch of letters as a word: symbols_[first] up to, but not
  // including, symbols_[end]. Returns the count of places, including the
  // ones it adds.
  std::size_t FindIn(std::size_t first, std::size_t end, std::span<std::uint8_t> places, std::size_t count) noexcept;
  // Lays over `levels` the numbers of the pattern that ends `length`
  // symbols after position `from`, if they are where `value` indicates.
  void Apply(std::uint16_t value, std::size_t from, std::size_t length, std::span<std::uint8_t> levels) noexcept;
  std::uint8_t LetterOf(std::uint32_t codePoint) const noexcept;

  HyphenStatus status_ = HyphenStatus::kNotOpen;
  std::span<const std::uint8_t> table_;   // The whole table,
  std::span<const std::uint8_t> listed_;  // the letter list,
  std::span<const std::uint8_t> edges_;   // the edges,
  std::span<const std::uint8_t> values_;  // and the values, each where it lies in the table.
  std::uint8_t leftMin_ = 0;
  std::uint8_t rightMin_ = 0;
  std::uint8_t deepest_ = 0;
  std::uint8_t widest_ = 0;
  std::uint32_t work_ = 0;

  // The word being looked at: which letter each character is, and how many
  // bytes of the word come before it.
  std::array<std::uint8_t, kMaxLetters> symbols_{};
  std::array<std::uint8_t, kMaxLetters + 1> offsets_{};
  // Cached from the table when it is opened: which letter each character
  // below 128 is, as LetterOf() finds it, and for each letter, one more than
  // the index of the edge of the first state taken on it, or 0 if none is.
  std::array<std::uint8_t, 128> plain_{};
  std::array<std::uint8_t, 256> first_{};
};

}  // namespace bn::layout
