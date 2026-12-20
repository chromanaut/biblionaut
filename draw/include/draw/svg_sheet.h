#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace bn::draw {

// What a style sheet contained that the sheet reader did not parse. Dropped()
// has one bit for each kind that the sheet reader encountered.
enum class SvgSheetDropped : std::uint8_t {
  kSelector = 1U << 0U,  // A selector other than a class or an element's name: its rule is skipped.
  kAtRule = 1U << 1U,    // An `@` rule, such as `@media` or `@import`: skipped, with its block.
  kTooLong = 1U << 2U,   // Selectors, or a declaration, too long to hold: that rule, or that declaration, is skipped.
  kUnended = 1U << 3U,   // The sheet ended inside a rule, a comment or a string: what was not finished is lost.
};

// What a selector matches.
struct SvgSelector {
  enum class Kind : std::uint8_t {
    kClass,    // `.name`: an element with `name` among its classes.
    kElement,  // `name`: an element of that name.
  };

  Kind kind = Kind::kClass;
  std::string_view name;
};

// One item that SvgSheetReader reports from a style sheet.
struct SvgSheetToken {
  enum class Kind : std::uint8_t {
    kNone,         // Nothing yet: the text ran out.
    kSelector,     // A rule begins, or continues, with this selector. Every selector of a rule comes before any
                   // of its declarations.
    kDeclaration,  // The rule sets `property` to `value`.
    kRuleEnd,      // The rule is over.
  };

  Kind kind = Kind::kNone;
  SvgSelector selector;
  // In lowercase, because CSS treats a property's name the same in any case.
  std::string_view property;
  // As written, `!important` included, but without the whitespace around it.
  std::string_view value;
};

// Tracks a quoted string across pieces of a style sheet or a style attribute.
class SvgCssString {
 public:
  bool Open() const noexcept { return quote_ != 0; }
  // True for a byte in the string, including the quotes at either end.
  bool Take(char c) noexcept;

 private:
  char quote_ = 0;
  bool escaped_ = false;
};

// Parses the text of an SVG file's own style sheet, the contents of a
// `<style>` element: as much of CSS as the drawings in books use.
//
// In every sheet inside a drawing in the books, every selector is a class,
// `.st0`, or an element's name, `path`, and the sheets set only a handful of
// properties. So this reader parses rules whose selectors are each one of
// those, and reports the declarations of each rule as they are written. The
// caller decides which of them matter and what they mean. The sheet reader
// skips a whole rule that has any other selector, as CSS skips a rule with a
// selector it does not understand, and it skips an `@` rule too. Dropped()
// reports what it skipped.
//
// The text arrives in pieces of any size, split anywhere. The sheet reader
// skips comments, and also the `<!--` and `-->` that a sheet may be written
// inside. A comment between words keeps them separate. A value may contain
// strings and brackets, and a semicolon inside either does not end the value.
//
// The sheet reader reports one item per call, and holds no more of the sheet
// than one rule's selectors and one declaration: kLongestSelectors bytes, and
// kLongestProperty and kLongestValue. Whatever the text, reading ends with a
// report of what the sheet reader dropped. The object is 288 bytes on the
// device.
class SvgSheetReader {
 public:
  // The most bytes of selectors before a rule's `{`, of a property's name,
  // and of a value. The sheet reader skips a rule or a declaration that is
  // longer.
  static constexpr std::size_t kLongestSelectors = 128;
  static constexpr std::size_t kLongestProperty = 32;
  static constexpr std::size_t kLongestValue = 80;

  // Consumes text from the front of `text` until it has an item to report,
  // and returns the item in `token`. Returns how many bytes it consumed, which
  // may be none when it still has an item to report from text it consumed
  // before. Call it until the text is used up and `token` holds nothing.
  [[nodiscard]] std::size_t Next(std::string_view text, SvgSheetToken& token) noexcept;

  // Signals the end of the sheet, and drops anything begun and not finished.
  void Finish() noexcept;

  // One bit of SvgSheetDropped for each kind of content the sheet reader
  // skipped.
  std::uint8_t Dropped() const noexcept { return dropped_; }

 private:
  enum class State : std::uint8_t {
    kSelectors,  // Before a rule's `{`.
    kTelling,    // Reporting the selectors of a rule whose `{` has arrived.
    kProperty,   // Inside a rule, reading a property's name.
    kValue,      // After its colon.
    kSkipping,   // Skipping a block, or a statement up to its `;`.
  };

  // Handles one byte, and returns true if there is an item to report. Take()
  // handles comments, and passes everything else to Byte().
  bool Take(char c, SvgSheetToken& token) noexcept;
  bool Byte(char c, SvgSheetToken& token) noexcept;
  // Parses the selectors before a `{`. Returns true if it can parse every one.
  bool ReadSelectors() noexcept;
  bool NextSelector(SvgSheetToken& token) noexcept;
  bool EndDeclaration(SvgSheetToken& token) noexcept;
  // Skips a block, `depth` deep, and then reads selectors again.
  void Skip(std::uint32_t depth) noexcept;

  State state_ = State::kSelectors;
  State resume_ = State::kSelectors;  // The state to return to after skipping.
  std::uint8_t dropped_ = 0;
  // Whether the sheet reader is in a comment or a string, and the byte just
  // before, which may begin or end a comment.
  bool inComment_ = false;
  bool afterComment_ = false;  // Keep adjacent tokens separate.
  bool propertyEnded_ = false;
  bool splitProperty_ = false;
  bool afterSlash_ = false;  // A `/` that may begin a comment, held back.
  bool afterStar_ = false;   // A `*` in a comment that may end it.
  SvgCssString string_;
  std::uint32_t depth_ = 0;  // Blocks open while skipping.
  std::uint8_t brackets_ = 0;
  bool ruleEnded_ = false;  // The `}` of a rule has arrived, and the sheet reader has yet to report the rule's end.

  std::array<char, kLongestSelectors> selectors_{};
  std::size_t selectorsSize_ = 0;
  bool selectorsTooLong_ = false;
  std::size_t telling_ = 0;     // Where the next selector to report begins,
  std::size_t tellingEnd_ = 0;  // and where the selectors end.

  std::array<char, kLongestProperty> property_{};
  std::size_t propertySize_ = 0;
  std::array<char, kLongestValue> value_{};
  std::size_t valueSize_ = 0;
  bool declarationTooLong_ = false;
};

}  // namespace bn::draw
