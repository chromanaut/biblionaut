// bn-css: reads CSS with the CSS reader that the firmware uses, and prints
// what it found. For one sheet, it prints every rule. For an EPUB, it
// prints a line for each of its style sheets and a count of what the CSS
// reader skipped. For a document and the sheets it is given, it prints
// what the rules resolve to for each of the document's elements. For an
// EPUB's documents, it prints the sheets that each one requests, found as
// the firmware finds them, and what was left out in finding them. It visits
// the documents either by their names in the ZIP file, or from the book's
// spine in reading order, as someone reads the book.
//
// It writes what it finds one item to a line, in a form designed for
// comparison with another CSS parser's reading of the same sheet:
//
//   {                    a rule begins
//   S a,b,c selector     one of its selectors, after its specificity: the
//                        counts of ids, of classes and of element names
//   D property: value    one declaration (with " !important" if it is)
//   }                    the rule ends
//   I url                an @import
//   X kind: text         something that the CSS reader skipped
//
// It writes a selector with one space for a descendant, " > " for a child
// and " + " for the element immediately after. It writes each compound as
// its element's name, then its id, then its classes, then its attribute
// tests, or as `*` if it has none of them, and adds " ::first-letter" at
// the end if the selector has it. It writes an attribute test as [name], or
// as [name="value"] with the sign that the sheet had before the `=`. The
// name is as a document writes it ("epub:type"), with `*|` before it if any
// prefix matches, and " i" after the value if the test ignores case.
// It writes a length as a number and its unit, in pixels where the sheet
// had points or inches. It writes a backslash, a line end, a tab and a
// carriage return in any text as \\, \n, \t and \r.
//
// It writes what the rules resolve to for a document's elements the same
// way:
//
//   < name               an element opens
//   P property: value    a property set for it, with the value that wins
//   F property: value    a property set for its first letter
//   >                    the element closes
//
// And the sheets a document requests:
//
//   D name               a document of the book
//   S path               a sheet it is given, in the order their rules
//                        apply; `S <style>` for its own `<style>` rules
//   X kind: text         something that was left out in finding them

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/block_file.h"
#include "core/byte_source.h"
#include "core/checksum.h"
#include "core/inflate.h"
#include "core/storage.h"
#include "core/text.h"
#include "epub/book_files.h"
#include "epub/css.h"
#include "epub/css_rules.h"
#include "epub/document_blocks.h"
#include "epub/document_sheets.h"
#include "epub/package.h"
#include "epub/package_digest.h"
#include "epub/sheets_digest.h"
#include "epub/style_stack.h"
#include "epub/toc.h"
#include "epub/toc_digest.h"
#include "epub/xml.h"
#include "epub/zip.h"
#include "support/one_file.h"

namespace {

using bn::core::StorageStatus;
using bn::epub::CssDropped;
using bn::epub::CssReader;
using bn::epub::CssStatus;
using bn::epub::ZipStatus;

// The most bytes of a skipped item's text that the tool writes out.
constexpr std::size_t kMostDroppedText = 80;

// The memory that `cascade` provides a document's parser, far more than a
// document needs, and the memory it provides the cascade for the open
// elements.
constexpr std::size_t kParserBytes = 1024UL * 1024UL;
constexpr std::size_t kCascadeBytes = 4096;
// The memory that `sheets --spine` provides the package reader: more than any
// book needs.
constexpr std::size_t kPackageBytes = 256UL * 1024UL;

void PrintUsage(const char* program) {
  std::fprintf(stderr,
               "usage: %s rules FILE\n"
               "       %s style TEXT\n"
               "       %s family TEXT | --names\n"
               "       %s book FILE [--dropped]\n"
               "       %s cascade [--in BOOK] [--sum] [--styles | --blocks] DOCUMENT SHEET...\n"
               "       %s sheets BOOK [--spine [--by-name]] [--dropped]\n"
               "       %s document [--sum] [--styles | --blocks] BOOK DOCUMENT\n"
               "\n"
               "Reads CSS the way the firmware does.\n"
               "\n"
               "  rules  prints what the CSS reader finds in the style sheet FILE, an item to a\n"
               "         line:\n"
               "           {   a rule begins              }   the rule ends\n"
               "           S a,b,c selector   a selector, after its counts of ids, classes and\n"
               "                              element names\n"
               "           D property: value  a declaration of the rule\n"
               "           I url   an @import             X kind: text   something skipped\n"
               "  style  prints the same for TEXT read as a `style` attribute: its declarations\n"
               "  family prints each name in TEXT, read as a font-family value, with its family\n"
               "         class and what decided the class (`keyword` or `name`), or `-` for a\n"
               "         name that has no class; and then the class of the whole value, which\n"
               "         is the class of its first name that has one. With --names in place of\n"
               "         TEXT, prints every known name after its family class: `nothing` for a\n"
               "         name that has no class, and `word` after a name that matches only as\n"
               "         a whole word\n"
               "  book   reads every style sheet in the EPUB (or other ZIP file) FILE, that is,\n"
               "         every entry whose name ends in .css, and prints for each sheet how\n"
               "         reading ended, the checksum (CRC-32) of what `rules` would print for\n"
               "         it, its rules, the declarations in them, how many items the CSS\n"
               "         reader skipped, and its name. At the end it prints how many\n"
               "         font-family values the sheets have, how many of those a keyword, a\n"
               "         known name or nothing classified, and how many have each family\n"
               "         class; the totals for all the sheets; and then the memory that one\n"
               "         table of all their rules uses: its bytes, the names, nodes, rules and\n"
               "         selectors in it, and how many rules and how many sheets it left out\n"
               "  cascade  stores the rules of each SHEET in a table, parses the XML file\n"
               "         DOCUMENT with them, with the first sheet's rules applied first, and\n"
               "         prints for each element what the rules resolve to:\n"
               "           < name   an element opens      >   the element closes\n"
               "           P property: value   a property set for it, with the value that wins\n"
               "           F property: value   a property set for its first letter\n"
               "  sheets   finds the style sheets that each document of the EPUB (or other ZIP\n"
               "         file) BOOK asks for, where a document is an entry whose name ends in\n"
               "         .xhtml, .html or .htm: the sheets that its head links, each after the\n"
               "         sheets it imports, and its own `<style>` rules. Prints for each:\n"
               "           D name   the document          S path   a sheet it is given, in order\n"
               "         with `S <style>` for its own rules; and at the end how many documents\n"
               "         and sheets there were, a checksum of those lists, how many reads of\n"
               "         the file the finding took, what was left out, by kind, and the memory\n"
               "         that the table of the book's rules uses\n"
               "  document  finds the sheets of the one DOCUMENT of BOOK in the same way,\n"
               "         prints them and what was left out, and then parses the document with\n"
               "         them and prints what `cascade` prints\n"
               "\n"
               "  --dropped  with book: after the totals, a line for each distinct item that\n"
               "             the CSS reader skipped: `dropped`, how many times, its kind, and\n"
               "             its text; and one for each distinct font-family value that nothing\n"
               "             classified: `unclassed`, how many times, and its names\n"
               "             with sheets: under each document, a line for each item that was\n"
               "             left out:\n"
               "               X kind: text\n"
               "  --in BOOK  with cascade: DOCUMENT and each SHEET are the names of entries in\n"
               "             the EPUB (or other ZIP file) BOOK\n"
               "  --spine    with sheets: the documents are those of the book's spine, in the\n"
               "             order a person reads them, each opened at the position that the\n"
               "             book's package records for it, instead of every file with a\n"
               "             document's name\n"
               "  --by-name  with --spine: look each document up in the ZIP file by its name\n"
               "             instead, to compare what that costs in reads with opening it at\n"
               "             its position\n"
               "  --styles   with cascade or document: print each element's computed style\n"
               "             instead of the declarations that the rules make for it, including\n"
               "             what it inherits from its parent and the defaults of its element\n"
               "             type:\n"
               "               C display: block     its display, if it is not inline\n"
               "               C size: 1500         its text size, in thousandths of the\n"
               "                                    reader's text size\n"
               "               C text: bold italic  its text style\n"
               "               C margin-top: 1.5em  a length, as ems of the reader's text size,\n"
               "                                    pixels and percentages of the page's width,\n"
               "                                    added together\n"
               "             and the other properties by their names; `book` after a value\n"
               "             that comes from the book, and nothing after a default of the\n"
               "             element's type; F lines for its first letter's style\n"
               "  --blocks   with cascade or document: print the blocks of text that the\n"
               "             document becomes, as a bundle stores them, instead of its elements:\n"
               "               B heading 2          a block begins: its kind, and a heading's\n"
               "                                    level\n"
               "               R space-before: 1em  a value of its record: a line for each\n"
               "                                    value that differs from the record of a\n"
               "                                    block for which the book sets nothing\n"
               "               S text bold          the style of the text from here on\n"
               "               L   a line ends (br)       P   a picture (img)\n"
               "               F   the floated text that began the block ends\n"
               "               E   the block ends\n"
               "  --sum      with cascade or document: print one line instead of the elements,\n"
               "             with the checksum (CRC-32) of their lines, how many elements and\n"
               "             lines there were, and the figures of the table and the cascade;\n"
               "             with --styles, also how many languages the document names and how\n"
               "             many times each kind of thing was not applied as written; with\n"
               "             --blocks, also the blocks of each kind, the other counts of the\n"
               "             blocks, and the figures that --styles adds\n"
               "\n"
               "Exits with 0 if all went well, 1 if something could not be read.\n",
               program, program, program, program, program, program, program);
}

std::string Escaped(std::string_view raw) {
  std::string out;
  for (const char ch : raw) {
    if (ch == '\n') {
      out += "\\n";
    } else if (ch == '\t') {
      out += "\\t";
    } else if (ch == '\r') {
      out += "\\r";
    } else if (ch == '\\') {
      out += "\\\\";
    } else {
      out += ch;
    }
  }
  return out;
}

// A number of thousandths, as a decimal: 1500 is "1.5".
std::string Number(std::int32_t thousandths) {
  const std::int64_t value = thousandths;
  const std::int64_t size = value < 0 ? -value : value;
  std::string out = (value < 0 ? "-" : "") + std::to_string(size / 1000);
  if (size % 1000 != 0) {
    std::array<char, 8> fraction{};
    std::snprintf(fraction.data(), fraction.size(), ".%03d", static_cast<int>(size % 1000));
    out += fraction.data();
    while (out.back() == '0') {
      out.pop_back();
    }
  }
  return out;
}

std::string ValueText(const bn::epub::CssValue& value) {
  switch (value.kind) {
    case bn::epub::CssValue::Kind::kKeyword:
      return bn::epub::CssKeywordName(value.keyword);
    case bn::epub::CssValue::Kind::kLength:
      return Number(value.number) + bn::epub::CssUnitName(value.unit);
    case bn::epub::CssValue::Kind::kFamilies: {
      if (value.families.empty()) {
        // From a cascade, which keeps the family class but not the names.
        return bn::epub::CssFamilyClassName(value.familyClass);
      }
      std::string out;
      std::array<char, 256> name{};
      std::string_view rest = value.families;
      for (std::string_view one = bn::epub::CssNextFamily(rest, name); !one.empty();
           one = bn::epub::CssNextFamily(rest, name)) {
        out += (out.empty() ? "" : ", ") + std::string(one);
      }
      return out;
    }
  }
  return "?";
}

std::string SelectorText(const bn::epub::CssSelector& selector) {
  std::string out;
  for (const bn::epub::CssCompound& part : selector.compounds) {
    if (part.combinator == bn::epub::CssCombinator::kDescendant) {
      out += ' ';
    } else if (part.combinator == bn::epub::CssCombinator::kChild) {
      out += " > ";
    } else if (part.combinator == bn::epub::CssCombinator::kAdjacent) {
      out += " + ";
    }
    if (part.element.empty() && part.id.empty() && part.classes.empty() && part.attributes.empty() &&
        !part.firstChild) {
      out += '*';
    }
    out += part.element;
    if (!part.id.empty()) {
      out += "#" + std::string(part.id);
    }
    for (const std::string_view name : part.classes) {
      out += "." + std::string(name);
    }
    for (const bn::epub::CssAttribute& attribute : part.attributes) {
      out += std::string("[") + (attribute.anyPrefix ? "*|" : "") + std::string(attribute.name);
      if (attribute.test != bn::epub::CssAttributeTest::kPresent) {
        out += std::string(bn::epub::CssAttributeTestName(attribute.test)) + "\"" + std::string(attribute.value) +
               "\"" + (attribute.anyCase ? " i" : "");
      }
      out += ']';
    }
    if (part.firstChild) {
      out += ":first-child";
    }
  }
  if (selector.pseudoElement != bn::epub::CssPseudoElement::kNone) {
    out += std::string(" ") + bn::epub::CssPseudoElementName(selector.pseudoElement);
  }
  return out;
}

// Receives what the CSS reader reports and writes it out as lines, or only
// counts the lines and computes their checksum. It also counts what the CSS
// reader skipped, by kind and text.
class Writer final : public bn::epub::CssHandler {
 public:
  explicit Writer(bool print) : print_(print) {}

