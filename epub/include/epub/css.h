#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "core/byte_source.h"

// Parses CSS: a book's style sheets, the `<style>` elements of its documents,
// and the `style` attributes of their elements.
//
// CssReader reads a sheet from a ByteSource in steps, and never holds the whole
// sheet in memory. It reports each selector, declaration, and `@import` to a
// CssHandler. It does not decide which rules apply to an element: CssCascade
// does (epub/css_rules.h).
//
// CssReader supports only a part of CSS: the selectors that CssSelector can
// hold, the properties of CssProperty, and the `@media` blocks that
// CssMediaApplies() accepts. It reports what it skips (CssDropped).
// docs/css.md describes what it supports.
//
// An error in a sheet never stops CssReader. It drops what it cannot parse, and
// continues to the end of the sheet. It treats text as UTF-8.

namespace bn::epub {

// The properties that a rule can set, with the values that CssReader reports
// for each. Every property can also be `inherit` or `initial`.
enum class CssProperty : std::uint8_t {
  kFontStyle,       // normal, italic, oblique
  kFontWeight,      // normal, bold, bolder, lighter, or a number from 1 to 1000
  kFontVariant,     // normal, small-caps
  kFontFamily,      // a list of names: see CssValue::families
  kFontSize,        // a length, or one of the sizes by name
  kLineHeight,      // normal, a length, or a plain number
  kTextAlign,       // left, right, center, justify, start, end
  kTextIndent,      // a length
  kTextDecoration,  // none, underline, line-through, overline
  kVerticalAlign,   // baseline, sub, super, top, bottom, middle, text-top, text-bottom, or a length
  kMarginTop,       // a length, or auto
  kMarginRight,
  kMarginBottom,
  kMarginLeft,
  kPaddingTop,  // a length
  kPaddingRight,
  kPaddingBottom,
  kPaddingLeft,
  kDisplay,      // block, inline, inline-block, list-item, none
  kFloat,        // left, right, none
  kBreakBefore,  // auto, always, avoid
  kBreakAfter,
  kBreakInside,  // auto, avoid
  kWidth,        // a length, or auto
  kHeight,
  // The marker of a list item: none, disc, circle, square, decimal,
  // decimal-leading-zero, lower-alpha, upper-alpha, lower-roman, upper-roman.
  kListStyleType,
  // The style of the line along the top and the bottom of a box: none, hidden,
  // solid, dotted, dashed, double, groove, ridge, inset, outset.
  kBorderTopStyle,
  kBorderBottomStyle,
  // The width of that line: a length, never a percentage. CssReader reports
  // `thin`, `medium`, and `thick` as 1, 3, and 5 pixels, as CSS defines them.
  kBorderTopWidth,
  kBorderBottomWidth,
  // The style of figures: oldstyle-nums, or normal for every other valid value.
  // `font` and `font-variant` also set it, because CSS makes it part of both.
  kFontVariantNumeric,
  // The quotation marks that open-quote and close-quote generate: none, or auto
  // for the marks of the element's language.
  kQuotes,
  // normal, nowrap, pre, pre-wrap, pre-line, break-spaces
  kWhiteSpace,
  // static, relative, absolute, fixed, sticky
  kPosition,
  kTop,  // a length, or auto
  kBottom,
  kLeft,  // A large negative offset can place fallback text off the page.
  // none, capitalize, uppercase, lowercase
  kTextTransform,
  // The space added after each character: normal, or a length, which may be
  // negative.
  kLetterSpacing,
  // visible, hidden, collapse
  kVisibility,
  // A plain number: 0 if the value is 0 or less, and 1 for any other value,
  // because only an opacity of 0 hides the element.
  kOpacity,
  // The content that a `::before` or an `::after` generates: none, normal,
  // open-quote, close-quote, no-open-quote, or no-close-quote. CssReader reports
  // an empty string as none. CssCascade returns this property as one of the next
  // two.
  kContent,
  // The `content` of the element's `::before` and of its `::after`. Only
  // CssCascade sets these, and CssReader never reports them.
  kBeforeContent,
  kAfterContent,
};

// The number of properties. CssStyle (epub/css_rules.h) has a 64-bit set with a
// bit for each property.
inline constexpr std::size_t kCssProperties = std::size_t{std::to_underlying(CssProperty::kAfterContent)} + 1;

// Returns the name of a property in CSS, such as "font-style", or
// "::before content" and "::after content" for the two that only CssCascade
// sets.
const char* CssPropertyName(CssProperty property) noexcept;

// The keywords that a value can be.
enum class CssKeyword : std::uint8_t {
  kNone = 0,
  kInherit,  // Also for `unset`, which means `inherit` for a property that inherits.
  kInitial,
  kNormal,
  kAuto,
  kItalic,
  kOblique,
  kBold,
  kBolder,
  kLighter,
  kSmallCaps,
  kLeft,
  kRight,
  kCenter,
  kJustify,
  kStart,
  kEnd,
  kUnderline,
  kLineThrough,
  kOverline,
  kBaseline,
  kSub,
  kSuper,
  kTop,
  kBottom,
  kMiddle,
  kTextTop,
  kTextBottom,
  kBlock,
  kInline,
  kInlineBlock,
  kListItem,
  kAlways,
  kAvoid,
  kXxSmall,
  kXSmall,
  kSmall,
  kMedium,
  kLarge,
  kXLarge,
  kXxLarge,
  kSmaller,
  kLarger,
  kDisc,
  kCircle,
  kSquare,
  kDecimal,
  kDecimalLeadingZero,
  kLowerAlpha,  // Also for `lower-latin`, which uses the same letters.
  kUpperAlpha,  // Also for `upper-latin`.
  kLowerRoman,
  kUpperRoman,
  kHidden,
  kSolid,
  kDotted,
  kDashed,
  kDouble,
  kGroove,
  kRidge,
  kInset,
  kOutset,
  kOldstyleNums,
  kOpenQuote,
  kCloseQuote,
  kNoOpenQuote,
  kNoCloseQuote,
  kNowrap,
  kPre,
  kPreWrap,
  kPreLine,
  kBreakSpaces,
  kStatic,
  kRelative,
  kAbsolute,
  kFixed,
  kSticky,
  kCapitalize,
  kUppercase,
  kLowercase,
  kVisible,
  kCollapse,
};

// The number of keywords.
inline constexpr std::size_t kCssKeywords = std::size_t{std::to_underlying(CssKeyword::kCollapse)} + 1;

// Returns the keyword in CSS, such as "small-caps" ("none" for kNone).
const char* CssKeywordName(CssKeyword keyword) noexcept;

// The unit of a number in a value.
enum class CssUnit : std::uint8_t {
  kNumber,   // No unit: a line height of 1.5, a weight of 700.
  kPx,       // CSS pixels. CssReader converts pt, pc, in, cm, mm, and Q to pixels.
  kEm,       // The font size. CssReader converts `ex` and `ch` to half an em.
  kRem,      // The font size of the document's root element.
  kPercent,  // Each property defines what the percentage refers to.
};

// Returns "", "px", "em", "rem", or "%".
const char* CssUnitName(CssUnit unit) noexcept;

// The family class of a font-family value: the kind of typeface that the value
// requests (CssClassOfFamilies()).
enum class CssFamilyClass : std::uint8_t {
  kUnset = 0,  // The book names no family. CssClassOfFamilies() never returns this.
  kSerif,
  kSans,
  kMono,
  kScript,  // Handwriting, or a typeface that imitates it.
  kOther,   // A family of another kind, or an unknown family.
};

inline constexpr std::size_t kCssFamilyClasses = std::size_t{std::to_underlying(CssFamilyClass::kOther)} + 1;

// Returns "unset", "serif", "sans", "mono", "script", or "other".
const char* CssFamilyClassName(CssFamilyClass familyClass) noexcept;

// The value of a declaration: a keyword, a length, or a list of font families.
struct CssValue {
  enum class Kind : std::uint8_t { kKeyword, kLength, kFamilies };

