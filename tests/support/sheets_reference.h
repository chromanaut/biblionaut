#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "book_fakes.h"
#include "core/byte_source.h"
#include "epub/book_path.h"
#include "epub/css.h"
#include "epub/css_rules.h"
#include "epub/document_sheets.h"
#include "epub/xml.h"

// Computes the style sheets that a document receives in a second, simpler way,
// for comparison with what epub::DocumentSheets returns.
//
// The class reads the document's whole head into lists. From each link, it then
// follows every chain of imports by recursion, even if several chains lead to
// the same sheet. It shares with DocumentSheets the XmlParser, the CssReader,
// the resolution of a path, and the rule for a medium. It shares none of the
// code that judges the links, builds the list, or keeps what carries from one
// document to the next.
//
// The class identifies a sheet by the path that first named it in the book, and
// ignores the case of ASCII letters when it compares paths.
//
// Sheets that import one another many times can form a million chains. So the
// class stops after it has visited sheets kMostGiven times, and then has no
// list to compare.
//
// The class does not compute what DocumentSheets leaves out for lack of room.
// Compare the two only on books where DocumentSheets left nothing out for that
// reason.

namespace bn::test {

// The sheets that a document should receive.
struct SheetsExpected {
  bool document = false;  // Whether the book has the document.
  bool whole = true;      // Whether the class followed every chain. If not, the other members mean nothing.
  // The paths of its sheets, in the list's order. kOwnStyle represents the
  // sheet of the document's own `<style>` rules.
  std::vector<std::string> sheets;
  // The number of things left out for this document, by kind.
  std::array<std::uint32_t, epub::kSheetLeftOutKinds> leftOut{};
  // The text of each `<style>` element in the document's own sheet, in order.
  std::vector<std::string> ownStyles;
};

class SheetsReference {
 public:
  static constexpr std::string_view kOwnStyle = "<style>";
  // The most visits to sheets for one document.
  static constexpr std::size_t kMostGiven = 5000;

  // `styleBytes` is the room for the document's `<style>` text. `parserBytes`
  // is the memory of the XML parser in the DocumentSheets under comparison, and
  // this class gives its own parser the same. A parser's memory sets the length
  // to which it shortens a long tag or attribute value
  // (XmlParser::MostTokenBytesFor()). A parser with more memory would read a
  // longer part of the value, and could fail at a mistake in the part that the
  // other parser removed.
  SheetsReference(const FakeBook& book, std::size_t styleBytes, std::size_t parserBytes)
      : book_(book), styleBytes_(styleBytes), memory_(parserBytes) {}

  // Starts a book, and forgets the sheets of the previous one.
  void BeginBook() {
    imports_.clear();
    named_.clear();
  }