  void OnRuleBegin() noexcept override { Line("{"); }
  void OnSelector(const bn::epub::CssSelector& selector) noexcept override {
    const std::uint32_t rank = selector.specificity;
    Line("S " + std::to_string(rank >> 16U) + "," + std::to_string((rank >> 8U) & 0xFFU) + "," +
         std::to_string(rank & 0xFFU) + " " + Escaped(SelectorText(selector)));
  }
  void OnDeclaration(const bn::epub::CssDeclaration& declaration) noexcept override {
    Line(std::string("D ") + bn::epub::CssPropertyName(declaration.property) + ": " +
         Escaped(ValueText(declaration.value)) + (declaration.important ? " !important" : ""));
    if (declaration.value.kind == bn::epub::CssValue::Kind::kFamilies) {
      bn::epub::CssFamilyHow how = bn::epub::CssFamilyHow::kNothing;
      const bn::epub::CssFamilyClass familyClass = bn::epub::CssClassOfFamilies(declaration.value.families, how);
      ++families;
      ++familiesOf.at(std::size_t{std::to_underlying(familyClass)});
      ++familiesBy.at(std::size_t{std::to_underlying(how)});
      if (how == bn::epub::CssFamilyHow::kNothing) {
        ++unclassed[Escaped(ValueText(declaration.value))];
      }
    }
  }
  void OnRuleEnd() noexcept override { Line("}"); }
  void OnImport(std::string_view url) noexcept override { Line("I " + Escaped(url)); }
  void OnDropped(CssDropped dropped, std::string_view text) noexcept override {
    const std::string what = Escaped(text.substr(0, std::min(text.size(), kMostDroppedText)));
    Line(std::string("X ") + bn::epub::CssDroppedName(dropped) + ": " + what);
    ++tally[{bn::epub::CssDroppedName(dropped), what}];
  }

  // The checksum of the lines so far, and how many there were.
  std::uint32_t Checksum() const { return checksum_; }
  std::uint32_t Lines() const { return lines_; }
  void Restart() {
    checksum_ = 0;
    lines_ = 0;
  }

  // What the CSS reader skipped, by kind and text, and how many times.
  std::map<std::pair<std::string, std::string>, std::uint32_t> tally;

  // The font-family values reported: how many, how many resolved to each
  // family class, how many were classified in each way (by CssFamilyHow),
  // and the ones that nothing classified, by their names.
  std::uint32_t families = 0;
  std::array<std::uint32_t, bn::epub::kCssFamilyClasses> familiesOf{};
  std::array<std::uint32_t, 3> familiesBy{};
  std::map<std::string, std::uint32_t> unclassed;

 private:
  void Line(const std::string& line) {
    if (print_) {
      // Written by its length, because a sheet may contain a zero byte.
      std::fwrite(line.data(), 1, line.size(), stdout);
      std::fputc('\n', stdout);
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): characters, as the bytes they are.
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(line.data());
    checksum_ = bn::core::Crc32({bytes, line.size()}, checksum_);
    const std::array<std::uint8_t, 1> end = {'\n'};
    checksum_ = bn::core::Crc32(end, checksum_);
    ++lines_;
  }

  bool print_;
  std::uint32_t checksum_ = 0;
  std::uint32_t lines_ = 0;
};

// Passes everything that the CSS reader reports about a sheet to two
// handlers.
class Both final : public bn::epub::CssHandler {
 public:
  Both(bn::epub::CssHandler& first, bn::epub::CssHandler& second) : first_(first), second_(second) {}

  void OnRuleBegin() noexcept override {
    first_.OnRuleBegin();
    second_.OnRuleBegin();
  }
  void OnSelector(const bn::epub::CssSelector& selector) noexcept override {
    first_.OnSelector(selector);
    second_.OnSelector(selector);
  }
  void OnDeclaration(const bn::epub::CssDeclaration& declaration) noexcept override {
    first_.OnDeclaration(declaration);
    second_.OnDeclaration(declaration);
  }
  void OnRuleEnd() noexcept override {
    first_.OnRuleEnd();
    second_.OnRuleEnd();
  }
  void OnImport(std::string_view url) noexcept override {
    first_.OnImport(url);
    second_.OnImport(url);
  }
  void OnDropped(CssDropped dropped, std::string_view text) noexcept override {
    first_.OnDropped(dropped, text);
    second_.OnDropped(dropped, text);
  }

 private:
  bn::epub::CssHandler& first_;
  bn::epub::CssHandler& second_;
};

// The lines that show what the rules resolve to for a document's elements,
// written out, or only counted and checksummed.
class Lines {
 public:
  explicit Lines(bool print) : print_(print) {}

  void Add(const std::string& line) {
    if (print_) {
      std::fwrite(line.data(), 1, line.size(), stdout);
      std::fputc('\n', stdout);
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): characters, as the bytes they are.
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(line.data());
    checksum_ = bn::core::Crc32({bytes, line.size()}, checksum_);
    const std::array<std::uint8_t, 1> end = {'\n'};
    checksum_ = bn::core::Crc32(end, checksum_);
    ++count_;
  }

  std::uint32_t Checksum() const { return checksum_; }
  std::uint32_t Count() const { return count_; }

