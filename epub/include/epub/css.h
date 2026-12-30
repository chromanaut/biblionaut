#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "core/byte_source.h"

// Parses CSS: a book's style sheets, the `<style>` elements of its
// documents and the `style` attributes of their elements.
//
// CssReader reads a sheet from a ByteSource a piece at a time and never
// holds the whole sheet in memory. It reports what it finds to a
// CssHandler as it finds it: a rule's selectors, then each property that
// the rule sets.
//
// CssReader handles only part of CSS. It skips the rest and counts what it
// skips, by name, so that a tool can show what a collection of books loses:
//
//   - Selectors by element, class, id and attribute ("[hidden]",
//     "[epub|type~='chapter']"), joined by the descendant combinator
//     ("div p"), the child combinator ("div > p") or the next-sibling
//     combinator ("h2 + p"), with `*` for any element, `:first-child`, and
//     `:link` read as `[href]`. It reads `::first-letter`, for drop caps,
//     and `::before` and `::after`, for the quotation marks they generate.
//     It drops a selector that contains anything else (any other
//     pseudo-class or pseudo-element, `~`, a namespace prefix on an element
//     name), and drops a rule whose selectors were all dropped.
//   - The properties of CssProperty. It expands `margin`, `padding`,
//     `font`, `list-style`, `border`, `border-top`, `border-bottom`,
//     `border-style`, `border-width`, `page-break-*` and `break-*` into
//     those properties. Of a border, it keeps only the style and the width
//     of the top and of the bottom. It drops any other property, and any
//     value that it does not understand.
//   - `@media`: it reads the rules in a block if the block is for `all` or
//     `screen`, or for "not" some other kind of device, and has no
//     condition in parentheses. It does not query the screen's size,
//     because what a device builds from a book must not depend on which
//     device built it.
//   - It reports `@import` to the handler, which may read that sheet. It
//     skips every other at-rule, with its block if it has one.
//
// CssReader does not trust the sheet, and no error in the sheet stops it.
// Whatever the sheet's bytes are, it continues to the end, as CSS's own
// error-handling rules specify, and drops whatever it cannot parse. It
// drops a selector list or a declaration longer than its buffer allows
// (kMaxPrelude, kMaxDeclaration). It treats text as UTF-8.
//
// It uses only its own memory, about 2 KB.