  // For kFamilies: the names as the sheet wrote them, with their commas and
  // quotes. CssNextFamily() separates them. Valid only during the handler call.
  // Empty in a value from CssCascade, which keeps only the class and the key.
  std::string_view families;
  // For kLength: the length in thousandths of `unit`, so 1.5em is 1500 of kEm.
  // Its magnitude is at most kCssMaxNumber.
  // For kFamilies: the CssFamilyKey() of the names.
  std::int32_t number = 0;
  Kind kind = Kind::kKeyword;
  CssKeyword keyword = CssKeyword::kNone;  // For kKeyword.
  CssUnit unit = CssUnit::kNumber;
  // For kFamilies: the family class of the names, never kUnset.
  CssFamilyClass familyClass = CssFamilyClass::kUnset;
};
// The order of the members leaves no padding, so the struct has 16 bytes where a
// pointer has four.
static_assert(sizeof(CssValue) == sizeof(std::string_view) + 8);

// The largest magnitude of a number in a value, in thousandths. CssReader clamps
// larger numbers to it.
inline constexpr std::int32_t kCssMaxNumber = 100'000'000;

// One property that a declaration sets, and its value.
struct CssDeclaration {
  CssProperty property = CssProperty::kFontStyle;
  CssValue value;
  bool important = false;  // Whether the declaration has `!important`.
};

// The relation of one part of a selector to the previous part.
enum class CssCombinator : std::uint8_t {
  kFirst,       // This is the first part.
  kDescendant,  // "a b": b is inside a, at any depth.
  kChild,       // "a > b": b is a child of a.
  kAdjacent,    // "a + b": b is the next sibling of a.
};

// The test that a selector makes of an attribute's value.
enum class CssAttributeTest : std::uint8_t {
  kPresent,   // "[a]": the element has the attribute, with any value.
  kEquals,    // "[a=v]": the value is v.
  kWord,      // "[a~=v]": one of the value's space-separated words is v.
  kDash,      // "[a|=v]": the value is v, or begins with v and a `-`.
  kBegins,    // "[a^=v]": the value begins with v.
  kEnds,      // "[a$=v]": the value ends with v.
  kContains,  // "[a*=v]": the value contains v.
};

// Returns "", "=", "~=", "|=", "^=", "$=", or "*=".
const char* CssAttributeTestName(CssAttributeTest test) noexcept;

// One test of an attribute in a part of a selector.
struct CssAttribute {
  // The attribute's name in lowercase, with its prefix as a document writes it:
  // `epub|type` in a sheet is "epub:type" here. XmlParser reports names in the
  // same form. CssReader ignores the sheet's `@namespace` rules.
  std::string_view name;
  // The value to compare with, without quotes and escapes. Empty for kPresent.
  // If it is empty for kWord, kBegins, kEnds, or kContains, the test matches
  // nothing, as CSS specifies.
  std::string_view value;
  CssAttributeTest test = CssAttributeTest::kPresent;
  // "[*|type]": the attribute's name may have any prefix, or none.
  bool anyPrefix = false;
  // "[a=v i]": the comparison ignores the case of ASCII letters.
  bool anyCase = false;
};

// One part of a selector: the conditions that one element must meet.
struct CssCompound {
  CssCombinator combinator = CssCombinator::kFirst;
  std::string_view element;                   // The element's name, in lowercase. Empty for any element.
  std::string_view id;                        // The element's ID. Empty for any ID, or none.
  std::span<const std::string_view> classes;  // The element must have all of these classes.
  std::span<const CssAttribute> attributes;   // The element must pass all of these tests.
  bool firstChild = false;                    // `:first-child`: the element is the first in its parent.
};

// The pseudo-element at the end of a selector: the part of the element that the
// rule styles.
enum class CssPseudoElement : std::uint8_t {
  kNone,         // The element itself.
  kFirstLetter,  // `::first-letter`
  kBefore,       // `::before`: the text that CSS generates before the content.
  kAfter,        // `::after`: the text that CSS generates after the content.
};

// Returns "", "::first-letter", "::before", or "::after".
const char* CssPseudoElementName(CssPseudoElement pseudoElement) noexcept;

// One selector. Its parts are in the order in which the sheet wrote them, so the
// last one describes the element that the rule styles. Its text is valid only
// during the handler call.
struct CssSelector {
  std::span<const CssCompound> compounds;
  CssPseudoElement pseudoElement = CssPseudoElement::kNone;
  // The specificity. The higher of two values wins. Its three low bytes count,
  // from the most significant: IDs; classes, attribute tests, `:link`, and
  // `:first-child`; and element names and the pseudo-element.
  std::uint32_t specificity = 0;
};

// The kinds of item that CssReader skips, and the text that OnDropped()
// receives for each.
enum class CssDropped : std::uint8_t {
  kSelectorAttribute,      // A selector with an invalid attribute test. The text is the selector.
  kSelectorPseudoClass,    // A selector with an unsupported pseudo-class. The text is the pseudo-class.
  kSelectorPseudoElement,  // A selector with an unsupported pseudo-element. The text is the pseudo-element.
  kSelectorCombinator,     // A selector with `~`. The text is the selector.
  kSelectorOther,          // Any other invalid or unsupported selector, or one over a limit. The text is the selector.
  kRule,                   // A rule with no selector left. The text is empty.
  kProperty,               // A declaration of an unsupported property. The text is the property's name.
  kValue,                  // A declaration with an unsupported or invalid value. The text is the declaration.
  kDeclaration,            // Text in a rule that is not a declaration. The text is that text.
  kAtRule,                 // An at-rule that CssReader skips. The text is its name, without the @.
  kMedia,                  // An `@media` block that CssMediaApplies() rejects. The text is the media query.
  kTooLong,                // A selector list, an at-rule, or a declaration that is too long. The text is its start.
};
inline constexpr std::size_t kCssDroppedKinds = 12;

// Returns the name of a kind, such as "attribute selector".
const char* CssDroppedName(CssDropped dropped) noexcept;

// Receives what CssReader finds in a sheet. The views that it receives are valid
// only during the call.
class CssHandler {
 public:
  // Begins a rule. CssReader then reports the rule's selectors, its
  // declarations, and OnRuleEnd(). It does not report a rule if it dropped all
  // of the rule's selectors.
  virtual void OnRuleBegin() noexcept = 0;
  virtual void OnSelector(const CssSelector& selector) noexcept = 0;
  // Receives one property. CssReader expands a shorthand, such as `margin`, and
  // calls this for each property in it. ReadCssDeclarations() makes only these
  // calls and OnDropped(), because a `style` attribute has no rule.
  virtual void OnDeclaration(const CssDeclaration& declaration) noexcept = 0;
  virtual void OnRuleEnd() noexcept = 0;