 private:
  bool print_;
  std::uint32_t checksum_ = 0;
  std::uint32_t count_ = 0;
};

// An amount in units of 1/`over`, as a decimal: 96 with `over` 64 is "1.5".
std::string Part(std::int32_t amount, std::int32_t over) {
  const std::int64_t size = amount < 0 ? -std::int64_t{amount} : amount;
  std::string out = (amount < 0 ? "-" : "") + std::to_string(size / over);
  if (size % over != 0) {
    std::array<char, 12> fraction{};
    std::snprintf(fraction.data(), fraction.size(), ".%06lld",
                  static_cast<long long>((size % over) * 1'000'000 / over));
    out += fraction.data();
    while (out.back() == '0') {
      out.pop_back();
    }
  }
  return out;
}

// A length as its three amounts, with those that are not zero joined by
// `+`: "1.5em+40px".
std::string LengthText(const bn::epub::StyleLength& length) {
  std::string out;
  const auto add = [&out](std::int32_t amount, std::int32_t over, const char* unit) {
    if (amount != 0) {
      out += (out.empty() ? "" : "+") + Part(amount, over) + unit;
    }
  };
  add(length.em, 64, "em");
  add(length.px, 8, "px");
  add(length.percent, 64, "%");
  return out.empty() ? "0" : out;
}

// The names of the text style bits that are set, separated by spaces.
std::string BitsText(std::uint16_t bits) {
  constexpr std::array<const char*, 8> kNames = {"bold",       "italic", "underline", "line-through",
                                                 "small-caps", "raised", "lowered",   "oldstyle-nums"};
  std::string out;
  for (std::size_t i = 0; i < kNames.size(); ++i) {
    if (((std::uint32_t{bits} >> i) & 1U) != 0) {
      out += (out.empty() ? "" : " ") + std::string(kNames.at(i));
    }
  }
  return out;
}

const char* Book(bool fromBook) { return fromBook ? " book" : ""; }

// Walks a document alongside its parser, queries the cascade for each
// element, and writes down the cascade's answer or, with a style stack,
// what the element resolves to.
class Styler final : public bn::epub::XmlHandler {
 public:
  Styler(bn::epub::CssCascade& cascade, Lines& lines, bn::epub::StyleStack* stack = nullptr)
      : cascade_(cascade), lines_(lines), stack_(stack) {}

  void OnStartElement(std::string_view name, const bn::epub::XmlAttributes& attributes) noexcept override {
    bn::epub::CssStyle style;
    bn::epub::CssStyle firstLetter;
    cascade_.Open(name, attributes, style, firstLetter);
    ++elements;
    lines_.Add("< " + Escaped(name));
    if (stack_ == nullptr) {
      Set('P', style);
      Set('F', firstLetter);
      return;
    }
    bn::epub::ElementStyle said;
    stack_->Open(name, attributes, style, firstLetter, said);
    ComesTo(said);
  }
  void OnEndElement(std::string_view /*name*/) noexcept override {
    cascade_.Close();
    if (stack_ != nullptr) {
      stack_->Close();
    }
    lines_.Add(">");
  }
  void OnText(std::string_view /*text*/) noexcept override {}
  void OnEntity(std::string_view /*name*/) noexcept override {}

  std::uint32_t elements = 0;

 private:
  // What the cascade set, in lines that begin with `mark`; and what the
  // element's `::before` and `::after` generate, in lines that begin with
  // `B` and `A`.
  void Set(char mark, const bn::epub::CssStyle& style) {
    using bn::epub::CssProperty;
    for (std::size_t i = 0; i < bn::epub::kCssProperties; ++i) {
      const auto property = static_cast<CssProperty>(i);
      if (style.Has(property) && property != CssProperty::kBeforeContent && property != CssProperty::kAfterContent) {
        lines_.Add(std::string(1, mark) + " " + bn::epub::CssPropertyName(property) + ": " +
                   Escaped(ValueText(style[property])));
      }
    }
    for (const CssProperty property : {CssProperty::kBeforeContent, CssProperty::kAfterContent}) {
      if (style.Has(property)) {
        lines_.Add(std::string(property == CssProperty::kBeforeContent ? "B" : "A") +
                   " content: " + Escaped(ValueText(style[property])));
      }
    }
  }

  // A text style, as lines that begin with `mark`.
  void Text(char mark, const bn::epub::TextStyle& text) {
    const std::string start(1, mark);
    if (text.size != 1000 || text.sizeFromBook) {
      lines_.Add(start + " size: " + std::to_string(text.size) + Book(text.sizeFromBook));
    }
    if (text.bits != 0) {
      lines_.Add(start + " text: " + BitsText(text.bits));
    }
    if (text.fromBook != 0) {
      lines_.Add(start + " text-book: " + BitsText(text.fromBook));
    }
    if (text.family != bn::epub::CssFamilyClass::kUnset || text.familyFromBook) {
      lines_.Add(start + " family: " + bn::epub::CssFamilyClassName(text.family) + Book(text.familyFromBook));
    }
    if (text.language != 0) {
      lines_.Add(start + " language: " + Escaped(stack_->Language(text.language)));
    }
    if (text.transform != bn::epub::StyleTransform::kNone) {
      lines_.Add(start + " transform: " + bn::epub::StyleTransformName(text.transform));
    }
    if (text.letterSpacing != 0) {
      lines_.Add(start + " letter-spacing: " + std::to_string(text.letterSpacing));
    }
  }

  // What an element resolves to: a line for each value that differs from
  // the value that an element with no style, and no element around it,
  // would have.
  void ComesTo(const bn::epub::ElementStyle& said) {
    using bn::epub::StyleDisplay;
    using bn::epub::StyleLineHeight;
    if (said.display != StyleDisplay::kInline) {
      lines_.Add(std::string("C display: ") + bn::epub::StyleDisplayName(said.display));
    }
    if (said.display == StyleDisplay::kNone) {
      return;
    }
    Text('C', said.text);
    if (said.align != bn::epub::StyleAlign::kUnset || said.alignFromBook) {
      lines_.Add(std::string("C align: ") + bn::epub::StyleAlignName(said.align) + Book(said.alignFromBook));
    }
    if (said.hasIndent) {
      lines_.Add("C indent: " + LengthText(said.indent) + Book(said.indentFromBook));
    }
    if (said.lineHeight.kind == StyleLineHeight::Kind::kMultiple) {
      lines_.Add("C line-height: x" + std::to_string(said.lineHeight.multiple) + Book(said.lineHeightFromBook));
    } else if (said.lineHeight.kind == StyleLineHeight::Kind::kLength) {
      lines_.Add("C line-height: " + LengthText(said.lineHeight.length) + Book(said.lineHeightFromBook));
    } else if (said.lineHeightFromBook) {
      lines_.Add("C line-height: normal book");
    }
    if (said.display == StyleDisplay::kListItem) {
      lines_.Add(std::string("C marker: ") + bn::epub::StyleMarkerName(said.marker) + Book(said.markerFromBook));
    }
    if (said.rightToLeft) {
      lines_.Add("C right-to-left");
    }
    if (said.whiteSpace == bn::epub::StyleWhiteSpace::kAsWritten) {
      lines_.Add("C spaces-as-written");
    } else if (said.whiteSpace == bn::epub::StyleWhiteSpace::kLineEnds) {
      lines_.Add("C line-ends-as-written");
    }
    constexpr std::array<const char*, 4> kSides = {"top", "right", "bottom", "left"};
    for (const bool margin : {true, false}) {
      for (std::size_t side = 0; side < kSides.size(); ++side) {
        const bn::epub::StyleLength& length = margin ? said.margin.at(side) : said.padding.at(side);
        const std::uint32_t fromBook = margin ? said.marginFromBook : said.paddingFromBook;
        const bool book = ((fromBook >> side) & 1U) != 0;
        const bool isAuto = margin && ((side == bn::epub::kStyleLeft && said.marginLeftAuto) ||
                                       (side == bn::epub::kStyleRight && said.marginRightAuto));
        if (!length.IsZero() || book) {
          lines_.Add(std::string("C ") + (margin ? "margin-" : "padding-") + kSides.at(side) + ": " +
                     (isAuto ? std::string("auto") : LengthText(length)) + Book(book));
        }
      }
    }
    if (said.hasWidth) {
      lines_.Add("C width: " + LengthText(said.width));
    }
    if (said.hasHeight) {
      lines_.Add("C height: " + LengthText(said.height));
    }
    for (const std::size_t side : {bn::epub::kStyleTop, bn::epub::kStyleBottom}) {
      const bool line = ((std::uint32_t{said.borders} >> side) & 1U) != 0;
      const bool book = ((std::uint32_t{said.bordersFromBook} >> side) & 1U) != 0;
      if (line || book) {
        lines_.Add(std::string("C border-") + kSides.at(side) + (line ? "" : ": none") + Book(book));
      }
    }
    if (said.floated != bn::epub::StyleFloat::kNone) {
      lines_.Add(std::string("C float: ") + (said.floated == bn::epub::StyleFloat::kLeft ? "left" : "right"));
    }
    if (said.breakBefore) {
      lines_.Add("C break-before");
    }
    if (said.breakAfter) {
      lines_.Add("C break-after");
    }
    if (said.keepWithPrevious) {
      lines_.Add("C keep-with-previous");
    }
    if (said.keepWithNext || said.keepWithNextFromBook) {
      lines_.Add(std::string(said.keepWithNext ? "C keep-with-next" : "C keep-with-next: no") +
                 Book(said.keepWithNextFromBook));
    }
    if (said.keepTogether) {
      lines_.Add("C keep-together");
    }
    if (said.before != bn::epub::StyleQuote::kNone) {
      lines_.Add(std::string("C before: ") + bn::epub::StyleQuoteName(said.before));
    }
    if (said.after != bn::epub::StyleQuote::kNone) {
      lines_.Add(std::string("C after: ") + bn::epub::StyleQuoteName(said.after));
    }
    if (said.noQuotes) {
      lines_.Add("C quotes: none");
    }
    if (said.hasFirstLetter) {
      lines_.Add(said.firstLetterFloated ? "F first-letter: floated" : "F first-letter");
      Text('F', said.firstLetter);
    }
  }