  SheetsExpected For(std::string_view document) {
    expected_ = {};
    nearest_.clear();
    given_ = 0;
    if (document.empty() || document.size() > epub::kMaxBookPath || !book_.Has(document)) {
      return expected_;
    }
    expected_.document = true;
    Head head;
    ReadHead(document, head);

    // The links to style sheets, in order. The class follows only the first
    // DocumentSheets::kMaxLinks of them.
    std::vector<std::string> followed;
    for (const Link& link : head.links) {
      if (!link.hasHref || !HasWord(link.rel, "stylesheet") || HasWord(link.rel, "alternate") || !IsCss(link.type)) {
        continue;
      }
      if (!epub::CssMediaApplies(link.media)) {
        Count(epub::SheetLeftOut::kLinkMedia);
        continue;
      }
      const std::string path = Resolved(epub::BookDirectory(document), link.href);
      if (path.empty()) {
        Count(epub::SheetLeftOut::kLinkNotInBook);
      } else if (followed.size() == epub::DocumentSheets::kMaxLinks) {
        Count(epub::SheetLeftOut::kLinkTooMany);
      } else {
        followed.push_back(Known(path));
      }
    }
    for (const std::string& path : followed) {
      if (!book_.Has(path)) {
        Count(epub::SheetLeftOut::kLinkNotInBook);
        continue;
      }
      Give(path, {});
    }
    // Count an import once, even if several chains lead to the sheet that
    // names it. The shortest chain decides why the import is left out. If
    // several chains are as short, the last of them decides.
    for (const auto& [name, chain] : nearest_) {
      for (const Import& import : imports_[name]) {
        if (const std::optional<epub::SheetLeftOut> why = LeavesOut(import, chain)) {
          Count(*why);
        }
      }
    }

    // The document's own rules: each `<style>` that fits in the remaining room.
    std::size_t used = 0;
    bool own = false;
    for (const Style& style : head.styles) {
      if (!IsCss(style.type)) {
        continue;
      }
      // A `<style>` for another medium counts when it opens, even if it never
      // closes.
      if (!epub::CssMediaApplies(style.media)) {
        Count(epub::SheetLeftOut::kStyleMedia);
        continue;
      }
      // DocumentSheets reads only a `<style>` element that closes.
      if (!style.closed || style.text.empty()) {
        continue;
      }
      if (used + style.text.size() + 1 > styleBytes_) {
        Count(epub::SheetLeftOut::kStyleTooLong);
        continue;
      }
      used += style.text.size() + 1;
      own = true;
      expected_.ownStyles.push_back(style.text);
      for (std::size_t i = ImportsOf(style.text, FakeBook::kNever, FakeBook::kNever).size(); i > 0; --i) {
        Count(epub::SheetLeftOut::kStyleImport);
      }
    }
    if (own) {
      expected_.sheets.emplace_back(kOwnStyle);
    }
    return expected_;
  }

  // Returns the number of visits to sheets for the last document.
  std::size_t Given() const { return given_; }

  // Returns the number of rules in a document's own `<style>` texts. Reads each
  // text to its end, into one sheet of a rules table with room for all of them.
  static std::uint32_t OwnRules(const SheetsExpected& expected) {
    std::vector<std::uint8_t> memory(65535);
    epub::CssRules rules(memory);
    std::uint8_t number = 0;
    if (expected.ownStyles.empty() || !rules.BeginSheet(number)) {
      return 0;
    }
    for (const std::string& text : expected.ownStyles) {
      Failing source(text, FakeBook::kNever, FakeBook::kNever);
      epub::CssReader reader;
      static_cast<void>(reader.Read(source, rules));
    }
    rules.EndSheet();
    return rules.Rules();
  }

 private:
  struct Link {
    bool hasHref = false;
    std::string href;
    std::string rel;
    std::string type;
    std::string media;
  };
  struct Style {
    std::string type;
    std::string media;
    std::string text;
    bool closed = false;
  };
  struct Head {
    std::vector<Link> links;
    std::vector<Style> styles;
  };

  // Returns `bytes` at most `pieceBytes` at a time, and fails after `failAfter`
  // of them, as a FakeBook's file does.
  class Failing final : public core::ByteSource {
   public:
    Failing(std::string_view bytes, std::size_t failAfter, std::size_t pieceBytes)
        : bytes_(bytes), failAfter_(failAfter), pieceBytes_(pieceBytes) {}
    [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override {
      const std::size_t end = std::min(bytes_.size(), failAfter_);
      if (at_ == end && failAfter_ <= bytes_.size()) {
        return kError;
      }
      const std::size_t count = std::min({dst.size(), end - at_, pieceBytes_});
      std::copy_n(bytes_.begin() + static_cast<std::ptrdiff_t>(at_), count, dst.begin());
      at_ += count;
      return static_cast<std::ptrdiff_t>(count);
    }

   private:
    std::string_view bytes_;
    std::size_t failAfter_;
    std::size_t pieceBytes_;
    std::size_t at_ = 0;
  };