namespace bn::epub {

// The properties that a rule can set.
enum class CssProperty : std::uint8_t {
  kFontStyle,       // normal, italic, oblique
  kFontWeight,      // normal, bold, bolder, lighter, or a number from 1 to 1000
  kFontVariant,     // normal, small-caps
  kFontFamily,      // a list of names: see CssNextFamily()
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
  // The marker before a list item: none, disc, circle, square, decimal,
  // decimal-leading-zero, lower-alpha, upper-alpha, lower-roman,
  // upper-roman.
  kListStyleType,
  // The border line along a box's top and along its bottom: none, hidden,
  // solid, dotted, dashed, double, groove, ridge, inset, outset.
  kBorderTopStyle,
  kBorderBottomStyle,
  // The width of that line: a length, never a percentage. CssReader
  // reports `thin`, `medium` and `thick` as 1, 3 and 5 pixels, as CSS
  // defines them.
  kBorderTopWidth,
  kBorderBottomWidth,
  // How figures are drawn: oldstyle-nums, or normal for any other value
  // that CSS allows, because such a value does not request old-style
  // figures. `font` and `font-variant` set it to normal, because CSS makes
  // it part of each.
  kFontVariantNumeric,
  // Which quotation marks an open quote and a close quote show: none, or
  // auto for those of the element's language. CssReader drops a value that
  // lists the marks.
  kQuotes,
  // How the element's white space is laid out: normal, nowrap, pre,
  // pre-wrap, pre-line or break-spaces.
  kWhiteSpace,
  // How the element is placed: static, relative, absolute, fixed or
  // sticky. With relative, `top` and `bottom` move it up or down from where
  // it would be: a length, or auto.
  kPosition,
  kTop,
  kBottom,
  kLeft,  // A large negative offset can place fallback text off the page.
  // How the element's letters are cased: none, capitalize, uppercase or
  // lowercase. CssReader drops full-width, full-size-kana and math-auto,
  // which change the width of characters, not their case, and drops a value
  // of more than one word.
  kTextTransform,
  // How much space is added after each character: a length, which may be
  // below zero, or normal, which adds none. CssReader drops a percentage,
  // which few browsers accept.
  kLetterSpacing,
  // Whether the element's own text and pictures are shown: visible, hidden
  // or collapse.
  kVisibility,
  // How opaque the element is, with everything inside it: a plain number,
  // which CssReader reports as 0 where the value is 0 or less, and as 1 for
  // any other value, because only an element of opacity 0 shows nothing.
  kOpacity,
  // What a `::before` or `::after` rule generates: none, normal,
  // open-quote, close-quote, no-open-quote or no-close-quote. CssReader
  // reports an empty string as none, which generates nothing either, and
  // drops any other value. A cascade reads it only from a rule for one of
  // those two pseudo-elements, and returns it as one of the next two.
  kContent,
  // What the element's `::before` and `::after` generate: the `content`
  // that the rules for them set. Only a cascade sets these; CssReader
  // never reports them.
  kBeforeContent,
  kAfterContent,
};

// How many properties there are. CssStyle (epub/css_rules.h) keeps a bit
// for each property in 64 bits, and asserts that they suffice.
inline constexpr std::size_t kCssProperties = std::size_t{std::to_underlying(CssProperty::kAfterContent)} + 1;

// The name of a property as CSS writes it: "font-style", "margin-top", ...;
// "::before content" and "::after content" for the two that only a cascade
// sets.
const char* CssPropertyName(CssProperty property) noexcept;

// The keywords that a value can be.
enum class CssKeyword : std::uint8_t {
  kNone = 0,
  kInherit,  // Also for `unset`, which is the same as `inherit` for every property here that inherits.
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

// How many keywords there are.
inline constexpr std::size_t kCssKeywords = std::size_t{std::to_underlying(CssKeyword::kCollapse)} + 1;

// The keyword in CSS: "inherit", "small-caps", ... ("none" for kNone).
const char* CssKeywordName(CssKeyword keyword) noexcept;

// The unit of a number in a value.
enum class CssUnit : std::uint8_t {
  kNumber,   // No unit: a line height of 1.5, a weight of 700.
  kPx,       // CSS pixels. CssReader converts the absolute units (pt, in, cm, mm, pc, Q) to these.
  kEm,       // The font's size. CssReader treats `ex` and `ch` as half an em.
  kRem,      // The font size of the document's root element.
  kPercent,  // Of whatever the property defines a percentage of.
};

// "", "px", "em", "rem" or "%".
const char* CssUnitName(CssUnit unit) noexcept;

// The class of face that a font-family value requests, its family class:
// see CssClassOfFamilies().
enum class CssFamilyClass : std::uint8_t {
  kUnset = 0,  // No family was named. No value resolves to this.
  kSerif,
  kSans,
  kMono,
  kScript,  // Handwriting, or a face drawn to imitate it.
  kOther,   // A family was named, but nothing known about it says which of the above it is.
};

inline constexpr std::size_t kCssFamilyClasses = std::size_t{std::to_underlying(CssFamilyClass::kOther)} + 1;

// "unset", "serif", "sans", "mono", "script" or "other".
const char* CssFamilyClassName(CssFamilyClass familyClass) noexcept;

// The value that a declaration sets a property to: a keyword, a length, or
// (for font-family) the list of names as written and the family class that
// they resolve to.
struct CssValue {
  enum class Kind : std::uint8_t { kKeyword, kLength, kFamilies };

