#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "epub/css.h"
#include "epub/css_rules.h"
#include "epub/style_values.h"
#include "epub/xml.h"

// Computes the style of each element of a document.
//
// A cascade (css_rules.h) reports what the book's rules declare for an
// element, as the sheets wrote it: "1.5em", "larger", "inherit", and
// nothing at all for most properties of most elements. A StyleStack walks
// the document alongside the cascade and computes the rest: what an
// element inherits from its parent, what its element type supplies (an
// `h1` is large and bold, a `blockquote` is indented on both sides), and
// the book's values resolved to amounts. A font size becomes a fraction of
// the reader's own text size, and a length becomes the sum of a fraction
// of that size, a number of pixels and a fraction of the page's width.
//
// It keeps a few bytes for each open element, in the memory its caller
// provides, and nothing else of the document. It reports an element's
// style once, when the element opens.
//
// The rules it follows:
//
//   - The book's `display` decides whether an element is a block, inline
//     or `display: none` where its value is `block`, `inline`, `list-item`
//     or `none`. Otherwise the element type decides, by HTML's own list.
//     `inline-block` changes nothing, and `initial` means inline, the
//     property's initial value. An element with `hidden` is
//     `display: none`, and so is everything inside an element that is
//     `display: none`. By that list, mathematics (`math`) and ruby
//     annotations (`rt`) are `display: none`, because a page of text
//     cannot show them, and the stack counts each one. It keeps the base
//     text of a `ruby`.
//   - A book can also hide an element's text and pictures and leave the
//     element itself in the document, where it still starts and ends lines,
//     is counted in its list and has its place in its table. `visibility:
//     hidden` and `collapse` do so for the element and for what is inside
//     it, up to an element that declares `visible`. `opacity: 0` does so for
//     the element and everything inside it, and nothing inside can undo it.
//     A font size of zero hides text but no picture, and only the text of
//     that size: an element inside can declare a size that is not relative
//     to it. ElementStyle::ShowsText() and ShowsPictures() return what is
//     left. Such an element generates no quotation mark, though its quotes
//     still count toward how deeply quotations are nested, and the stack
//     reports no line along its borders.
//   - A font size is a number of thousandths of the reader's text size. An
//     em and a percentage are relative to the parent's font size; a pixel
//     is a sixteenth of the reader's text size; `smaller` and `larger`
//     scale by a factor of 1.2; the named sizes are CSS's, with `medium`
//     equal to the reader's text size.
//   - Bold is a weight of 600 or more, or `bolder`. Underline and
//     line-through accumulate through the elements that contain a piece of
//     text. `vertical-align` on an inline element raises or lowers its
//     text: `super`, `top`, `text-top` or a positive length raise it, and
//     `sub`, `bottom`, `text-bottom` or a negative length lower it. Any
//     other value, `baseline` among them, leaves the text where the text
//     around the element stands, raised, lowered or neither.
//     `position: relative` then moves the text a step up or down, as its
//     `top` (or, where `top` is `auto`, its `bottom`) says: text moved up
//     is raised, unless it was lowered, which brings it back to the
//     baseline, and the other way round. A percentage counts as `auto`.
//     The text inside stays raised or lowered up to the next block.
//   - What the element type supplies counts as the element's. What a rule
//     or a `style` attribute declares counts as the book's, and so do the
//     values of `align`, and of `type` on a list. Each value records which
//     of the two supplied it, so that the reader's own settings can
//     override the book's styles without reading the book again.
//   - `inherit` takes the parent's value for the properties that are
//     inherited. For a property that is not inherited (margins and
//     padding, width and height, `display`, `float`, page breaks,
//     `position`, `top`, `bottom` and `opacity`), the stack treats `inherit`
//     as if nothing were declared, and counts it. `initial` is the
//     property's initial value.
//   - The stack ignores the margins and padding of `html` and `body`, and
//     counts them: they are the book's page margins, and the reader sets a
//     page's margins.
//   - A `q` generates an open quote before its content and a close quote
//     after it, as HTML specifies, until the `content` of the book's rules
//     for its `::before` and `::after` says otherwise. Those rules can also
//     have any other element generate a quote. `quotes: none` hides the
//     marks that the quotes show, and `quotes: auto` shows those of the
//     element's language; the stack keeps no other value of `quotes`. An
//     element nested deeper than the stack stores generates nothing,
//     because the stack could not recall at the element's end what it
//     generates there.
//   - `white-space` decides what becomes of the white space in an
//     element's text, and the elements inside it inherit it. `pre`,
//     `listing`, `plaintext` and `xmp` keep their white space as written,
//     as HTML specifies, until the book declares otherwise. `pre-wrap`
//     and `break-spaces` keep it as `pre` does, and `pre-line` keeps only
//     the line ends. The stack treats `nowrap` as `normal`: a line of a
//     page may still end at its spaces, because a page is too narrow to
//     hold a long line that may not end anywhere.
//   - `text-transform` decides the case of an element's letters, and the
//     elements inside it inherit it: `uppercase`, `lowercase`, or
//     `capitalize` for the first letter of each word. `none` and `initial`
//     leave the letters as the book writes them. The importer writes the
//     text in that case (epub/chapter_import.h). A rule for an element's
//     first letter can declare its own, which the stack computes and the
//     importer does not apply: it cases a first letter as its element's text.
//   - `letter-spacing` adds space after each character of an element's
//     text, or takes some away where it is below zero, and the elements
//     inside it inherit the amount. An em is relative to the element's own
//     font size; the amount that the elements inside inherit is the result,
//     whatever their own sizes, as in CSS. `normal` and `initial` add none.
//   - The stack reports a line along an element's top or bottom where its
//     border on that side has a style that shows and a width greater than
//     zero, as in CSS. An `hr` has one along both, as HTML specifies, until
//     the book removes it. The stack does not read a border's color, the
//     left and right borders, or a line drawn as a box's background.
//
// Where this differs from a browser, each difference deliberate: `body`
// has no default margin; the stack does not underline a link because it
// is a link; it keeps a heading with the element that follows it; a line
// height given in em or as a percentage stays a multiple of the font size
// for the elements inside, as a plain number does; and hidden text takes no
// space on the page, where a browser leaves the space that `visibility` and
// `opacity` hide it in.