  bn::epub::CssCascade& cascade_;
  Lines& lines_;
  bn::epub::StyleStack* stack_;
};

// The memory a style stack receives: room for the languages' tags and for
// 32 elements open at once.
constexpr std::size_t kStyleBytes = bn::epub::StyleStack::kLanguagesBytes + (32 * bn::epub::StyleStack::kLevelBytes);

// What a style stack did not apply as written, as words for the document's
// summary line.
std::string StylesLeftOut(const bn::epub::StyleStack& stack) {
  constexpr std::array<const char*, bn::epub::kStyleLeftOutKinds> kNames = {
      "styles_too_deep", "page_margins", "inherits_of_own", "languages_left_out", "not_shown", "nowraps_wrapped"};
  std::string out = " languages=" + std::to_string(stack.Languages());
  for (std::size_t kind = 0; kind < kNames.size(); ++kind) {
    out += std::string(" ") + kNames.at(kind) + "=" +
           std::to_string(stack.LeftOut(static_cast<bn::epub::StyleLeftOut>(kind)));
  }
  return out;
}

// The memory in which DocumentBlocks finds a document's blocks: room for
// the languages' tags and for 32 elements open at once.
constexpr std::size_t kBlockBytes =
    bn::epub::StyleStack::kLanguagesBytes + (32 * bn::epub::DocumentBlocks::kLevelBytes);

// A text style, as its parts separated by "; ", or "plain" for text that
// nothing has styled.
std::string StyleText(const bn::epub::TextStyle& text, const bn::epub::StyleStack& stack) {
  std::string out;
  const auto add = [&out](const std::string& part) { out += (out.empty() ? "" : "; ") + part; };
  if (text.size != 1000 || text.sizeFromBook) {
    add("size " + std::to_string(text.size) + Book(text.sizeFromBook));
  }
  if (text.bits != 0) {
    add("text " + BitsText(text.bits));
  }
  if (text.fromBook != 0) {
    add("text-book " + BitsText(text.fromBook));
  }
  if (text.family != bn::epub::CssFamilyClass::kUnset || text.familyFromBook) {
    add(std::string("family ") + bn::epub::CssFamilyClassName(text.family) + Book(text.familyFromBook));
  }
  if (text.language != 0) {
    add("language " + Escaped(stack.Language(text.language)));
  }
  if (text.transform != bn::epub::StyleTransform::kNone) {
    add(std::string("transform ") + bn::epub::StyleTransformName(text.transform));
  }
  if (text.letterSpacing != 0) {
    add("letter-spacing " + std::to_string(text.letterSpacing));
  }
  return out.empty() ? "plain" : out;
}

// Walks a document alongside its parser, queries the cascade for each
// element, and writes down the blocks that the document becomes.
class Blocker final : public bn::epub::XmlHandler {
 public:
  Blocker(bn::epub::CssCascade& cascade, Lines& lines, bn::epub::DocumentBlocks& finder)
      : cascade_(cascade), lines_(lines), blocks_(finder) {}

  void OnStartElement(std::string_view name, const bn::epub::XmlAttributes& attributes) noexcept override {
    bn::epub::CssStyle style;
    bn::epub::CssStyle firstLetter;
    cascade_.Open(name, attributes, style, firstLetter);
    ++elements;
    bn::epub::ElementStyle said;
    Tell(blocks_.Open(name, attributes, style, firstLetter, said), 0, attributes.Count(), 0);
    if (bn::epub::IsPicture(name)) {
      Tell(blocks_.Picture(), 'P', 0, 0);
    }
  }
  void OnEndElement(std::string_view /*name*/) noexcept override {
    cascade_.Close();
    Tell(blocks_.Close(), 0, 0, 0);
  }
  void OnText(std::string_view text) noexcept override { Tell(blocks_.Text(text), 'T', 0, text.size()); }
  // An entity counts as one character, whichever character it is.
  void OnEntity(std::string_view /*name*/) noexcept override { Tell(blocks_.Text("&"), 'T', 0, 1); }

  // The counts, as words for the document's summary line.
  std::string Counts() const {
    std::string out = " blocks=" + std::to_string(blocks);
    constexpr std::array<const char*, bn::epub::kBlockKinds> kKinds = {"paragraphs", "headings", "list_items", "rules",
                                                                       "cells"};
    for (std::size_t kind = 0; kind < kKinds.size(); ++kind) {
      out += std::string(" ") + kKinds.at(kind) + "=" + std::to_string(kinds.at(kind));
    }
    out += " line_ends=" + std::to_string(lineEnds) + " pictures=" + std::to_string(pictures) +
           " markers=" + std::to_string(markers) + " first_letters=" + std::to_string(firstLetters) +
           " floated_letters=" + std::to_string(floatedLetters) + " begin_floated=" + std::to_string(beginFloated) +
           " floated=" + std::to_string(floated) + " notes=" + std::to_string(notes) +
           " centered=" + std::to_string(centred) + " in_cells=" + std::to_string(inCells) +
           " tables_left_out=" + std::to_string(blocks_.TablesLeftOut()) +
           " lists_left_out=" + std::to_string(blocks_.ListsLeftOut()) +
           " drawings_left_out=" + std::to_string(blocks_.DrawingsLeftOut()) +
           " markers_left_out=" + std::to_string(blocks_.MarkersLeftOut()) +
           " blocks_most_work=" + std::to_string(mostWork) + " work_over=" + std::to_string(workOver);
    return out;
  }

  std::uint32_t elements = 0;
  std::uint32_t blocks = 0;
  std::array<std::uint32_t, bn::epub::kBlockKinds> kinds{};
  std::uint32_t lineEnds = 0;
  std::uint32_t pictures = 0;
  std::uint32_t markers = 0;
  std::uint32_t firstLetters = 0;
  std::uint32_t floatedLetters = 0;
  std::uint32_t beginFloated = 0;
  std::uint32_t floated = 0;
  std::uint32_t notes = 0;  // Blocks that are a note's text.
  std::uint32_t centred = 0;
  std::uint32_t inCells = 0;  // Blocks begun inside a table's cell.
  std::uint32_t mostWork = 0;
  std::uint32_t workOver = 0;  // Calls that did more work than their bound allows.

 private:
  // Writes down what a call did to the blocks. `content` is T for text, P
  // for a picture, and 0 for an element.
  void Tell(const bn::epub::BlockChange& change, char content, std::size_t attributes, std::size_t textBytes) {
    mostWork = std::max(mostWork, blocks_.Work());
    workOver += blocks_.Work() > bn::epub::DocumentBlocks::MostWorkFor(attributes, textBytes, blocks_.Levels()) ? 1 : 0;
    if (change.ends) {
      lines_.Add("E");
    }
    if (change.empty) {
      // A block of one empty line, for an item with nothing in it.
      Begins(blocks_.Record());
      lines_.Add("L");
      lines_.Add("E");
      ++lineEnds;
      styled_ = false;
    }
    if (change.begins) {
      Begins(blocks_.Record());
      styled_ = false;
    }
    if (change.lineEnds) {
      lines_.Add("L");
      ++lineEnds;
    }
    if (change.floatEnds) {
      lines_.Add("F");
    }
    if (content == 'P' && change.shown) {
      lines_.Add("P");
      ++pictures;
    }
    if (content == 'T' && change.shown) {
      const bn::epub::TextStyle style = blocks_.TextNow();
      if (!styled_ || !(style == style_)) {
        lines_.Add("S " + StyleText(style, blocks_.Styles()));
        style_ = style;
        styled_ = true;
      }
    }
  }