  // For kFamilies, as CssReader reports it: the names as written, with
  // their commas and quotes. Valid only while the handler call that
  // receives it is running. Empty in a value that a cascade returns,
  // because the cascade keeps the family class and optional key.
  std::string_view families;
  // For kLength: a number of thousandths of `unit`. 1.5em is 1500 of kEm.
  // Never further from zero than kCssMaxNumber.
  // For kFamilies this slot holds the nonnegative ID of the first
  // named family. Keep the rule table independent of the name's lifetime.
  std::int32_t number = 0;
  Kind kind = Kind::kKeyword;
  CssKeyword keyword = CssKeyword::kNone;  // For kKeyword.
  CssUnit unit = CssUnit::kNumber;
  // For kFamilies: the family class that the names resolve to, which is
  // never kUnset.
  CssFamilyClass familyClass = CssFamilyClass::kUnset;
};
// The widest member comes first and the four one-byte members come
// together, so that the struct has no padding between them: 16 bytes where
// a pointer is four.
static_assert(sizeof(CssValue) == sizeof(std::string_view) + 8);

// The furthest from zero that a number in a value can be, in thousandths:
// CssReader clamps a number further from zero than this to it.
inline constexpr std::int32_t kCssMaxNumber = 100'000'000;

// One property that a rule sets, with its value.
struct CssDeclaration {
  CssProperty property = CssProperty::kFontStyle;
  CssValue value;
  bool important = false;  // It was marked `!important`.
};

// How one part of a selector relates to the part before it.
enum class CssCombinator : std::uint8_t {
  kFirst,       // It is the first part.
  kDescendant,  // "a b": inside it, at any depth.
  kChild,       // "a > b": directly inside it.
  kAdjacent,    // "a + b": the element immediately after it, with the same parent.
};

// How a selector tests an attribute's value.
enum class CssAttributeTest : std::uint8_t {
  kPresent,   // "[a]": no test of the value; the element has the attribute.
  kEquals,    // "[a=v]": it is v.
  kWord,      // "[a~=v]": one of its space-separated words is v.
  kDash,      // "[a|=v]": it is v, or begins with v and a `-`.
  kBegins,    // "[a^=v]": it begins with v.
  kEnds,      // "[a$=v]": it ends with v.
  kContains,  // "[a*=v]": v is somewhere in it.
};

// "", "=", "~=", "|=", "^=", "$=" or "*=".
const char* CssAttributeTestName(CssAttributeTest test) noexcept;

// One test of an attribute in a part of a selector.
struct CssAttribute {
  // The attribute's name as a document writes it, in lowercase. A
  // namespace is identified by its prefix, as XmlParser reports it:
  // `epub|type` in a sheet is "epub:type" here. CssReader ignores what the
  // sheet's `@namespace` maps the prefix to.
  std::string_view name;
  // The value that the test compares with, without its quotes and
  // backslashes. Empty for kPresent. It may be empty for the other tests
  // too, and then, by CSS's rules, kWord, kBegins, kEnds and kContains
  // match nothing.
  std::string_view value;
  CssAttributeTest test = CssAttributeTest::kPresent;
  // "[*|type]": the name may have any prefix in a document, or none.
  bool anyPrefix = false;
  // "[a=v i]": the test ignores the case of English letters.
  bool anyCase = false;
};

// One part of a selector: the conditions an element must meet to match it.
struct CssCompound {
  CssCombinator combinator = CssCombinator::kFirst;
  std::string_view element;                   // The element's name, in lowercase; empty for any.
  std::string_view id;                        // Its id; empty for any.
  std::span<const std::string_view> classes;  // Classes it must have, all of them.
  std::span<const CssAttribute> attributes;   // What its attributes must be, all of them.
  bool firstChild = false;                    // `:first-child`: no element comes before it in its parent.
};

// The pseudo-element that a selector ends in, which says what part of the
// element the rule styles.
enum class CssPseudoElement : std::uint8_t {
  kNone,         // The element itself.
  kFirstLetter,  // `::first-letter`: its first letter.
  kBefore,       // `::before`: what CSS generates before its content.
  kAfter,        // `::after`: what CSS generates after its content.
};

// "", "::first-letter", "::before" or "::after".
const char* CssPseudoElementName(CssPseudoElement pseudoElement) noexcept;

// One selector: its parts, from the outermost to the one that the rule
// styles. Its text is valid only while the handler call that receives it
// is running.
struct CssSelector {
  std::span<const CssCompound> compounds;
  // The part of the element that the rule styles.
  CssPseudoElement pseudoElement = CssPseudoElement::kNone;
  // Its specificity, by which CSS ranks it against other selectors, the
  // greater winning: the count of ids, then of classes (and attributes,
  // `:link` and `:first-child`), then of element names (and the
  // pseudo-element), eight bits each.
  std::uint32_t specificity = 0;
};

// The kinds of thing that CssReader skips, for the counts.
enum class CssDropped : std::uint8_t {
  kSelectorAttribute,      // A selector whose brackets hold no valid attribute test. The text is the selector.
  kSelectorPseudoClass,    // One with a pseudo-class that CssReader does not handle. The text is the pseudo-class.
  kSelectorPseudoElement,  // One with a pseudo-element that CssReader does not handle. The text is the pseudo-element.
  kSelectorCombinator,     // One with `~`. The text is the selector.
  kSelectorOther,          // Not a selector, or one with more parts, classes or attributes than CssReader has room for.
  kRule,                   // A rule with no selector that CssReader could read. No text.
  kProperty,               // A declaration of an unsupported property. The text is the property's name.
  kValue,                  // A value that was not understood. The text is the declaration.
  kDeclaration,            // Text where a declaration should be that is not one. The text is what was there.
  kAtRule,                 // An at-rule that CssReader skips. The text is its name, without the @.
  kMedia,                  // An `@media` block that is not for this kind of device. The text is its media query.
  kTooLong,                // A selector list or a declaration too long for the buffer. The text is its start.
};
inline constexpr std::size_t kCssDroppedKinds = 12;

// "attribute selector", "property", ...
const char* CssDroppedName(CssDropped dropped) noexcept;

// Receives what CssReader finds in a sheet, as CssReader reads it.
class CssHandler {
 public:
  // A rule begins. Then come each of its selectors that CssReader could
  // read, its declarations, and OnRuleEnd(). CssReader does not report a
  // rule that has no selector it could read.
  virtual void OnRuleBegin() noexcept = 0;
  virtual void OnSelector(const CssSelector& selector) noexcept = 0;
  // One property that a declaration sets. A declaration that sets several
  // at once (`margin`, `font`) arrives as one call for each. A `style`
  // attribute has no rule, so it produces only these calls.
  virtual void OnDeclaration(const CssDeclaration& declaration) noexcept = 0;
  virtual void OnRuleEnd() noexcept = 0;