namespace bn::epub {

// How an element takes part in the lines of a page.
enum class StyleDisplay : std::uint8_t {
  kNone,      // `display: none`: it and everything inside it are left out.
  kInline,    // Part of a line.
  kBlock,     // It starts and ends its own lines.
  kListItem,  // A block that is an item of a list.
};

// To which side an element is floated.
enum class StyleFloat : std::uint8_t { kNone, kLeft, kRight };

// What an element generates before or after its content, as CSS's
// `content` names it: a quotation mark that opens or closes a quotation,
// or a change in how deeply quotations are nested with no mark.
enum class StyleQuote : std::uint8_t {
  kNone,
  kOpen,     // `open-quote`
  kClose,    // `close-quote`
  kNoOpen,   // `no-open-quote`
  kNoClose,  // `no-close-quote`
};

// What becomes of an element's white space (CSS `white-space`).
enum class StyleWhiteSpace : std::uint8_t {
  kCollapsed,  // Each run becomes one space: `normal`, and `nowrap`, whose lines still wrap.
  kLineEnds,   // Line ends are kept, and each run of other white space becomes one space: `pre-line`.
  kAsWritten,  // All of it is kept as written: `pre`, `pre-wrap` and `break-spaces`, whose lines all wrap.
};

// How an element's letters are cased (CSS `text-transform`).
enum class StyleTransform : std::uint8_t {
  kNone,        // As the book writes them.
  kUppercase,   // Each letter in uppercase.
  kLowercase,   // Each letter in lowercase.
  kCapitalize,  // The first letter of each word in titlecase, and the rest as the book writes them.
};

// The text style of an element, as a document's styles declare it. A run
// of a chapter's segment has its own style (RunStyle, epub/segment.h): its
// size is relative to its block's, not to the reader's text size; its
// language is a number among the chapter's languages; and it keeps less of
// what the book declared.
struct TextStyle {
  std::uint16_t bits = 0;      // kTextBold and the rest.
  std::uint16_t fromBook = 0;  // The same bits: for each, whether the book declared its value.
  CssFamilyClass family = CssFamilyClass::kUnset;
  bool familyFromBook = false;
  std::uint32_t familyKey = 0;  // CssFamilyKey of the first requested face.
  // The language: a number that StyleStack::Language() turns into its tag;
  // 0 when none is declared.
  std::uint8_t language = 0;
  StyleTransform transform = StyleTransform::kNone;
  // The space added after each character, in thousandths of the reader's text
  // size; below zero where the book sets characters closer together.
  std::int16_t letterSpacing = 0;
  // Thousandths of the reader's text size, from 0 to 65535.
  std::uint16_t size = 1000;
  bool sizeFromBook = false;