  // Records the links and the `<style>` elements of a head, up to `<body>`.
  class HeadReader final : public epub::XmlHandler {
   public:
    HeadReader(epub::XmlParser& parser, Head& head) : parser_(parser), head_(head) {}
    void OnStartElement(std::string_view name, const epub::XmlAttributes& attributes) noexcept override {
      if (inStyle_ > 0) {
        ++inStyle_;
        return;
      }
      const std::string local = Lowered(epub::XmlLocalName(name));
      if (!rootSeen_) {
        rootSeen_ = true;
        if (local != "html") {
          parser_.Stop();
        }
        return;
      }
      if (local == "body") {
        parser_.Stop();
      } else if (local == "link") {
        Link link;
        std::string_view value;
        link.hasHref = attributes.Find("href", value);
        link.href = link.hasHref ? std::string(value) : std::string();
        link.rel = attributes.Find("rel", value) ? std::string(value) : std::string();
        link.type = attributes.Find("type", value) ? std::string(value) : std::string();
        link.media = attributes.Find("media", value) ? std::string(value) : std::string();
        head_.links.push_back(std::move(link));
      } else if (local == "style") {
        inStyle_ = 1;
        std::string_view value;
        Style style;
        style.type = attributes.Find("type", value) ? std::string(value) : std::string();
        style.media = attributes.Find("media", value) ? std::string(value) : std::string();
        head_.styles.push_back(std::move(style));
      }
    }
    void OnEndElement(std::string_view /*name*/) noexcept override {
      if (inStyle_ == 0) {
        return;
      }
      --inStyle_;
      if (inStyle_ == 0) {
        head_.styles.back().closed = true;
      }
    }
    void OnText(std::string_view text) noexcept override {
      if (inStyle_ > 0) {
        head_.styles.back().text += text;
      }
    }
    void OnEntity(std::string_view /*name*/) noexcept override {}

   private:
    epub::XmlParser& parser_;
    Head& head_;
    bool rootSeen_ = false;
    std::size_t inStyle_ = 0;
  };

  // Records the imports that a sheet names.
  class ImportReader final : public epub::CssHandler {
   public:
    void OnRuleBegin() noexcept override {}
    void OnSelector(const epub::CssSelector& /*selector*/) noexcept override {}
    void OnDeclaration(const epub::CssDeclaration& /*declaration*/) noexcept override {}
    void OnRuleEnd() noexcept override {}
    void OnImport(std::string_view url) noexcept override { imports.emplace_back(url); }
    void OnDropped(epub::CssDropped /*dropped*/, std::string_view /*text*/) noexcept override {}
    std::vector<std::string> imports;
  };

  static std::string Lowered(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
      c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }
    return out;
  }

  static std::vector<std::string> Words(std::string_view text) {
    std::vector<std::string> words;
    std::string word;
    for (const char c : text) {
      if (std::string_view(" \t\n\r\f").find(c) != std::string_view::npos) {
        if (!word.empty()) {
          words.push_back(std::exchange(word, {}));
        }
      } else {
        word += c;
      }
    }
    if (!word.empty()) {
      words.push_back(word);
    }
    return words;
  }

  static bool HasWord(std::string_view list, std::string_view word) {
    const std::vector<std::string> words = Words(Lowered(list));
    return std::ranges::find(words, word) != words.end();
  }

  static bool IsCss(std::string_view type) {
    const std::vector<std::string> words = Words(Lowered(type));
    // The type is empty or only spaces, or it is the one word; "text/css x" is
    // neither.
    const bool spacesInside = words.size() > 1;
    return words.empty() || (!spacesInside && words.front() == "text/css");
  }

  static std::string Resolved(std::string_view base, std::string_view reference) {
    std::array<char, epub::kMaxBookPath> path{};
    const std::size_t length = epub::ResolveBookPath(base, reference, path);
    return {path.data(), length};
  }

  void Count(epub::SheetLeftOut what) { ++expected_.leftOut[std::to_underlying(what)]; }

  void ReadHead(std::string_view document, Head& head) {
    epub::XmlParser parser(memory_);
    HeadReader reader(parser, head);
    Failing source(book_.Contents(document), book_.FailsAfter(document), book_.pieceBytes);
    // The same repairs as when the importer reads a chapter.
    epub::XmlStatus status = parser.Begin(source, reader, epub::XmlParser::kAllTags, epub::XmlRepairs::kHtml);
    while (parser.Step()) {
    }
    status = status == epub::XmlStatus::kOk ? parser.Status() : status;
    if (status != epub::XmlStatus::kOk && status != epub::XmlStatus::kStopped) {
      Count(epub::SheetLeftOut::kHeadNotRead);
    }
  }