  // Return true from OnFontFaceBegin() to receive the descriptors of an
  // `@font-face` rule. Otherwise CssReader skips the rule. A malformed or
  // oversized descriptor arrives as two empty views, so that the handler can
  // reject the whole rule.
  virtual bool OnFontFaceBegin() noexcept { return false; }
  virtual void OnFontDescriptor(std::string_view, std::string_view) noexcept {}
  virtual void OnFontFaceEnd() noexcept {}

  // Receives the URL of an `@import` as the sheet wrote it, relative to this
  // sheet. The rules of the imported sheet come before the rules of this sheet.
  virtual void OnImport(std::string_view url) noexcept = 0;

  // Reports an item that CssReader skipped. CssDropped describes `text`.
  virtual void OnDropped(CssDropped dropped, std::string_view text) noexcept = 0;

 protected:
  ~CssHandler() = default;  // Nothing destroys a handler through this interface.
};

// The state of a CssReader.
enum class CssStatus : std::uint8_t {
  kOk = 0,        // No failure so far. See CssReader::Finished() for the end of the sheet.
  kNotStarted,    // The caller has not called Begin().
  kSourceFailed,  // The ByteSource failed.
};

// Returns "ok", "not started", or "source failed".
const char* CssStatusName(CssStatus status) noexcept;

// Reads one sheet after another. Call Begin(), and then Step() until it returns
// false, or call Read() to do both. CssReader allocates nothing: the object is
// less than 2 KB, and holds the selector list or the declaration that it is
// reading.
//
// Used by one task at a time.
class CssReader {
 public:
  // The most bytes that a Step() reads.
  static constexpr std::size_t kChunkBytes = 1024;
  // The longest selector list or at-rule, up to its `{` or `;`, and the longest
  // declaration, in bytes. CssReader drops a longer one.
  static constexpr std::size_t kMaxPrelude = 1024;
  static constexpr std::size_t kMaxDeclaration = 512;
  // The most parts in a selector, and the most classes and attribute tests in
  // all of its parts together. CssReader drops a selector with more.
  static constexpr std::size_t kMaxCompounds = 8;
  static constexpr std::size_t kMaxClasses = 12;
  static constexpr std::size_t kMaxAttributes = 8;