  // A block begins: writes its kind, and a line for each field of its
  // record that differs from the field of a block with no style.
  void Begins(const bn::epub::BlockRecord& record) {
    using bn::epub::StyleLineHeight;
    ++blocks;
    ++kinds.at(std::size_t{std::to_underlying(record.kind)});
    lines_.Add(std::string("B ") + bn::epub::BlockKindName(record.kind) +
               (record.headingLevel != 0 ? " " + std::to_string(record.headingLevel) : ""));
    if (record.align != bn::epub::StyleAlign::kUnset || record.alignFromBook) {
      lines_.Add(std::string("R align: ") + bn::epub::StyleAlignName(record.align) + Book(record.alignFromBook));
    }
    if (record.rightToLeft) {
      lines_.Add("R right-to-left");
    }
    if (record.spacesAsWritten) {
      lines_.Add("R spaces-as-written");
    }
    if (record.size != 1000 || record.sizeFromBook) {
      lines_.Add("R size: " + std::to_string(record.size) + Book(record.sizeFromBook));
    }
    if (record.lineHeight.kind == StyleLineHeight::Kind::kMultiple) {
      lines_.Add("R line-height: x" + std::to_string(record.lineHeight.multiple) + Book(record.lineHeightFromBook));
    } else if (record.lineHeight.kind == StyleLineHeight::Kind::kLength) {
      lines_.Add("R line-height: " + LengthText(record.lineHeight.length) + Book(record.lineHeightFromBook));
    } else if (record.lineHeightFromBook) {
      lines_.Add("R line-height: normal book");
    }
    if (record.hasIndent) {
      lines_.Add("R indent: " + LengthText(record.indent) + Book(record.indentFromBook));
    }
    if (!record.marginLeft.IsZero() || record.marginLeftFromBook) {
      lines_.Add("R margin-left: " + LengthText(record.marginLeft) + Book(record.marginLeftFromBook));
    }
    if (!record.marginRight.IsZero() || record.marginRightFromBook) {
      lines_.Add("R margin-right: " + LengthText(record.marginRight) + Book(record.marginRightFromBook));
    }
    if (!record.spaceBefore.IsZero() || record.spaceBeforeFromBook) {
      lines_.Add("R space-before: " + LengthText(record.spaceBefore) + Book(record.spaceBeforeFromBook));
    }
    if (record.breakBefore) {
      lines_.Add("R break-before");
    }
    if (record.keepWithPrevious) {
      lines_.Add(std::string("R keep-with-previous") + Book(record.keepWithPreviousFromBook));
    }
    if (record.keepWithNext || record.keepWithNextFromBook) {
      lines_.Add(std::string(record.keepWithNext ? "R keep-with-next" : "R keep-with-next: no") +
                 Book(record.keepWithNextFromBook));
    }
    if (record.keepTogether) {
      lines_.Add("R keep-together");
    }
    if (record.floated) {
      lines_.Add("R floated");
      ++floated;
    }
    if (record.note) {
      lines_.Add("R note");
      ++notes;
    }
    if (record.centred) {
      lines_.Add("R centered: " + LengthText(record.width));
      ++centred;
    }
    if (record.kind == bn::epub::BlockKind::kRule && (record.ruleLine || record.ruleLineFromBook)) {
      lines_.Add(std::string(record.ruleLine ? "R rule-line" : "R rule-line: none") + Book(record.ruleLineFromBook));
    }
    if (record.quoteDepth != 0) {
      lines_.Add("R quote-depth: " + std::to_string(record.quoteDepth));
    }
    if (record.listDepth != 0) {
      lines_.Add("R list-depth: " + std::to_string(record.listDepth));
    }
    if (record.hasMarker) {
      lines_.Add(std::string("R marker: ") + bn::epub::StyleMarkerName(record.marker) + " " +
                 std::to_string(record.number) + Book(record.markerFromBook));
      ++markers;
      for (std::size_t i = 0; i < record.outerMarkers; ++i) {
        const bn::epub::BlockOuterMarker& outer = record.outer.at(i);
        lines_.Add(std::string("R outer-marker: ") + bn::epub::StyleMarkerName(outer.marker) + " " +
                   std::to_string(outer.number) + " " + LengthText(outer.offset));
        ++markers;
      }
    }
    if (record.hasFirstLetter) {
      lines_.Add(std::string(record.firstLetterFloated ? "R first-letter floated: " : "R first-letter: ") +
                 StyleText(record.firstLetter, blocks_.Styles()));
      ++firstLetters;
      floatedLetters += record.firstLetterFloated ? 1 : 0;
    }
    if (record.beginsFloated) {
      lines_.Add("R begins-floated");
      ++beginFloated;
    }
    if (record.inCell) {
      lines_.Add("R cell: table " + std::to_string(record.table) + " row " + std::to_string(record.row) + " column " +
                 std::to_string(record.column) + " spans " + std::to_string(record.rowSpan) + "x" +
                 std::to_string(record.columnSpan) + (record.headerCell ? " header" : "") + " depth " +
                 std::to_string(record.tableDepth));
      ++inCells;
    }
  }

  bn::epub::CssCascade& cascade_;
  Lines& lines_;
  bn::epub::DocumentBlocks& blocks_;
  bool styled_ = false;  // A style has been written since the block began.
  bn::epub::TextStyle style_;
};

// Walks through a document, which `source` reads from its start, for its
// blocks, which `blocker` writes down. DocumentBlocks numbers the items of a
// reversed list with no `start` only on a second walk through the document
// (DocumentBlocks::NeedsAgain()). So a first walk writes down nothing, and the
// second, through what `open` returns, begins DocumentBlocks again or afresh.
// The cascade begins with `sheets` for each walk.
template <typename Open>
bn::epub::XmlStatus WalkForBlocks(bn::epub::XmlParser& parser, bn::core::ByteSource& source, Open open,
                                  bn::epub::CssCascade& cascade, std::span<const std::uint8_t> sheets,
                                  bn::epub::DocumentBlocks& blocks, Blocker& blocker) {
  Lines unseen(false);
  Blocker first(cascade, unseen, blocks);
  blocks.Begin();
  const bn::epub::XmlStatus status = parser.Parse(source, first);
  bn::core::ByteSource* again = open();
  if (again == nullptr) {
    return status == bn::epub::XmlStatus::kOk ? bn::epub::XmlStatus::kSourceFailed : status;
  }
  cascade.Begin(sheets);
  if (blocks.NeedsAgain()) {
    blocks.BeginAgain();
  } else {
    blocks.Begin();
  }
  return parser.Parse(*again, blocker);
}

// What `cascade` and `document` print about a document.
enum class Show : std::uint8_t { kRules, kStyles, kBlocks };

std::uint32_t DroppedInAll(const CssReader& reader) {
  std::uint32_t all = 0;
  for (std::size_t kind = 0; kind < bn::epub::kCssDroppedKinds; ++kind) {
    all += reader.Dropped(static_cast<CssDropped>(kind));
  }
  return all;
}

int Rules(const std::string& path) {
  bn::tools::OneFile storage(path);
  std::array<std::uint8_t, 4096> buffer{};
  bn::core::BlockFile file{buffer};
  if (storage.Start() != StorageStatus::kOk ||
      file.Open(storage, "/css", bn::core::OpenMode::kRead) != StorageStatus::kOk) {
    std::fprintf(stderr, "error: cannot read %s\n", path.c_str());
    return 1;
  }
  Writer writer(true);
  CssReader reader;
  if (reader.Read(file, writer) != CssStatus::kOk) {
    std::fprintf(stderr, "error: %s: %s\n", path.c_str(), bn::epub::CssStatusName(reader.Status()));
    return 1;
  }
  return 0;
}

int Style(std::string_view text) {
  Writer writer(true);
  bn::epub::ReadCssDeclarations(text, writer);
  return 0;
}

const char* HowName(bn::epub::CssFamilyHow how) {
  switch (how) {
    case bn::epub::CssFamilyHow::kNothing:
      return "-";
    case bn::epub::CssFamilyHow::kKeyword:
      return "keyword";
    case bn::epub::CssFamilyHow::kName:
      return "name";
  }
  return "?";
}

// The family class of each name in a font-family value, and the family
// class that the value resolves to.
int Family(std::string_view text) {
  std::array<char, bn::epub::kCssMostFamilyName> name{};
  std::string_view rest = text;
  for (std::string_view one = bn::epub::CssNextFamily(rest, name); !one.empty();
       one = bn::epub::CssNextFamily(rest, name)) {
    bn::epub::CssFamilyHow how = bn::epub::CssFamilyHow::kNothing;
    const bn::epub::CssFamilyClass familyClass = bn::epub::CssClassOfFamily(one, how);
    const std::string shown = Escaped(one);
    std::printf("N %s: %s%s%s\n", shown.c_str(),
                how == bn::epub::CssFamilyHow::kNothing ? "" : bn::epub::CssFamilyClassName(familyClass),
                how == bn::epub::CssFamilyHow::kNothing ? "" : " ", HowName(how));
  }
  std::printf("class %s\n", bn::epub::CssFamilyClassName(bn::epub::CssClassOfFamilies(text)));
  return 0;
}

// Every known name, with its family class.
int FamilyNames() {
  for (const bn::epub::CssKnownFamily& known : bn::epub::CssKnownFamilies()) {
    const std::string name(known.name);
    std::printf("%s %s%s\n",
                known.familyClass == bn::epub::CssFamilyClass::kUnset ? "nothing"
                                                                      : bn::epub::CssFamilyClassName(known.familyClass),
                name.c_str(), known.wholeWord ? " word" : "");
  }
  return 0;
}

bool HasCssEnding(std::string_view name) {
  constexpr std::string_view kEnding = ".css";
  return name.size() > kEnding.size() && bn::core::EndsWithButForCase(name, kEnding);
}

int Book(const std::string& path, bool printDropped) {
  bn::tools::OneFile storage(path);
  std::array<std::uint8_t, 4096> directoryBuffer{};
  std::array<std::uint8_t, 4096> entryBuffer{};
  bn::core::BlockFile directory{directoryBuffer};
  bn::core::BlockFile entries{entryBuffer};
  bn::epub::ZipArchive archive;
  if (storage.Start() != StorageStatus::kOk ||
      directory.Open(storage, "/zip", bn::core::OpenMode::kRead) != StorageStatus::kOk ||
      entries.Open(storage, "/zip", bn::core::OpenMode::kRead) != StorageStatus::kOk) {
    std::fprintf(stderr, "error: cannot read %s\n", path.c_str());
    return 1;
  }
  if (const ZipStatus status = archive.Open(directory); status != ZipStatus::kOk) {
    std::fprintf(stderr, "error: %s: %s\n", path.c_str(), bn::epub::ZipStatusName(status));
    return 1;
  }
  std::vector<std::uint8_t> window(bn::core::Inflater::kWindowBytes);
  bn::epub::ZipEntryReader entryReader{window};
  std::vector<char> name(65536);

  Writer writer(false);
  // Every sheet's rules also go into one table, as large as a table can
  // be, to measure the memory that keeping them requires.
  std::vector<std::uint8_t> tableMemory(bn::epub::CssRules::kMaxBytes);
  bn::epub::CssRules table(tableMemory);
  Both both(writer, table);
  std::uint32_t unnumbered = 0;  // Sheets beyond the most that a table numbers.
  CssReader reader;
  bn::epub::ZipArchive::Cursor cursor;
  std::uint32_t sheets = 0;
  std::uint32_t failed = 0;
  std::uint64_t bytes = 0;
  std::uint32_t rules = 0;
  std::uint32_t declarations = 0;
  std::uint32_t dropped = 0;
  for (;;) {
    bn::epub::ZipEntry entry;
    const ZipStatus next = archive.Next(cursor, entry, name);
    if (next == ZipStatus::kEnd) {
      break;
    }
    if (next != ZipStatus::kOk && next != ZipStatus::kUnsupported) {
      std::fprintf(stderr, "error: %s: cannot read the ZIP directory: %s\n", path.c_str(),
                   bn::epub::ZipStatusName(next));
      return 1;
    }
    const std::string_view entryName(name.data(), std::min<std::size_t>(entry.nameLength, name.size()));
    if (!HasCssEnding(entryName)) {
      continue;
    }
    ++sheets;
    writer.Restart();
    const bool opened = next == ZipStatus::kOk && entryReader.Open(entries, entry) == ZipStatus::kOk;
    std::uint8_t number = 0;
    const bool numbered = table.BeginSheet(number);
    unnumbered += numbered ? 0 : 1;
    const bool read =
        opened && reader.Read(entryReader, both) == CssStatus::kOk && entryReader.Status() == ZipStatus::kOk;
    table.EndSheet();
    if (!read) {
      std::printf("unreadable -------- %6u %6u %6u %s\n", 0U, 0U, 0U, Escaped(entryName).c_str());
      ++failed;
      continue;
    }
    bytes += entry.size;
    rules += reader.Rules();
    declarations += reader.Declarations();
    dropped += DroppedInAll(reader);
    std::printf("ok %08x %6u %6u %6u %s\n", static_cast<unsigned>(writer.Checksum()),
                static_cast<unsigned>(reader.Rules()), static_cast<unsigned>(reader.Declarations()),
                static_cast<unsigned>(DroppedInAll(reader)), Escaped(entryName).c_str());
  }
  const auto of = [&writer](bn::epub::CssFamilyClass familyClass) {
    return static_cast<unsigned>(writer.familiesOf.at(std::size_t{std::to_underlying(familyClass)}));
  };
  const auto by = [&writer](bn::epub::CssFamilyHow how) {
    return static_cast<unsigned>(writer.familiesBy.at(std::size_t{std::to_underlying(how)}));
  };
  std::printf(
      "css_families=%u css_families_keyword=%u css_families_name=%u css_families_unclassed=%u "
      "css_families_serif=%u css_families_sans=%u css_families_mono=%u css_families_script=%u css_families_other=%u\n",
      static_cast<unsigned>(writer.families), by(bn::epub::CssFamilyHow::kKeyword), by(bn::epub::CssFamilyHow::kName),
      by(bn::epub::CssFamilyHow::kNothing), of(bn::epub::CssFamilyClass::kSerif), of(bn::epub::CssFamilyClass::kSans),
      of(bn::epub::CssFamilyClass::kMono), of(bn::epub::CssFamilyClass::kScript), of(bn::epub::CssFamilyClass::kOther));
  std::printf("css_sheets=%u css_failed=%u css_bytes=%llu css_rules=%u css_declarations=%u css_dropped=%u\n",
              static_cast<unsigned>(sheets), static_cast<unsigned>(failed), static_cast<unsigned long long>(bytes),
              static_cast<unsigned>(rules), static_cast<unsigned>(declarations), static_cast<unsigned>(dropped));
  std::printf(
      "css_table_bytes=%zu css_table_names=%zu css_table_nodes=%zu css_table_rules=%u css_table_selectors=%u "
      "css_table_left_out=%u css_table_sheets_left_out=%u\n",
      table.Bytes(), table.Names(), table.Nodes(), static_cast<unsigned>(table.Rules()),
      static_cast<unsigned>(table.Selectors()), static_cast<unsigned>(table.LeftOutForRoom() + table.LeftOutForNodes()),
      static_cast<unsigned>(unnumbered));
  if (printDropped) {
    for (const auto& [what, count] : writer.tally) {
      std::printf("dropped %u %s: ", static_cast<unsigned>(count), what.first.c_str());
      std::fwrite(what.second.data(), 1, what.second.size(), stdout);
      std::fputc('\n', stdout);
    }
    for (const auto& [names, count] : writer.unclassed) {
      std::printf("unclassed %u family: ", static_cast<unsigned>(count));
      std::fwrite(names.data(), 1, names.size(), stdout);
      std::fputc('\n', stdout);
    }
  }
  return failed == 0 ? 0 : 1;
}

// What `cascade` reads from: files on the computer, or the entries of one
// ZIP file.
class Reading {
 public:
  explicit Reading(const std::string& book) : inBook_(!book.empty()), storage_(book) {}

