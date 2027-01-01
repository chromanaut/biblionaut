#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "draw/svg_declarations.h"

namespace bn::draw {

// The parts of a style sheet that the sheet reader skips. Dropped() has one bit
// for each kind that the sheet contained.
enum class SvgSheetDropped : std::uint8_t {
  kSelector = 1U << 0U,  // A rule with a selector other than a class or an element's name.
  kAtRule = 1U << 1U,    // An `@` rule, such as `@media` or `@import`, with its block.
  kTooLong = 1U << 2U,   // A rule whose selectors, or a declaration whose name or value, are too long.
  kUnended = 1U << 3U,   // The unfinished part of a sheet that ended inside a rule, a comment, or a string.
};

// A selector, which matches elements by class or by name.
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
    kNone,         // No item: the text ran out.
    kSelector,     // A selector of a rule. All of a rule's selectors come before its declarations.
    kDeclaration,  // The rule sets `property` to `value`.
    kRuleEnd,      // The rule ends.
  };

  Kind kind = Kind::kNone;
  SvgSelector selector;
  // In lowercase, because CSS ignores the case of a property's name.
  std::string_view property;
  // The value as written, including any `!important`, but without comments or
  // surrounding white space.
  std::string_view value;
};

// Parses the style sheet in an SVG file's `<style>` element, which the caller
// supplies in pieces of any size, split anywhere. docs/svg.md (Style sheets)
// describes the part of CSS that it supports.
//
// Next() reports one item per call: each selector of a rule, each declaration
// as written, and the end of the rule. The caller decides which declarations
// matter and what they mean. The sheet reader skips a rule that it does not
// support, and Dropped() returns the kinds of text that it skipped. No text
// makes it fail.
//
// The sheet reader holds the selectors of one rule and one declaration.
class SvgSheetReader {
 public:
  // The most bytes of selectors before a rule's `{`. SvgDeclarationReader
  // limits a declaration.
  static constexpr std::size_t kLongestSelectors = 128;

  // Parses `text` up to the next item, stores the item in `token`, and returns
  // the number of bytes consumed. That can be 0, because one byte can complete
  // several items. Call this until it has consumed the text and `token` is
  // kNone.
  [[nodiscard]] std::size_t Next(std::string_view text, SvgSheetToken& token) noexcept;

  // Ends the sheet, and drops an unfinished rule.
  void Finish() noexcept;

  // Returns one bit of SvgSheetDropped for each kind of text that the sheet
  // reader skipped.
  std::uint8_t Dropped() const noexcept { return dropped_; }

 private:
  enum class State : std::uint8_t {
    kSelectors,     // Before a rule's `{`.
    kTelling,       // Reporting the selectors of a rule whose `{` has arrived.
    kDeclarations,  // Inside a rule.
    kSkipping,      // Skipping the block of a rule.
  };

  // Each function handles one byte, and returns whether `token` has an item to
  // report. Take() calls TakeInRule() for a byte inside a rule. For any other
  // byte, it removes comments and then calls Byte().
  bool Take(char c, SvgSheetToken& token) noexcept;
  bool Byte(char c, SvgSheetToken& token) noexcept;
  bool TakeInRule(char c, SvgSheetToken& token) noexcept;
  // Checks the selectors before a `{`. Returns whether the reader supports all
  // of them.
  bool ReadSelectors() noexcept;
  bool NextSelector(SvgSheetToken& token) noexcept;
  // Reports a declaration, unless it is too long.
  bool Report(const SvgDeclaration& declaration, SvgSheetToken& token) noexcept;
  // Discards the text before a rule's `{`.
  void ClearSelectors() noexcept;

  State state_ = State::kSelectors;
  std::uint8_t dropped_ = 0;
  // Track the comments and strings outside a rule's declarations.
  // `declarations_` tracks those inside.
  SvgCssComments comments_;
  SvgCssString string_;
  std::uint32_t blocks_ = 0;  // The number of open blocks in kSkipping.
  bool ruleEnded_ = false;    // Whether the next call must report the end of the rule.

  std::array<char, kLongestSelectors> selectors_{};
  std::size_t selectorsSize_ = 0;
  bool selectorsTooLong_ = false;
  std::size_t telling_ = 0;     // The position of the next selector to report.
  std::size_t tellingEnd_ = 0;  // The end of the selectors.

  SvgDeclarationReader declarations_;
  SvgDeclarationReader::Room value_{};
};

}  // namespace bn::draw