  CssReader() noexcept = default;

  CssReader(const CssReader&) = delete;
  CssReader& operator=(const CssReader&) = delete;
  ~CssReader() = default;

  // Prepares to read a sheet. `source` and `handler` must stay alive until the
  // last Step(). Reads nothing yet.
  void Begin(core::ByteSource& source, CssHandler& handler) noexcept;

  // Reads and parses at most kChunkBytes. Returns false at the end of the sheet
  // or if the source fails: Status() distinguishes the two.
  [[nodiscard]] bool Step() noexcept;

  // Calls Begin(), and then Step() until the end.
  CssStatus Read(core::ByteSource& source, CssHandler& handler) noexcept;

  CssStatus Status() const noexcept { return status_; }
  // Returns whether CssReader has read the sheet to its end.
  bool Finished() const noexcept { return finished_; }

  // The number of rules that CssReader reported in this sheet, and the number
  // of OnDeclaration() calls for them.
  std::uint32_t Rules() const noexcept { return rules_; }
  std::uint32_t Declarations() const noexcept { return declarations_; }
  // The number of items of a kind that CssReader skipped in this sheet.
  std::uint32_t Dropped(CssDropped dropped) const noexcept { return dropped_[std::to_underlying(dropped)]; }

 private:
  // The part of the sheet that CssReader is in.
  enum class Place : std::uint8_t {
    kPrelude,       // Before a rule's `{`, or in an at-rule before its `;` or `{`.
    kFontFace,      // In an `@font-face` block that the handler accepted.
    kDeclarations,  // In a rule's block.
    kSkippedBlock,  // In a block that CssReader skips.
  };