  // Opens the book, if there is one.
  bool Start() {
    if (!inBook_) {
      return true;
    }
    return storage_.Start() == StorageStatus::kOk &&
           directory_.Open(storage_, "/zip", bn::core::OpenMode::kRead) == StorageStatus::kOk &&
           entries_.Open(storage_, "/zip", bn::core::OpenMode::kRead) == StorageStatus::kOk &&
           archive_.Open(directory_) == ZipStatus::kOk;
  }

  // Returns the source for the file at `name`, or null if it cannot be
  // read. The source stays valid until the next call.
  bn::core::ByteSource* Open(const std::string& name) {
    if (inBook_) {
      bn::epub::ZipEntry entry;
      if (archive_.Find(name, entry) != ZipStatus::kOk || entryReader_.Open(entries_, entry) != ZipStatus::kOk) {
        return nullptr;
      }
      return &entryReader_;
    }
    file_.emplace(name);
    fileBlock_.emplace(fileBuffer_);
    if (file_->Start() != StorageStatus::kOk ||
        fileBlock_->Open(*file_, "/file", bn::core::OpenMode::kRead) != StorageStatus::kOk) {
      return nullptr;
    }
    return &*fileBlock_;
  }

  // Whether the file opened last was read without a fault in the ZIP file.
  bool Sound() const { return !inBook_ || entryReader_.Status() == ZipStatus::kOk; }

 private:
  bool inBook_;
  bn::tools::OneFile storage_;
  std::array<std::uint8_t, 4096> directoryBuffer_{};
  std::array<std::uint8_t, 4096> entryBuffer_{};
  std::array<std::uint8_t, 4096> fileBuffer_{};
  bn::core::BlockFile directory_{directoryBuffer_};
  bn::core::BlockFile entries_{entryBuffer_};
  bn::epub::ZipArchive archive_;
  std::vector<std::uint8_t> window_ = std::vector<std::uint8_t>(bn::core::Inflater::kWindowBytes);
  bn::epub::ZipEntryReader entryReader_{window_};
  std::optional<bn::tools::OneFile> file_;
  std::optional<bn::core::BlockFile> fileBlock_;
};

int Cascade(const std::string& book, bool sum, Show show, const std::string& document,
            const std::vector<std::string>& sheets) {
  Reading reading(book);
  if (!reading.Start()) {
    std::fprintf(stderr, "error: cannot read %s\n", book.c_str());
    return 1;
  }

  // The rules of every sheet, in a table as large as a table can be.
  std::vector<std::uint8_t> tableMemory(bn::epub::CssRules::kMaxBytes);
  bn::epub::CssRules table(tableMemory);
  std::vector<std::uint8_t> numbers;
  CssReader reader;
  for (const std::string& sheet : sheets) {
    bn::core::ByteSource* source = reading.Open(sheet);
    std::uint8_t number = 0;
    if (source == nullptr || !table.BeginSheet(number)) {
      std::fprintf(stderr, "error: cannot read %s\n", sheet.c_str());
      return 1;
    }
    const bool read = reader.Read(*source, table) == CssStatus::kOk && reading.Sound();
    table.EndSheet();
    if (!read) {
      std::fprintf(stderr, "error: %s: %s\n", sheet.c_str(), bn::epub::CssStatusName(reader.Status()));
      return 1;
    }
    numbers.push_back(number);
  }

  bn::core::ByteSource* source = reading.Open(document);
  if (source == nullptr) {
    std::fprintf(stderr, "error: cannot read %s\n", document.c_str());
    return 1;
  }
  std::vector<std::uint8_t> cascadeMemory(kCascadeBytes);
  bn::epub::CssCascade cascade(table, cascadeMemory);
  cascade.Begin(numbers);
  Lines lines(!sum);
  std::vector<std::uint8_t> styleMemory(kStyleBytes);
  bn::epub::StyleStack stack(styleMemory);
  stack.Begin();
  Styler styler(cascade, lines, show == Show::kStyles ? &stack : nullptr);
  std::vector<std::uint8_t> blockMemory(kBlockBytes);
  bn::epub::DocumentBlocks blocks(blockMemory);
  Blocker blocker(cascade, lines, blocks);
  std::vector<std::uint8_t> parserMemory(kParserBytes);
  bn::epub::XmlParser parser(parserMemory);
  const bn::epub::XmlStatus status =
      show == Show::kBlocks ? WalkForBlocks(
                                  parser, *source, [&reading, &document] { return reading.Open(document); }, cascade,
                                  numbers, blocks, blocker)
                            : parser.Parse(*source, styler);
  if (status != bn::epub::XmlStatus::kOk || !reading.Sound()) {
    std::fprintf(stderr, "error: %s: %s at line %u\n", document.c_str(), bn::epub::XmlStatusName(status),
                 static_cast<unsigned>(parser.Line()));
    return 1;
  }
  if (sum) {
    std::printf(
        "%s %08x elements=%u lines=%u table_bytes=%zu nodes=%zu level_bytes=%zu left_out=%u too_deep=%u "
        "too_many_classes=%u too_many_tests=%u most_work=%llu%s\n",
        show == Show::kBlocks   ? "blocks"
        : show == Show::kStyles ? "styles"
                                : "cascade",
        static_cast<unsigned>(lines.Checksum()), static_cast<unsigned>(styler.elements + blocker.elements),
        static_cast<unsigned>(lines.Count()), table.Bytes(), table.Nodes(), cascade.LevelBytes(),
        static_cast<unsigned>(table.LeftOutForRoom() + table.LeftOutForNodes()),
        static_cast<unsigned>(cascade.TooDeep()), static_cast<unsigned>(cascade.TooManyClasses()),
        static_cast<unsigned>(cascade.TooManyTests()), static_cast<unsigned long long>(cascade.MostWork()),
        show == Show::kBlocks   ? (blocker.Counts() + StylesLeftOut(blocks.Styles())).c_str()
        : show == Show::kStyles ? StylesLeftOut(stack).c_str()
                                : "");
  }
  return 0;
}

// A book, opened so that its documents and sheets can be read: the ZIP
// file, and its entries as a book's files.
class OpenBook {
 public:
  explicit OpenBook(const std::string& path) : storage_(path) {}