  // Opt in to @font-face descriptors separately from the cascade. The
  // views last only through the call. A malformed or oversized descriptor
  // passes two empty views, so the consumer can reject the whole face.
  virtual bool OnFontFaceBegin() noexcept { return false; }
  virtual void OnFontDescriptor(std::string_view, std::string_view) noexcept {}
  virtual void OnFontFaceEnd() noexcept {}

  // `@import`: the sheet names another sheet whose rules come before its
  // own. `url` is as written, to be resolved relative to this sheet.
  virtual void OnImport(std::string_view url) noexcept = 0;

  // CssReader skipped something. `text` is the text that CssDropped
  // describes for the kind, and may be truncated.
  virtual void OnDropped(CssDropped dropped, std::string_view text) noexcept = 0;

 protected:
  ~CssHandler() = default;  // Never destroyed through the interface.
};

// The state of reading a sheet.
enum class CssStatus : std::uint8_t {
  kOk = 0,        // Nothing wrong so far; at the end, the sheet was read.
  kNotStarted,    // Begin() has not been called.
  kSourceFailed,  // The source it was being read from failed.
};

// "ok", "not started" or "source failed".
const char* CssStatusName(CssStatus status) noexcept;

// Reads one sheet at a time, and can read one sheet after another.
//
// A step reads at most kChunkBytes from the source, and reports to the
// handler whatever those bytes complete.
//
// Used by one task at a time.
class CssReader {
 public:
  // How many bytes of the sheet each Step() reads.
  static constexpr std::size_t kChunkBytes = 1024;
  // The longest selector list before a rule, and the longest declaration,
  // that CssReader reads, in bytes. The longest in 520 books: 649 and 179.
  static constexpr std::size_t kMaxPrelude = 1024;
  static constexpr std::size_t kMaxDeclaration = 512;
  // The most parts a selector can have, and the most classes and the most
  // attribute tests among those parts. In 520 books, five selectors have
  // more parts, each of them styling a table of contents. No part has more
  // than 6 classes, and no selector has more than 3 attribute tests.
  static constexpr std::size_t kMaxCompounds = 8;
  static constexpr std::size_t kMaxClasses = 12;
  static constexpr std::size_t kMaxAttributes = 8;