  void Take(char ch) noexcept;
  // Processes a byte that is not part of a comment.
  void TakeText(char ch) noexcept;
  void TakePrelude(char ch) noexcept;
  void TakeDeclarations(char ch) noexcept;
  void TakeSkipped(char ch) noexcept;
  // Ends the prelude: at a `{` if `block`, and otherwise at a `;` or the end of
  // the sheet.
  void EndPrelude(bool block) noexcept;
  // Returns whether the prelude so far is an at-rule.
  bool IsAtRule() noexcept;
  void EndAtRule(std::span<char> text, bool block) noexcept;
  void BeginRule(std::span<char> selectors) noexcept;
  void EndDeclaration() noexcept;
  void EndRule() noexcept;
  void SkipBlock() noexcept;
  void Drop(CssDropped dropped, std::string_view text) noexcept;
  // Adds a byte to `text_`, or sets `tooLong_` if `text_` is full.
  void Keep(char ch) noexcept;
  void ClearText() noexcept;
  // Ends the sheet, and the rule or the at-rule that is still open.
  void End() noexcept;

  core::ByteSource* source_ = nullptr;
  CssHandler* handler_ = nullptr;
  CssStatus status_ = CssStatus::kNotStarted;
  bool finished_ = false;

  Place place_ = Place::kPrelude;
  bool inComment_ = false;
  bool slash_ = false;            // The last byte was a `/` that may open a comment. TakeText() has not received it.
  bool star_ = false;             // In a comment, the last byte was a `*`.
  char quote_ = 0;                // The opening quote of the current string, or 0 outside strings.
  bool escaped_ = false;          // The last byte was a backslash that escapes the next byte.
  bool ruleTold_ = false;         // CssReader reported the current rule.
  std::uint32_t skipDepth_ = 0;   // The number of open blocks, in a block that CssReader skips.
  std::uint32_t mediaDepth_ = 0;  // The number of open `@media` blocks that CssReader reads.
  std::uint32_t parens_ = 0;      // The number of open parentheses and square brackets in `text_`.
  std::uint32_t braces_ = 0;      // The number of open braces in the current declaration.