  friend bool operator==(const TextStyle&, const TextStyle&) = default;
};

// The distance from one line to the next.
struct StyleLineHeight {
  enum class Kind : std::uint8_t {
    kUnset,     // Not declared, or `normal`: the reader's setting.
    kMultiple,  // Thousandths of the font size.
    kLength,
  };
  Kind kind = Kind::kUnset;
  std::uint16_t multiple = 0;  // For kMultiple, clamped to 65535.
  StyleLength length;          // For kLength.

  friend bool operator==(const StyleLineHeight&, const StyleLineHeight&) = default;
};

// The four sides, in CssProperty's order.
inline constexpr std::size_t kStyleTop = 0;
inline constexpr std::size_t kStyleRight = 1;
inline constexpr std::size_t kStyleBottom = 2;
inline constexpr std::size_t kStyleLeft = 3;

// The computed style of an element.
struct ElementStyle {
  StyleDisplay display = StyleDisplay::kInline;

  // Its text style, and the settings for the lines of a block, which an
  // element inherits from its parent unless something declares otherwise.
  TextStyle text;
  StyleAlign align = StyleAlign::kUnset;
  bool alignFromBook = false;
  bool hasIndent = false;  // Something declared a first-line indent.
  StyleLength indent;
  bool indentFromBook = false;
  StyleLineHeight lineHeight;
  bool lineHeightFromBook = false;
  StyleMarker marker = StyleMarker::kDisc;
  bool markerFromBook = false;
  bool rightToLeft = false;
  StyleWhiteSpace whiteSpace = StyleWhiteSpace::kCollapsed;
  // Whether something hides its text and its pictures: `visibility: hidden`
  // or `collapse`, which an element inside it inherits unless it declares
  // `visible`; and `opacity: 0`, on it or on an element around it.
  bool invisible = false;
  bool transparent = false;

  // Whether a picture that is this element or is directly inside it is
  // shown, and whether text directly inside it is: text of size zero is not.
  bool ShowsPictures() const noexcept { return !invisible && !transparent; }
  bool ShowsText() const noexcept { return ShowsPictures() && text.size != 0; }

  // What the elements inside it do not inherit: the space around it, in
  // CssProperty's order of sides; a margin that is `auto`; its width and
  // height where declared; the side it floats to; and where a page may
  // break. marginFromBook and paddingFromBook hold a bit for each side (the
  // top's is the lowest) that records whether the book declared it.
  std::array<StyleLength, 4> margin{};
  std::array<StyleLength, 4> padding{};
  std::uint8_t marginFromBook = 0;
  std::uint8_t paddingFromBook = 0;
  bool marginLeftAuto = false;
  bool marginRightAuto = false;
  bool hasWidth = false;
  StyleLength width;
  bool hasHeight = false;
  StyleLength height;
  // Whether a line runs along its top and along its bottom, one bit for
  // each side as in marginFromBook: a border whose style shows (not `none`
  // or `hidden`) and whose width is greater than zero. An `hr` has both,
  // because HTML specifies `1px inset`; the stack does not read the left and
  // right borders. bordersFromBook has a bit set for each side for which
  // the book declared anything, or whose line the book hides with the
  // element.
  std::uint8_t borders = 0;
  std::uint8_t bordersFromBook = 0;
  StyleFloat floated = StyleFloat::kNone;
  bool breakBefore = false;       // A page ends before it.
  bool breakAfter = false;        // A page ends after it.
  bool keepWithPrevious = false;  // No page ends between it and what precedes it.
  bool keepWithNext = false;      // No page ends between it and what follows.
  bool keepTogether = false;      // No page ends inside it.
  bool keepWithNextFromBook = false;

  // The text style of its first letter, as a rule declares it
  // (`p::first-letter`); and whether the rule floats the letter, which is
  // how a book requests a drop cap.
  bool hasFirstLetter = false;
  TextStyle firstLetter;
  bool firstLetterFloated = false;