  bool Start() {
    return storage_.Start() == StorageStatus::kOk &&
           directory_.Open(storage_, "/zip", bn::core::OpenMode::kRead) == StorageStatus::kOk &&
           entries_.Open(storage_, "/zip", bn::core::OpenMode::kRead) == StorageStatus::kOk &&
           archive_.Open(directory_) == ZipStatus::kOk;
  }

  bn::epub::ZipBookFiles& Files() { return files_; }
  // The objects that the book is read through, for code that reads its
  // package.
  bn::epub::ZipArchive& Archive() { return archive_; }
  bn::core::BlockFile& Entries() { return entries_; }
  bn::epub::ZipEntryReader& Reader() { return entryReader_; }
  // The number of reads of the file so far, and the bytes they returned.
  std::uint32_t Reads() const { return storage_.Reads(); }
  std::uint64_t ReadBytes() const { return storage_.ReadBytes(); }

  // Adds the names of its documents to `names`, in the ZIP file's order.
  // Returns false if its directory cannot be read.
  bool Documents(std::vector<std::string>& names) {
    std::vector<char> name(65536);
    bn::epub::ZipArchive::Cursor cursor;
    for (;;) {
      bn::epub::ZipEntry entry;
      const ZipStatus next = archive_.Next(cursor, entry, name);
      if (next == ZipStatus::kEnd) {
        return true;
      }
      if (next != ZipStatus::kOk && next != ZipStatus::kUnsupported) {
        return false;
      }
      const std::string entryName(name.data(), std::min<std::size_t>(entry.nameLength, name.size()));
      if (bn::core::EndsWithButForCase(entryName, ".xhtml") || bn::core::EndsWithButForCase(entryName, ".html") ||
          bn::core::EndsWithButForCase(entryName, ".htm")) {
        names.push_back(entryName);
      }
    }
  }

 private:
  bn::tools::OneFile storage_;
  std::array<std::uint8_t, 4096> directoryBuffer_{};
  std::array<std::uint8_t, 4096> entryBuffer_{};
  bn::core::BlockFile directory_{directoryBuffer_};
  bn::core::BlockFile entries_{entryBuffer_};
  bn::epub::ZipArchive archive_;
  std::vector<std::uint8_t> window_ = std::vector<std::uint8_t>(bn::core::Inflater::kWindowBytes);
  bn::epub::ZipEntryReader entryReader_{window_};
  bn::epub::ZipBookFiles files_{archive_, entries_, entryReader_};
};

// What finding a document's sheets needs besides the book, and the
// listener that receives what was left out.
class Finder final : public bn::epub::SheetsListener {
 public:
  explicit Finder(bn::epub::BookFiles& files) : sheets(files, parser, reader, table, names_, style_) {
    sheets.SetListener(this);
    sheets.BeginBook();
  }

  void OnSheetRead(std::string_view /*path*/, std::uint8_t /*sheet*/,
                   const bn::epub::CssReader& /*reader*/) noexcept override {}
  void OnLeftOut(bn::epub::SheetLeftOut what, std::string_view text) noexcept override {
    leftOut.push_back(std::string("X ") + bn::epub::SheetLeftOutName(what) + ": " + Escaped(text));
  }

  // The lines for the document's sheets, in the order of its list.
  std::vector<std::string> SheetLines() const {
    std::vector<std::string> lines;
    const std::span<const std::uint8_t> list = sheets.Sheets();
    for (std::size_t i = 0; i < list.size(); ++i) {
      const bool own = sheets.HasOwnStyle() && i + 1 == list.size();
      lines.push_back("S " + (own ? std::string("<style>") : Escaped(sheets.PathOf(list[i]))));
    }
    return lines;
  }

  std::uint32_t LeftOutInAll() const {
    std::uint32_t all = 0;
    for (std::size_t kind = 0; kind < bn::epub::kSheetLeftOutKinds; ++kind) {
      all += sheets.LeftOut(static_cast<bn::epub::SheetLeftOut>(kind));
    }
    return all;
  }

 private:
  std::vector<std::uint8_t> parserMemory_ = std::vector<std::uint8_t>(kParserBytes);
  std::vector<std::uint8_t> tableMemory_ = std::vector<std::uint8_t>(bn::epub::CssRules::kMaxBytes);
  std::vector<char> names_ = std::vector<char>(bn::epub::DocumentSheets::kNamesBytes);
  std::vector<std::uint8_t> style_ = std::vector<std::uint8_t>(bn::epub::DocumentSheets::kStyleBytes);