  std::uint32_t rules_ = 0;
  std::uint32_t declarations_ = 0;
  std::array<std::uint32_t, kCssDroppedKinds> dropped_{};

  // The current prelude or declaration.
  std::size_t length_ = 0;
  bool tooLong_ = false;
  std::array<char, kMaxPrelude> text_{};
};

// Reads the declarations of a `style` attribute, and reports them to `handler`.
// A declaration with a comment inside or beside it can be at most
// CssReader::kMaxDeclaration bytes long without the comment. Any other
// declaration can have any length.
void ReadCssDeclarations(std::string_view text, CssHandler& handler) noexcept;

// Returns whether a media query is for a reading device: an empty query, `all`,
// `screen`, or `not` with any other device. Returns false for a query with a
// condition in parentheses. A list applies if any query in it does.
bool CssMediaApplies(std::string_view query) noexcept;

// Returns a hash of the first name in a font-family value, by which the book
// viewer finds the book's own font. Two names can have the same key. Returns 0
// for `serif`, `sans-serif`, `monospace`, `cursive`, `fantasy`, and `system-ui`,
// and for a name that is too long.
std::uint32_t CssFamilyKey(std::string_view families) noexcept;

// Removes the next name from the front of `rest`, a font-family value. Writes
// the name into `name` in lowercase, without quotes, and with one space for
// each run of spaces. Truncates the name if it does not fit in `name`. Returns
// the name, or an empty view if there are no more.
std::string_view CssNextFamily(std::string_view& rest, std::span<char> name) noexcept;

// The most bytes of a name that CssClassOfFamilies() reads, and the most
// letters that CssClassOfFamily() reads.
inline constexpr std::size_t kCssMostFamilyName = 128;
inline constexpr std::size_t kCssMostFamilyLetters = 64;

// The rule that decided the family class of a name.
enum class CssFamilyHow : std::uint8_t {
  kNothing,  // The name is unknown.
  kKeyword,  // The name is one of CSS's generic family keywords, such as "monospace".
  kName,     // The name contains a known name: "garamond" in "agaramondpro-italic".
};

// Returns the family class of one name, or kUnset if the name is unknown. Sets
// `how` to the rule that decided it. `name` must be in lowercase, as
// CssNextFamily() returns it, because the function ignores uppercase letters.
//
// The function looks for a generic family keyword, and then for the longest
// known name (CssKnownFamilies()) among the letters of `name`.
// docs/css-families.md describes the rules for a match.
CssFamilyClass CssClassOfFamily(std::string_view name, CssFamilyHow& how) noexcept;

// Returns the family class of a font-family value: the class of the first name
// that has one, or kOther if no name has one. Sets `how` to what decided it.
// The time is proportional to the length of the value times the number of known
// names.
CssFamilyClass CssClassOfFamilies(std::string_view families, CssFamilyHow& how) noexcept;
CssFamilyClass CssClassOfFamilies(std::string_view families) noexcept;

// A known name.
struct CssKnownFamily {
  std::string_view name;  // Lowercase letters only.
  // kUnset for a word that does not describe a typeface, such as a foundry's
  // name. Such a word hides the known names inside it.
  CssFamilyClass familyClass;
  bool wholeWord;  // The name matches only a whole word. Never true if the class is kUnset.
};

// Returns the known names, in alphabetical order.
std::span<const CssKnownFamily> CssKnownFamilies() noexcept;

}  // namespace bn::epub