  // What it generates before its content and after it. Whoever writes the
  // text counts how deeply quotations are nested and chooses the marks.
  StyleQuote before = StyleQuote::kNone;
  StyleQuote after = StyleQuote::kNone;
  // `quotes: none`: its quotes show no mark, though they still count
  // toward how deeply quotations are nested. The elements inside it inherit
  // this.
  bool noQuotes = false;
};

// What a StyleStack counts because it did not apply it as written.
enum class StyleLeftOut : std::uint8_t {
  kTooDeep,       // An element nested deeper than there is memory for: it gets what the deepest stored one passes.
  kPageMargin,    // A margin or a padding of `html` or `body`.
  kInheritOfOwn,  // `inherit` for a property that is an element's own.
  kLanguage,      // A language tag that there was no room to keep, or that is longer than a tag may be.
  kNotShown,      // Mathematics, or a ruby annotation: `display: none` by its element type, with all inside it.
  kNowrap,        // `white-space: nowrap`: its lines still wrap, as they do with `normal`.
};

inline constexpr std::size_t kStyleLeftOutKinds = std::size_t{std::to_underlying(StyleLeftOut::kNowrap)} + 1;

// "element nested too deep", "page margin or padding", ...
const char* StyleLeftOutName(StyleLeftOut kind) noexcept;

// "none", "inline", "block", "list-item"; "unset", "left", ...; "none",
// "disc", ...; "none", "open-quote", ... as CSS has them.
const char* StyleDisplayName(StyleDisplay display) noexcept;
const char* StyleAlignName(StyleAlign align) noexcept;
const char* StyleMarkerName(StyleMarker marker) noexcept;
const char* StyleQuoteName(StyleQuote quote) noexcept;
const char* StyleWhiteSpaceName(StyleWhiteSpace whiteSpace) noexcept;
const char* StyleTransformName(StyleTransform transform) noexcept;

// Walks a document's elements and computes the style of each.
//
// Call Begin() once for a document; then Open() for each element as the
// parser reports it, with what a cascade declared for it, and Close() when
// it ends.
//
// One call loops once over the element's attributes, and once over the
// stored languages if the element names a language, and does a fixed amount
// of other work. Nothing in a document or a sheet can make it do more than
// MostWorkFor() returns.
class StyleStack final {
 public:
  // The bytes stored for one open element.
  static constexpr std::size_t kLevelBytes = 34;
  // The most languages that a document's elements may name between them,
  // the longest a tag may be, and the bytes needed to store them.
  static constexpr std::size_t kMaxLanguages = 15;
  static constexpr std::size_t kMaxLanguageBytes = 23;
  static constexpr std::size_t kLanguagesBytes = kMaxLanguages * (kMaxLanguageBytes + 1);

  // `memory` holds kLanguagesBytes for the language tags, then kLevelBytes
  // for each open element: Levels() of them fit. An element nested deeper
  // than that receives what the deepest stored element passes down, as if
  // it were a direct child of that element, and the stack counts it. With
  // room for no element, the stack treats every element as one with no
  // parent, and keeps no language.
  explicit StyleStack(std::span<std::uint8_t> memory) noexcept;

  StyleStack(const StyleStack&) = delete;
  StyleStack& operator=(const StyleStack&) = delete;
  ~StyleStack() = default;

  // Starts a document, with no element open and every count at zero.
  void Begin() noexcept;

  // Opens an element. `style` is what a cascade declared for it, and
  // `firstLetter` what the cascade declared for its first letter. Sets
  // `said` to the element's computed style.
  void Open(std::string_view name, const XmlAttributes& attributes, const CssStyle& style, const CssStyle& firstLetter,
            ElementStyle& said) noexcept;
  // Closes the most recently opened element that is still open.
  void Close() noexcept;

  // How many elements are open, and how many the stack can store.
  std::size_t Depth() const noexcept { return depth_; }
  std::size_t Levels() const noexcept { return levels_; }

  // Sets in `said` what the open element at `index` (0 is the outermost)
  // passes down to the elements inside it, as Open() computed it for that
  // element: its text style, the settings for a block's lines, the marker
  // before the items of a list, the direction, the white space, what hides
  // its text and pictures, and whether quotes show marks. Leaves
  // the rest of `said` unchanged. For an element deeper than the stack
  // stores, it sets what the deepest stored element passes down; for one
  // that is not open, or when the stack stores none, it sets what an
  // element with no parent has.
  void Passes(std::size_t index, ElementStyle& said) const noexcept;
  // How many lists that element is inside, counting itself if it is a
  // list; at most 255.
  std::uint8_t Lists(std::size_t index) const noexcept;
  // Whether text and pictures directly inside that element are shown
  // (ElementStyle::ShowsText() and ShowsPictures()). For an element deeper
  // than the stack stores, whether those directly inside the deepest stored
  // element are.
  bool ShowsText(std::size_t index) const noexcept;
  bool ShowsPictures(std::size_t index) const noexcept;
  // What that element generates after its content, as Open() computed it;
  // kNone for an element that the stack does not store. Ask before Close().
  StyleQuote After(std::size_t index) const noexcept;

  // The tag of the language with this number, as it was first written;
  // empty for 0 or for a number that has no language.
  std::string_view Language(std::uint8_t language) const noexcept;
  std::size_t Languages() const noexcept { return languages_; }