 public:
  bn::epub::XmlParser parser{parserMemory_};
  CssReader reader;
  bn::epub::CssRules table{tableMemory_};
  bn::epub::DocumentSheets sheets;
  // What was left out for the current document, a line for each.
  std::vector<std::string> leftOut;
};

void PrintLines(const std::vector<std::string>& lines) {
  for (const std::string& line : lines) {
    std::fwrite(line.data(), 1, line.size(), stdout);
    std::fputc('\n', stdout);
  }
}

// Which documents `sheets` visits, and how it reaches each one.
enum class Through : std::uint8_t {
  kNames,        // Every file with a document's name, in the ZIP file's order, each found by its name.
  kSpine,        // The spine in reading order, each opened from where the package states it is.
  kSpineByName,  // The spine in reading order, each found by its name.
};

int Sheets(const std::string& path, bool printDropped, Through through) {
  OpenBook book(path);
  if (!book.Start()) {
    std::fprintf(stderr, "error: cannot read %s\n", path.c_str());
    return 1;
  }
  Finder finder(book.Files());

  // The documents: their names, or, for a spine, where each one is.
  std::vector<std::string> documents;
  std::vector<std::uint32_t> places;
  std::uint32_t absent = 0;
  if (through == Through::kNames) {
    if (!book.Documents(documents)) {
      std::fprintf(stderr, "error: cannot read %s\n", path.c_str());
      return 1;
    }
  } else {
    std::vector<std::uint8_t> packageMemory(kPackageBytes);
    bn::epub::Package package(packageMemory);
    const bn::epub::PackageStatus read = package.Read(book.Archive(), book.Entries(), book.Reader(), finder.parser);
    if (read != bn::epub::PackageStatus::kOk) {
      std::fprintf(stderr, "error: %s: %s\n", path.c_str(), bn::epub::PackageStatusName(read));
      return 1;
    }
    for (const bn::epub::SpineItem& item : package.Spine()) {
      if (item.present) {
        places.push_back(item.record);
      } else {
        ++absent;  // The package names a document that the book does not have.
      }
    }
    // Then compute the package's checksum and read the book's table of
    // contents, as the book check does before it finds any sheets. The file's
    // buffers then hold the same bytes when the finding begins as they do in
    // the book check, and the reads that follow are the same.
    if (!bn::epub::PackageChecksum(package, book.Archive())) {
      std::fprintf(stderr, "error: cannot read %s\n", path.c_str());
      return 1;
    }
    bn::epub::TocReader toc;
    bn::epub::TocDigest contents;
    static_cast<void>(toc.Read(package, book.Entries(), book.Reader(), finder.parser, contents));
  }

  // What follows is the finding itself, whose reads the tool counts
  // separately.
  const std::uint32_t readsBefore = book.Reads();
  const std::uint64_t readBytesBefore = book.ReadBytes();
  bn::epub::SheetsDigest digest;
  // A name longer than a book's path may be cannot name a readable
  // document, so as much of the name as fits stands for it.
  std::vector<char> name(bn::epub::kMaxBookPath);
  const std::size_t count = through == Through::kNames ? documents.size() : places.size();
  for (std::size_t index = 0; index < count; ++index) {
    finder.leftOut.clear();
    std::string document;
    bool opened = true;
    if (through == Through::kNames) {
      document = documents[index];
      static_cast<void>(finder.sheets.Find(document));
    } else {
      std::size_t length = 0;
      bn::epub::ZipEntry place;
      if (book.Archive().ReadEntry(places[index], place) != ZipStatus::kOk) {
        opened = false;
      } else if (through == Through::kSpine) {
        // Open the document from its place, as the book check does, and
        // read its name where its reading begins.
        bn::core::ByteSource* const source = book.Files().OpenAt(place, name, length);
        document = std::string(name.data(), length);
        opened = source != nullptr;
        if (opened) {
          static_cast<void>(finder.sheets.Find(document, *source));
        }
      } else {
        // Read its name from its place, and then find the document by that
        // name.
        const ZipStatus named = bn::epub::ReadZipEntryName(book.Entries(), place, name, length);
        opened = named == ZipStatus::kOk && length <= name.size();
        document = named == ZipStatus::kOk ? std::string(name.data(), std::min(length, name.size())) : std::string();
        if (opened) {
          static_cast<void>(finder.sheets.Find(document));
        }
      }
    }
    PrintLines({"D " + Escaped(document)});
    if (!opened) {
      digest.AddUnopened(document);
      continue;
    }
    digest.Add(document, finder.sheets);
    if (finder.sheets.Status() != bn::epub::SheetsStatus::kOk) {
      continue;
    }
    PrintLines(finder.SheetLines());
    if (printDropped) {
      PrintLines(finder.leftOut);
    }
  }
  // Without the current document's own rules, the table holds what the
  // book's sheets occupy.
  finder.sheets.Begin({});
  std::printf(
      "sheets_documents=%u sheets_unopened=%u sheets_given=%llu sheets_read=%zu sheets_names_bytes=%zu "
      "sheets_left_out=%u sheets_own=%u sheets_absent=%u sheets_checksum=%08x\n",
      static_cast<unsigned>(digest.Documents()), static_cast<unsigned>(digest.Unopened()),
      static_cast<unsigned long long>(digest.Given()), finder.sheets.SheetsRead(), finder.sheets.NamesBytes(),
      static_cast<unsigned>(finder.LeftOutInAll()), static_cast<unsigned>(digest.WithOwnStyle()),
      static_cast<unsigned>(absent), static_cast<unsigned>(digest.Checksum()));
  std::printf("sheets_reads=%u sheets_read_bytes=%llu\n", static_cast<unsigned>(book.Reads() - readsBefore),
              static_cast<unsigned long long>(book.ReadBytes() - readBytesBefore));
  // Each kind of thing that was left out, with its count; no kinds if
  // nothing was left out.
  std::string kinds = "left_out";
  for (std::size_t kind = 0; kind < bn::epub::kSheetLeftOutKinds; ++kind) {
    const auto what = static_cast<bn::epub::SheetLeftOut>(kind);
    if (finder.sheets.LeftOut(what) == 0) {
      continue;
    }
    std::string kindName = bn::epub::SheetLeftOutName(what);
    std::replace(kindName.begin(), kindName.end(), ' ', '_');
    kinds += " " + kindName + "=" + std::to_string(finder.sheets.LeftOut(what));
  }
  PrintLines({kinds});
  std::printf(
      "css_table_bytes=%zu css_table_names=%zu css_table_nodes=%zu css_table_rules=%u css_table_selectors=%u "
      "css_table_left_out=%u\n",
      finder.table.Bytes(), finder.table.Names(), finder.table.Nodes(), static_cast<unsigned>(finder.table.Rules()),
      static_cast<unsigned>(finder.table.Selectors()),
      static_cast<unsigned>(finder.table.LeftOutForRoom() + finder.table.LeftOutForNodes()));
  return 0;
}

int Document(const std::string& path, bool sum, Show show, const std::string& document) {
  OpenBook book(path);
  if (!book.Start()) {
    std::fprintf(stderr, "error: cannot read %s\n", path.c_str());
    return 1;
  }
  Finder finder(book.Files());
  if (finder.sheets.Find(document) != bn::epub::SheetsStatus::kOk) {
    std::fprintf(stderr, "error: cannot read %s\n", document.c_str());
    return 1;
  }
  if (!sum) {
    PrintLines(finder.SheetLines());
    PrintLines(finder.leftOut);
  }

  // Read the document again from its start, with the sheets it was given.
  bn::core::ByteSource* source = book.Files().Open(document);
  if (source == nullptr) {
    std::fprintf(stderr, "error: cannot read %s\n", document.c_str());
    return 1;
  }
  std::vector<std::uint8_t> cascadeMemory(kCascadeBytes);
  bn::epub::CssCascade cascade(finder.table, cascadeMemory);
  cascade.Begin(finder.sheets.Sheets());
  Lines lines(!sum);
  std::vector<std::uint8_t> styleMemory(kStyleBytes);
  bn::epub::StyleStack stack(styleMemory);
  stack.Begin();
  Styler styler(cascade, lines, show == Show::kStyles ? &stack : nullptr);
  std::vector<std::uint8_t> blockMemory(kBlockBytes);
  bn::epub::DocumentBlocks blocks(blockMemory);
  Blocker blocker(cascade, lines, blocks);
  const bn::epub::XmlStatus status =
      show == Show::kBlocks ? WalkForBlocks(
                                  finder.parser, *source, [&book, &document] { return book.Files().Open(document); },
                                  cascade, finder.sheets.Sheets(), blocks, blocker)
                            : finder.parser.Parse(*source, styler);
  if (status != bn::epub::XmlStatus::kOk) {
    std::fprintf(stderr, "error: %s: %s at line %u\n", document.c_str(), bn::epub::XmlStatusName(status),
                 static_cast<unsigned>(finder.parser.Line()));
    return 1;
  }
  if (sum) {
    std::printf(
        "%s %08x elements=%u lines=%u sheets=%zu own_style=%u sheets_left_out=%u table_bytes=%zu nodes=%zu "
        "level_bytes=%zu left_out=%u too_deep=%u too_many_classes=%u too_many_tests=%u most_work=%llu%s\n",
        show == Show::kBlocks   ? "blocks"
        : show == Show::kStyles ? "styles"
                                : "document",
        static_cast<unsigned>(lines.Checksum()), static_cast<unsigned>(styler.elements + blocker.elements),
        static_cast<unsigned>(lines.Count()), finder.sheets.Sheets().size(), finder.sheets.HasOwnStyle() ? 1U : 0U,
        static_cast<unsigned>(finder.LeftOutInAll()), finder.table.Bytes(), finder.table.Nodes(), cascade.LevelBytes(),
        static_cast<unsigned>(finder.table.LeftOutForRoom() + finder.table.LeftOutForNodes()),
        static_cast<unsigned>(cascade.TooDeep()), static_cast<unsigned>(cascade.TooManyClasses()),
        static_cast<unsigned>(cascade.TooManyTests()), static_cast<unsigned long long>(cascade.MostWork()),
        show == Show::kBlocks   ? (blocker.Counts() + StylesLeftOut(blocks.Styles())).c_str()
        : show == Show::kStyles ? StylesLeftOut(stack).c_str()
                                : "");
  }
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  const std::string command = argc > 1 ? argv[1] : "";
  if (command == "rules" && argc == 3) {
    return Rules(argv[2]);
  }
  if (command == "style" && argc == 3) {
    return Style(argv[2]);
  }
  if (command == "family" && argc == 3) {
    return std::strcmp(argv[2], "--names") == 0 ? FamilyNames() : Family(argv[2]);
  }
  if (command == "book" && (argc == 3 || (argc == 4 && std::strcmp(argv[3], "--dropped") == 0))) {
    return Book(argv[2], argc == 4);
  }
  if (command == "cascade") {
    std::string book;
    bool sum = false;
    Show show = Show::kRules;
    std::vector<std::string> names;
    for (int i = 2; i < argc; ++i) {
      const std::string argument = argv[i];
      if (argument == "--in" && i + 1 < argc && book.empty()) {
        book = argv[++i];
      } else if (argument == "--sum") {
        sum = true;
      } else if (argument == "--styles" && show == Show::kRules) {
        show = Show::kStyles;
      } else if (argument == "--blocks" && show == Show::kRules) {
        show = Show::kBlocks;
      } else {
        names.push_back(argument);
      }
    }
    if (!names.empty()) {
      return Cascade(book, sum, show, names.front(), {names.begin() + 1, names.end()});
    }
  }
  if (command == "sheets" && argc >= 3) {
    bool dropped = false;
    bool spine = false;
    bool byName = false;
    bool known = true;
    for (int i = 3; i < argc; ++i) {
      const std::string argument = argv[i];
      if (argument == "--dropped") {
        dropped = true;
      } else if (argument == "--spine") {
        spine = true;
      } else if (argument == "--by-name") {
        byName = true;
      } else {
        known = false;
      }
    }
    if (known && (spine || !byName)) {
      return Sheets(argv[2], dropped, !spine ? Through::kNames : byName ? Through::kSpineByName : Through::kSpine);
    }
  }
  if (command == "document") {
    bool sum = false;
    Show show = Show::kRules;
    std::vector<std::string> names;
    for (int i = 2; i < argc; ++i) {
      const std::string argument = argv[i];
      if (argument == "--sum") {
        sum = true;
      } else if (argument == "--styles" && show == Show::kRules) {
        show = Show::kStyles;
      } else if (argument == "--blocks" && show == Show::kRules) {
        show = Show::kBlocks;
      } else {
        names.push_back(argument);
      }
    }
    if (names.size() == 2) {
      return Document(names[0], sum, show, names[1]);
    }
  }
  PrintUsage(argv[0]);
  return 2;
}