  CssReader() noexcept = default;

  CssReader(const CssReader&) = delete;
  CssReader& operator=(const CssReader&) = delete;
  ~CssReader() = default;

  // Prepares to read a sheet from `source` and report it to `handler`.
  // Both must stay alive until CssReader is finished with the sheet. Reads
  // nothing yet.
  void Begin(core::ByteSource& source, CssHandler& handler) noexcept;

  // Reads the next piece of the sheet. Returns true if there is more to
  // do, and false once the sheet has ended or the source has failed:
  // Status() distinguishes the two.
  [[nodiscard]] bool Step() noexcept;

  // Begin(), and Step() until there is no more.
  CssStatus Read(core::ByteSource& source, CssHandler& handler) noexcept;

  CssStatus Status() const noexcept { return status_; }
  // The sheet was read to its end.
  bool Finished() const noexcept { return finished_; }

  // How many rules CssReader reported to the handler, and how many
  // declarations they held.
  std::uint32_t Rules() const noexcept { return rules_; }
  std::uint32_t Declarations() const noexcept { return declarations_; }
  // How many things of each kind CssReader skipped.
  std::uint32_t Dropped(CssDropped dropped) const noexcept { return dropped_[std::to_underlying(dropped)]; }

 private:
  // Where in a sheet CssReader is.
  enum class Place : std::uint8_t {
    kPrelude,       // Before a rule's `{`, or in an at-rule up to its `;` or `{`.
    kFontFace,      // Descriptors, never ordinary declarations.
    kDeclarations,  // Inside a rule's block.
    kSkippedBlock,  // Inside a block that CssReader is skipping.
  };

  void Take(char ch) noexcept;
  // A byte that is not part of a comment.
  void TakeText(char ch) noexcept;
  void TakePrelude(char ch) noexcept;
  void TakeDeclarations(char ch) noexcept;
  void TakeSkipped(char ch) noexcept;
  // The prelude has ended at a `{` (`block`), or at a `;` or the end of
  // the sheet.
  void EndPrelude(bool block) noexcept;
  // Whether the prelude gathered so far is an at-rule's.
  bool IsAtRule() noexcept;
  void EndAtRule(std::span<char> text, bool block) noexcept;
  void BeginRule(std::span<char> selectors) noexcept;
  void EndDeclaration() noexcept;
  void EndRule() noexcept;
  void SkipBlock() noexcept;
  void Drop(CssDropped dropped, std::string_view text) noexcept;
  // Adds a byte to the text being gathered, if there is room for it.
  void Keep(char ch) noexcept;
  void ClearText() noexcept;
  // The sheet has ended: closes whatever is open.
  void End() noexcept;

  core::ByteSource* source_ = nullptr;
  CssHandler* handler_ = nullptr;
  CssStatus status_ = CssStatus::kNotStarted;
  bool finished_ = false;

  Place place_ = Place::kPrelude;
  bool inComment_ = false;
  bool slash_ = false;            // The last byte was a `/` that may open a comment, and is not processed yet.
  bool star_ = false;             // In a comment, the last byte was a `*`.
  char quote_ = 0;                // The quote a string was opened with, while inside one.
  bool escaped_ = false;          // The last byte was a backslash that escapes the next byte.
  bool ruleTold_ = false;         // CssReader reported the rule whose block it is reading.
  std::uint32_t skipDepth_ = 0;   // How many blocks deep CssReader is inside the block it is skipping.
  std::uint32_t mediaDepth_ = 0;  // How many `@media` blocks that CssReader is reading are open.
  std::uint32_t parens_ = 0;      // How many parentheses and square brackets are open in the text being gathered,
  std::uint32_t braces_ = 0;      // and, in a declaration, how many braces.