  // The most work one Open() does for an element with this many
  // attributes: examining one attribute, or comparing one stored language
  // tag with the one the element names, is one unit of work.
  static constexpr std::uint32_t MostWorkFor(std::size_t attributes) noexcept {
    return static_cast<std::uint32_t>(attributes + kMaxLanguages);
  }
  // The work the last Open() did.
  std::uint32_t Work() const noexcept { return work_; }

  // How many times since Begin() the stack did not apply each kind of
  // thing as written.
  std::uint32_t LeftOut(StyleLeftOut kind) const noexcept { return leftOut_[std::to_underlying(kind)]; }

 private:
  struct Level;
  struct Opening;

  Level Load(std::size_t index) const noexcept;
  void Store(std::size_t index, const Level& level) noexcept;
  // The level of the opening element's parent, or of the deepest stored
  // element if the parent is deeper.
  Level Outside() const noexcept;
  // The level of the open element numbered `index`, as Passes() has it.
  Level At(std::size_t index) const noexcept;
  std::uint8_t LanguageOf(std::string_view tag, std::uint8_t outside) noexcept;
  void Count(StyleLeftOut kind) noexcept { ++leftOut_[std::to_underlying(kind)]; }
  // Counts an `inherit` that the book declares for this property, one that
  // is not inherited. Returns whether it declares one.
  bool CountInherit(const CssStyle& style, CssProperty property) noexcept;

  // The parts of Open(). `said` starts as what the element inherits, and
  // each part changes only the values it is named for. Every part after
  // SetTextOf() may read the text style, and SetMarker() the display.
  static void Inherit(const Level& level, ElementStyle& said) noexcept;
  StyleDisplay DisplayOf(const Opening& opening) noexcept;
  // Stores an element that is `display: none`, and so hides all inside it.
  void OpenHidden(const Opening& opening) noexcept;
  // `text` starts as the text style of the element around it.
  void SetTextOf(const Opening& opening, TextStyle& text) noexcept;
  static void SetAlign(const Opening& opening, ElementStyle& said) noexcept;
  void SetIndent(const Opening& opening, ElementStyle& said) const noexcept;
  void SetLineHeight(const Opening& opening, ElementStyle& said) const noexcept;
  // The marker before the items of a list: from the kind of list and how
  // deeply it is nested among lists; then from `type`; then from the
  // book's rules.
  static void SetMarker(const Opening& opening, ElementStyle& said) noexcept;
  static void SetDirection(const Opening& opening, ElementStyle& said) noexcept;
  void SetWhiteSpace(const Opening& opening, ElementStyle& said) noexcept;
  // What hides its text and its pictures, besides a font size of zero.
  void SetHiding(const Opening& opening, ElementStyle& said) noexcept;
  // The quotation marks that the element generates before and after its
  // content, which only an element that the stack stores generates, and
  // whether quotes show marks.
  void SetQuotes(const Opening& opening, ElementStyle& said) noexcept;
  // The margins and the padding.
  void SetSpace(const Opening& opening, ElementStyle& said) noexcept;
  // The lines along the top and the bottom: a border whose style shows and
  // whose width is greater than zero. By default, an `hr` has a one-pixel
  // inset line along both, and every other element has a border of style
  // none and medium width; `initial` means style none, or medium width. An
  // element that shows no picture shows no line either.
  void SetBorders(const Opening& opening, ElementStyle& said) noexcept;
  // The width, the height and the side it floats to.
  void SetBox(const Opening& opening, ElementStyle& said) noexcept;
  // Where a page may end.
  void SetBreaks(const Opening& opening, ElementStyle& said) noexcept;
  // The first letter's style: the element's text style, then what the rule
  // for the letter declares.
  void SetFirstLetter(const CssStyle& firstLetter, ElementStyle& said) const noexcept;
  // What the stack stores for the element.
  static Level LevelOf(const Opening& opening, const ElementStyle& said) noexcept;

  std::uint8_t* tags_ = nullptr;    // The language tags, each preceded by its length.
  std::uint8_t* memory_ = nullptr;  // The levels.
  std::size_t levels_ = 0;
  std::size_t depth_ = 0;
  std::size_t languages_ = 0;
  std::uint16_t rootSize_ = 1000;  // The size of the document's root element, to which a `rem` is relative.
  // How many elements were open when an element too deep to store turned
  // out to be `display: none`, which hides everything inside it; kNotHidden
  // when there is no such element.
  static constexpr std::size_t kNotHidden = static_cast<std::size_t>(-1);
  std::size_t hiddenFrom_ = kNotHidden;
  std::uint32_t work_ = 0;
  std::array<std::uint32_t, kStyleLeftOutKinds> leftOut_{};
};

}  // namespace bn::epub