  static std::vector<std::string> ImportsOf(std::string_view sheet, std::size_t failAfter, std::size_t pieceBytes) {
    Failing source(sheet, failAfter, pieceBytes);
    ImportReader imports;
    epub::CssReader reader;
    static_cast<void>(reader.Read(source, imports));
    return imports.imports;
  }

  // Returns the path by which the book first named the file at `path`. Ignores
  // the case of ASCII letters.
  const std::string& Known(const std::string& path) { return named_.try_emplace(Lowered(path), path).first->second; }

  // An import: the path of its sheet, or the URL that the sheet contains if
  // that URL names no file of the book.
  struct Import {
    std::string name;
    bool nowhere = false;
  };

  // Returns why the list leaves out an import that the last sheet of `chain`
  // names, or nothing if the list keeps it.
  std::optional<epub::SheetLeftOut> LeavesOut(const Import& import, const std::vector<std::string>& chain) const {
    if (chain.size() > epub::DocumentSheets::kMaxDepth) {
      return epub::SheetLeftOut::kImportTooDeep;
    }
    if (!import.nowhere && std::ranges::find(chain, import.name) != chain.end()) {
      return epub::SheetLeftOut::kImportLoop;
    }
    if (import.nowhere || !book_.Has(import.name)) {
      return epub::SheetLeftOut::kImportNotInBook;
    }
    return std::nullopt;
  }

  // Adds a sheet of the book that a link or an import names: first the sheets
  // that it imports, and then the sheet itself. `within` holds the chain of
  // sheets that leads to it.
  // NOLINTNEXTLINE(misc-no-recursion): simple, and no deeper than DocumentSheets::kMaxDepth.
  void Give(const std::string& name, const std::vector<std::string>& within) {
    if (++given_ > kMostGiven) {
      expected_.whole = false;
      return;
    }
    const auto [known, first] = imports_.try_emplace(name);
    if (first) {
      const std::string_view contents = book_.Contents(name);
      const std::size_t failAfter = book_.FailsAfter(name);
      // A sheet whose file fails counts once for the book, when the class first
      // reads it.
      if (failAfter <= contents.size()) {
        Count(epub::SheetLeftOut::kSheetNotRead);
      }
      // Name all of its imports before reading any of them.
      for (const std::string& url : ImportsOf(contents, failAfter, book_.pieceBytes)) {
        const std::string path = Resolved(epub::BookDirectory(name), url);
        known->second.push_back({.name = path.empty() ? url : Known(path), .nowhere = path.empty()});
      }
    }
    std::vector<std::string> chain = within;
    chain.push_back(name);
    if (const auto nearest = nearest_.find(name); nearest == nearest_.end() || chain.size() <= nearest->second.size()) {
      nearest_[name] = chain;
    }
    for (const Import& import : known->second) {
      if (!LeavesOut(import, chain)) {
        Give(import.name, chain);
      }
    }
    // A sheet that is named more than once takes the place where it is named
    // last.
    std::erase(expected_.sheets, name);
    expected_.sheets.push_back(name);
  }

  const FakeBook& book_;
  std::size_t styleBytes_;
  // The parser's memory, as much as the parser under comparison has.
  std::vector<std::uint8_t> memory_;
  std::map<std::string, std::vector<Import>> imports_;  // The imports of each sheet read for this book.
  std::map<std::string, std::string> named_;            // The path that Known() returns, by the path in lowercase.
  SheetsExpected expected_;
  // For each sheet that this document reaches, the last of the shortest chains
  // that lead to it, with the sheet itself at its end. `given_` counts the
  // visits to sheets.
  std::map<std::string, std::vector<std::string>> nearest_;
  std::size_t given_ = 0;
};

}  // namespace bn::test