  std::uint32_t rules_ = 0;
  std::uint32_t declarations_ = 0;
  std::array<std::uint32_t, kCssDroppedKinds> dropped_{};

  // The text being gathered: a prelude, or one declaration.
  std::size_t length_ = 0;
  bool tooLong_ = false;
  std::array<char, kMaxPrelude> text_{};
};

// Reads the declarations of a `style` attribute, and reports each to
// `handler` (OnDeclaration and OnDropped only). It removes the comments
// among them, and drops a declaration that has a comment inside it and is
// longer than CssReader::kMaxDeclaration without it.
void ReadCssDeclarations(std::string_view text, CssHandler& handler) noexcept;

// Whether an `@media` block or an `@import` whose media query is `query`
// is for a reading device: see the top of this file. An empty query is.
bool CssMediaApplies(std::string_view query) noexcept;

// Stable book-local match for a family, normalized as by CssNextFamily.
// Zero means that the reader should supply the face.
std::uint32_t CssFamilyKey(std::string_view families) noexcept;

// Removes the next name from the front of a font-family value: moves
// `rest` past it, and writes the name into `name` without its quotes, in
// lowercase, with each run of spaces collapsed to one, and truncated to
// fit `name`. Returns the name, or an empty name when there are no more.
std::string_view CssNextFamily(std::string_view& rest, std::span<char> name) noexcept;

// How much of one name of a font-family value the classifier reads to
// decide its family class: this many of its bytes, as CssNextFamily()
// returns them, and this many of the letters among those bytes.
inline constexpr std::size_t kCssMostFamilyName = 128;
inline constexpr std::size_t kCssMostFamilyLetters = 64;

// What decided a name's family class.
enum class CssFamilyHow : std::uint8_t {
  kNothing,  // Nothing did: the name is not known.
  kKeyword,  // It is one of CSS's generic family keywords ("serif", "monospace").
  kName,     // It contains a known name ("garamond" in "agaramondpro-italic").
};

// Returns the family class of one name of a font-family value, with the
// name as CssNextFamily() returns it, in lowercase (an uppercase letter
// does not count as a letter here). Returns kUnset if nothing decides the
// class. Sets `how` to what decided it.
//
// A name is either one of CSS's generic family keywords, or the function
// compares it with the known names (CssKnownFamilies()). Books write a
// face's name in many ways ("Palatino", "Palatino LT Std",
// "PalatinoLTStd-Medium"), so a known name matches wherever it appears
// among the name's letters, ignoring the spaces, digits and punctuation
// between them. A few short known names, which could be part of some other
// word, match only as a whole word. Where more than one matches, the
// longest wins, and of two of equal length, the later one. A few known
// words do not describe a face, such as a foundry's name. Such a word
// never wins, and neither does a known name inside it ("mono" in "Monotype
// Corsiva", which is a script because of "corsiva"). The function skips
// letters outside the Latin alphabet, and a name's letters after its first
// kCssMostFamilyLetters.
CssFamilyClass CssClassOfFamily(std::string_view name, CssFamilyHow& how) noexcept;

// Returns the family class of a whole font-family value: the class of the
// first of its names that has one, just as a reading system uses the first
// face in the list that it has. `"Courier New", serif` is kMono. If no name
// has a class, returns kOther, because the book did name something, so the
// result is never kUnset. Sets `how` to what decided it. The function
// reads each name from the list as CssNextFamily() returns it, up to
// kCssMostFamilyName bytes.
//
// The work is proportional to the length of the value times the number of
// known names.
CssFamilyClass CssClassOfFamilies(std::string_view families, CssFamilyHow& how) noexcept;
CssFamilyClass CssClassOfFamilies(std::string_view families) noexcept;

// One known name, for printing the list of known names.
struct CssKnownFamily {
  std::string_view name;  // In lowercase, with nothing between the letters.
  // kUnset for a word that does not describe a face (a foundry's name)
  // and hides the known names inside it.
  CssFamilyClass familyClass;
  bool wholeWord;  // It matches only as a whole word of a name. Never true for a word that describes no face.
};

// The known names, in alphabetical order.
std::span<const CssKnownFamily> CssKnownFamilies() noexcept;

}  // namespace bn::epub
