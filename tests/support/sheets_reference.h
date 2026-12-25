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

// A second implementation of the style sheets that a document requests,
// computed in the plainest way, for comparison with what epub::DocumentSheets
// returns.
//
// It reads the whole of the document's head into lists, then descends from each
// link by calling itself, along every chain of imports, however often the chains
// lead to the same sheet. It keeps every name as a string. It shares with
// DocumentSheets the XmlParser and the CssReader that report the files'
// contents to both, the resolution of a path, and the rule for a medium. Its
// XmlParser has as much memory as the one that DocumentSheets uses. It
// shares none of the code that judges the links, builds the list, or keeps what
// carries from one document to the next. It reads a file in the pieces that the
// book returns, as DocumentSheets does. To count the rules in a document's own
// `<style>` elements, it puts the text of each element, kept whole as a string,
// through its own rules table.
//
// It knows a sheet by the path that named it first in the book, and finds that
// path for any other case of its ASCII letters in a map of paths in small
// letters.
//
// The chains can be a million where sheets import one another many times over.
// So the descent stops when it has come to a sheet kMostGiven times, and the
// reference then has no list to compare.
//
// It does not compute what DocumentSheets leaves out for lack of room (a sheet
// or an import beyond what it keeps), because its own book can be as large as a
// test likes. A test that compares the two uses only books where DocumentSheets
// left nothing out for that reason.

namespace bn::test {

// What a document should receive.
struct SheetsExpected {
  bool document = false;  // The book has the document.
  bool whole = true;      // The descent went to its end: if not, the rest means nothing.
  // The paths of its sheets, in the list's order, with kOwnStyle for the sheet
  // of its own `<style>` rules.
  std::vector<std::string> sheets;
  // What was left out for this document, by kind.
  std::array<std::uint32_t, epub::kSheetLeftOutKinds> leftOut{};
  // The text of each `<style>` element that makes up its own sheet, in order.
  std::vector<std::string> ownStyles;
};

class SheetsReference {
 public:
  static constexpr std::string_view kOwnStyle = "<style>";
  // The most times that the descent for one document comes to a sheet.
  static constexpr std::size_t kMostGiven = 5000;

  // `styleBytes` is how much room the document's `<style>` text has.
  // `parserBytes` is how much memory the XML parser of the DocumentSheets under
  // comparison has. The reference gives its own parser as much, because a
  // parser's memory sets the length to which it shortens a long tag or a long
  // attribute's value (XmlParser::MostTokenBytesFor()). A parser with more
  // memory reads a value whole that the other shortens, and so fails at a
  // mistake in the part that the other removed.
  SheetsReference(const FakeBook& book, std::size_t styleBytes, std::size_t parserBytes)
      : book_(book), styleBytes_(styleBytes), memory_(parserBytes) {}

  // Starts a book, in which no sheet has been read yet.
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

    // The links that count, in their order. It follows only the first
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
    // An import counts once, however many chains lead to the sheet that names
    // it: for what becomes of it at the end of the shortest of them, and of the
    // last of several as short.
    for (const auto& [name, chain] : nearest_) {
      for (const Import& import : imports_[name]) {
        if (const std::optional<epub::SheetLeftOut> why = LeavesOut(import, chain)) {
          Count(*why);
        }
      }
    }

    // Its own rules: each `<style>` that fits in what is left of the room.
    std::size_t used = 0;
    bool own = false;
    for (const Style& style : head.styles) {
      if (!IsCss(style.type)) {
        continue;
      }
      // A `<style>` for another medium is counted when it opens, whether it
      // closes or not.
      if (!epub::CssMediaApplies(style.media)) {
        Count(epub::SheetLeftOut::kStyleMedia);
        continue;
      }
      // Only a `<style>` element that closes is read.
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

  // How often the descent for the last document came to a sheet.
  std::size_t Given() const { return given_; }

  // The number of rules in a document's own `<style>` texts: each text read to
  // its end, into one sheet of a rules table with room for all of them.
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

  // Bytes that fail after `failAfter` of them and arrive at most `pieceBytes`
  // at a time, as a FakeBook's file does.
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
    return std::find(words.begin(), words.end(), word) != words.end();
  }

  static bool IsCss(std::string_view type) {
    const std::vector<std::string> words = Words(Lowered(type));
    // Nothing but spaces, or the one word; "text/css x" is neither.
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
    // Repaired, as the importer reads a chapter.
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

  // The path that the book first gave the file at `path`: that of the first
  // link or import that named it, in any case of its ASCII letters.
  const std::string& Known(const std::string& path) { return named_.try_emplace(Lowered(path), path).first->second; }

  // An import: the path of its sheet, or what the sheet writes where that names
  // no file of the book.
  struct Import {
    std::string name;
    bool nowhere = false;
  };

  // Why the list leaves out an import that the last sheet of `chain` names;
  // nothing if it does not.
  std::optional<epub::SheetLeftOut> LeavesOut(const Import& import, const std::vector<std::string>& chain) const {
    if (chain.size() > epub::DocumentSheets::kMaxDepth) {
      return epub::SheetLeftOut::kImportTooDeep;
    }
    if (!import.nowhere && std::find(chain.begin(), chain.end(), import.name) != chain.end()) {
      return epub::SheetLeftOut::kImportLoop;
    }
    if (import.nowhere || !book_.Has(import.name)) {
      return epub::SheetLeftOut::kImportNotInBook;
    }
    return std::nullopt;
  }

  // Adds a sheet of the book that a link or an import names: first the sheets
  // that it imports, and then the sheet itself. `within` holds the sheets on the
  // way down to it.
  // NOLINTNEXTLINE(misc-no-recursion): the plain way, which goes no deeper than DocumentSheets::kMaxDepth.
  void Give(const std::string& name, const std::vector<std::string>& within) {
    if (++given_ > kMostGiven) {
      expected_.whole = false;
      return;
    }
    const auto [known, first] = imports_.try_emplace(name);
    if (first) {
      const std::string_view contents = book_.Contents(name);
      const std::size_t failAfter = book_.FailsAfter(name);
      // A sheet whose file fails is counted once for the book, when it is first
      // read.
      if (failAfter <= contents.size()) {
        Count(epub::SheetLeftOut::kSheetNotRead);
      }
      // All of its imports are named before any of them is read.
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
    // A sheet that was named before counts at the place where it is named last.
    std::erase(expected_.sheets, name);
    expected_.sheets.push_back(name);
  }

  const FakeBook& book_;
  std::size_t styleBytes_;
  // The parser's memory: as much as the parser under comparison has.
  std::vector<std::uint8_t> memory_;
  std::map<std::string, std::vector<Import>> imports_;  // Of each sheet that the book's documents have reached.
  std::map<std::string, std::string> named_;            // Known(), by the path in small letters.
  SheetsExpected expected_;
  // For each sheet that this document reaches, the last of the shortest chains
  // that lead to it, with the sheet itself at its end; and how often the descent
  // has come to a sheet.
  std::map<std::string, std::vector<std::string>> nearest_;
  std::size_t given_ = 0;
};

}  // namespace bn::test
