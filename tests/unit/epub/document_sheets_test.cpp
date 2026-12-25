#include "epub/document_sheets.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "book_fakes.h"
#include "core/byte_source.h"
#include "epub/css.h"
#include "epub/css_rules.h"
#include "epub/document_names.h"
#include "epub/xml.h"
#include "sheets_reference.h"

namespace {

using bn::epub::CssRules;
using bn::epub::DocumentSheets;
using bn::epub::SheetLeftOut;
using bn::epub::SheetsStatus;
using bn::test::FakeBook;

// Returns a page of XHTML with `head` in its head and `body` in its body.
std::string Page(const std::string& head, const std::string& body = "<p>Text.</p>") {
  return "<?xml version='1.0' encoding='utf-8'?>\n<html xmlns='http://www.w3.org/1999/xhtml'><head><title>A "
         "page</title>" +
         head + "</head><body>" + body + "</body></html>";
}

std::string LinkTo(const std::string& href, const std::string& more = "") {
  return "<link rel='stylesheet' type='text/css' href='" + href + "'" + (more.empty() ? "" : " " + more) + "/>";
}

// The listener, which records what was left out, as "kind: text", and the
// sheets read.
struct Told final : public bn::epub::SheetsListener {
  void OnSheetRead(std::string_view path, std::uint8_t sheet, const bn::epub::CssReader& reader) noexcept override {
    read.emplace_back(std::string(path) + " as " + std::to_string(sheet) + " with " + std::to_string(reader.Rules()) +
                      " rules");
  }
  void OnLeftOut(SheetLeftOut what, std::string_view text) noexcept override {
    leftOut.emplace_back(std::string(bn::epub::SheetLeftOutName(what)) + ": " + std::string(text));
  }
  std::vector<std::string> read;
  std::vector<std::string> leftOut;
};

struct Fixture {
  explicit Fixture(std::size_t namesBytes = DocumentSheets::kNamesBytes,
                   std::size_t styleBytes = DocumentSheets::kStyleBytes, std::size_t tableBytes = CssRules::kMaxBytes)
      : tableMemory(tableBytes), names(namesBytes), style(styleBytes) {
    sheets.SetListener(&told);
    sheets.BeginBook();
  }

  // Finds the document's sheets and returns their paths, with "<style>" for the
  // document's own style.
  std::vector<std::string> Find(std::string_view document) {
    EXPECT_EQ(sheets.Find(document), SheetsStatus::kOk) << document;
    return Listed();
  }
  // The same for a document that the caller has opened, through the book's
  // single source for whatever is open, as a book in a ZIP file has a single
  // entry reader.
  std::vector<std::string> FindGiven(std::string_view document) {
    bn::core::ByteSource* const source = book.Open(document);
    EXPECT_NE(source, nullptr) << document;
    if (source == nullptr) {
      return {};
    }
    EXPECT_EQ(sheets.Find(document, *source), SheetsStatus::kOk) << document;
    return Listed();
  }
  std::vector<std::string> Listed() const {
    std::vector<std::string> paths;
    const std::span<const std::uint8_t> list = sheets.Sheets();
    for (std::size_t i = 0; i < list.size(); ++i) {
      const std::string_view path = sheets.PathOf(list[i]);
      const bool own = sheets.HasOwnStyle() && i + 1 == list.size();
      EXPECT_EQ(path.empty(), own) << "sheet " << static_cast<int>(list[i]);
      paths.emplace_back(own ? "<style>" : std::string(path));
    }
    return paths;
  }
  std::uint32_t LeftOut(SheetLeftOut what) const { return sheets.LeftOut(what); }
  std::uint32_t LeftOutInAll() const {
    std::uint32_t all = 0;
    for (std::size_t kind = 0; kind < bn::epub::kSheetLeftOutKinds; ++kind) {
      all += sheets.LeftOut(static_cast<SheetLeftOut>(kind));
    }
    return all;
  }

  FakeBook book;
  std::vector<std::uint8_t> parserMemory = std::vector<std::uint8_t>(262144);
  bn::epub::XmlParser parser{parserMemory};
  bn::epub::CssReader reader;
  std::vector<std::uint8_t> tableMemory;
  CssRules rules{tableMemory};
  std::vector<char> names;
  std::vector<std::uint8_t> style;
  Told told;
  DocumentSheets sheets{book, parser, reader, rules, names, style};
};

using Paths = std::vector<std::string>;

TEST(DocumentSheets, ReturnsTheSheetsADocumentLinksInLinkOrder) {
  Fixture f;
  f.book.Put("page.xhtml", Page(LinkTo("b.css") + LinkTo("a.css")));
  f.book.Put("a.css", "p { text-indent: 1em }");
  f.book.Put("b.css", "p { text-indent: 2em } h1 { font-weight: bold }");
  EXPECT_EQ(f.Find("page.xhtml"), (Paths{"b.css", "a.css"}));
  EXPECT_TRUE(f.sheets.Finished());
  EXPECT_EQ(f.rules.Sheets(), 2U);
  EXPECT_EQ(f.rules.Rules(), 3U);
  EXPECT_EQ(f.sheets.SheetsRead(), 2U);
  EXPECT_EQ(f.LeftOutInAll(), 0U);
  EXPECT_EQ(f.told.read, (Paths{"b.css as 0 with 2 rules", "a.css as 1 with 1 rules"}));
}

TEST(DocumentSheets, FindsASheetFromTheDocumentsFolderWhetherAManifestListsItOrNot) {
  Fixture f;
  f.book.Put("OEBPS/text/ch1.xhtml", Page(LinkTo("../css/book.css") + LinkTo("ch1.css") + LinkTo("/top.css#x")));
  f.book.Put("OEBPS/css/book.css", "p { margin-left: 0 }");
  f.book.Put("OEBPS/text/ch1.css", "p { margin-left: 0 }");
  f.book.Put("top.css", "p { margin-left: 0 }");
  EXPECT_EQ(f.Find("OEBPS/text/ch1.xhtml"), (Paths{"OEBPS/css/book.css", "OEBPS/text/ch1.css", "top.css"}));
}

TEST(DocumentSheets, FollowsALinkOnlyIfItIsACssStyleSheetAndNotAnAlternate) {
  Fixture f;
  f.book.Put("page.xhtml",
             Page("<link rel='StyleSheet' href='caps.css'/>"
                  "<link rel='alternate stylesheet' href='night.css'/>"
                  "<link rel='stylesheet\talternate' href='night.css'/>"
                  "<link rel='icon' href='icon.css'/>"
                  "<link href='norel.css'/>"
                  "<link rel='stylesheet'/>"
                  "<link rel='stylesheet' type=' TEXT/CSS ' href='typed.css'/>"
                  "<link rel='stylesheet' type='application/vnd.adobe-page-template+xml' href='template.xpgt'/>"
                  "<link rel='  author   stylesheet  ' href='words.css'/>"
                  "<xhtml:link xmlns:xhtml='http://www.w3.org/1999/xhtml' rel='stylesheet' href='prefixed.css'/>"));
  for (const char* name :
       {"caps.css", "night.css", "icon.css", "norel.css", "typed.css", "template.xpgt", "words.css", "prefixed.css"}) {
    f.book.Put(name, "p { margin-left: 0 }");
  }
  EXPECT_EQ(f.Find("page.xhtml"), (Paths{"caps.css", "typed.css", "words.css", "prefixed.css"}));
  // A link that does not count is not left out: nothing requested it.
  EXPECT_EQ(f.LeftOutInAll(), 0U);
}

TEST(DocumentSheets, SkipsALinkForAnotherMediumByTheRuleForMediaBlocks) {
  Fixture f;
  f.book.Put("page.xhtml", Page(LinkTo("kindle.css", "media='amzn-mobi'") + LinkTo("all.css", "media='all'") +
                                LinkTo("screen.css", "media='screen'") + LinkTo("others.css", "media='not amzn-mobi'") +
                                LinkTo("newer.css", "media='(min-device-width: 0px)'") +
                                LinkTo("speech.css", "media='speech'") + LinkTo("empty.css", "media=''")));
  for (const char* name :
       {"kindle.css", "all.css", "screen.css", "others.css", "newer.css", "speech.css", "empty.css"}) {
    f.book.Put(name, "p { margin-left: 0 }");
  }
  EXPECT_EQ(f.Find("page.xhtml"), (Paths{"all.css", "screen.css", "others.css", "empty.css"}));
  EXPECT_EQ(f.LeftOut(SheetLeftOut::kLinkMedia), 3U);
  EXPECT_EQ(f.told.leftOut, (Paths{"link for another medium: kindle.css", "link for another medium: newer.css",
                                   "link for another medium: speech.css"}));
  // DocumentSheets does not open a sheet that it skips.
  EXPECT_EQ(std::count(f.book.opened.begin(), f.book.opened.end(), "kindle.css"), 0);
}

TEST(DocumentSheets, CountsALinkToNoFileOfTheBookForEachDocumentThatHasIt) {
  Fixture f;
  const std::string head = LinkTo("https://example.org/a.css") + LinkTo("gone.css") + LinkTo("here.css") + LinkTo("");
  f.book.Put("one.xhtml", Page(head));
  f.book.Put("two.xhtml", Page(head));
  f.book.Put("here.css", "p { margin-left: 0 }");
  EXPECT_EQ(f.Find("one.xhtml"), (Paths{"here.css"}));
  EXPECT_EQ(f.LeftOut(SheetLeftOut::kLinkNotInBook), 3U);
  EXPECT_EQ(f.told.leftOut, (Paths{"link to a file not in the book: https://example.org/a.css",
                                   "link to a file not in the book: ", "link to a file not in the book: gone.css"}));
  EXPECT_EQ(f.Find("two.xhtml"), (Paths{"here.css"}));
  EXPECT_EQ(f.LeftOut(SheetLeftOut::kLinkNotInBook), 6U);
  // DocumentSheets looked for the missing file once.
  EXPECT_EQ(std::count(f.book.opened.begin(), f.book.opened.end(), "gone.css"), 1);
}

TEST(DocumentSheets, FollowsTheFirstLinksOfADocumentAndCountsTheRest) {
  Fixture f;
  std::string head;
  Paths first;
  for (int i = 0; i < 11; ++i) {
    const std::string name = "s" + std::to_string(i) + ".css";
    head += LinkTo(name);
    f.book.Put(name, "p { margin-left: 0 }");
    if (i < 8) {
      first.push_back(name);
    }
  }
  f.book.Put("page.xhtml", Page(head));
  EXPECT_EQ(f.Find("page.xhtml"), first);
  EXPECT_EQ(DocumentSheets::kMaxLinks, 8U);
  EXPECT_EQ(f.LeftOut(SheetLeftOut::kLinkTooMany), 3U);
  EXPECT_EQ(f.told.leftOut.back(), "link over the limit: s10.css");
}

TEST(DocumentSheets, ListsEachImportedSheetBeforeTheSheetThatImportsIt) {
  Fixture f;
  f.book.Put("page.xhtml", Page(LinkTo("css/a.css") + LinkTo("z.css")));
  f.book.Put("css/a.css", "@import 'b.css'; @import url(more/c.css); p { margin-left: 0 }");
  f.book.Put("css/b.css", "@import \"../d.css\"; p { margin-left: 0 }");
  f.book.Put("css/more/c.css", "p { margin-left: 0 }");
  f.book.Put("d.css", "p { margin-left: 0 }");
  f.book.Put("z.css", "p { margin-left: 0 }");
  // DocumentSheets resolves an import from the folder of the sheet that names
  // it.
  EXPECT_EQ(f.Find("page.xhtml"), (Paths{"d.css", "css/b.css", "css/more/c.css", "css/a.css", "z.css"}));
  EXPECT_EQ(f.LeftOutInAll(), 0U);
}

TEST(DocumentSheets, GoesThroughEachSheetAFewTimesHoweverManyWaysLeadToIt) {
  // Eight links to one sheet, and four sheets that each name the next 16
  // times: half a million chains of imports that lead to the last sheet.
  Fixture f;
  std::string links;
  for (std::size_t i = 0; i < DocumentSheets::kMaxLinks; ++i) {
    links += LinkTo("s0.css");
  }
  f.book.Put("page.xhtml", Page(links));
  for (int sheet = 0; sheet < 4; ++sheet) {
    std::string imports;
    for (int i = 0; i < 16; ++i) {
      imports += "@import 's" + std::to_string(sheet + 1) + ".css';";
    }
    f.book.Put("s" + std::to_string(sheet) + ".css", imports);
  }
  f.book.Put("s4.css", "@import 'gone.css'; p { margin-left: 0 }");
  EXPECT_EQ(f.Find("page.xhtml"), (Paths{"s4.css", "s3.css", "s2.css", "s1.css", "s0.css"}));
  // Opening the page, reading its head and going from sheet to sheet, now that
  // the sheets are read.
  f.sheets.Begin("page.xhtml");
  std::size_t steps = 1;
  while (steps < 1000000 && f.sheets.Step()) {
    ++steps;
  }
  EXPECT_LE(steps, DocumentSheets::kMostMoves + 5);
  EXPECT_EQ(f.Listed(), (Paths{"s4.css", "s3.css", "s2.css", "s1.css", "s0.css"}));
}

TEST(DocumentSheets, CountsAnImportOnceForADocumentHoweverManyWaysLeadToIt) {
  Fixture f;
  f.book.Put("page.xhtml", Page(LinkTo("a.css") + LinkTo("b.css") + LinkTo("gone.css") + LinkTo("gone.css")));
  f.book.Put("a.css", "@import 'shared.css'; p { margin-left: 0 }");
  f.book.Put("b.css", "@import 'shared.css'; p { margin-left: 0 }");
  f.book.Put("shared.css", "@import 'lost.css'; @import 'lost.css'; @import 'shared.css'; p { margin-left: 0 }");
  EXPECT_EQ(f.Find("page.xhtml"), (Paths{"a.css", "shared.css", "b.css"}));
  // Each link and each import that a sheet writes counts once.
  EXPECT_EQ(f.told.leftOut,
            (Paths{"link to a file not in the book: gone.css", "link to a file not in the book: gone.css",
                   "import of a file not in the book: lost.css", "import of a file not in the book: lost.css",
                   "circular import: shared.css"}));

  // A sheet four imports below the first link, and one below the second: its own
  // import is not too deep.
  f.book.Put("far.xhtml", Page(LinkTo("s0.css") + LinkTo("near.css")));
  for (int i = 0; i < 4; ++i) {
    f.book.Put("s" + std::to_string(i) + ".css", "@import 's" + std::to_string(i + 1) + ".css'; p { margin-left: 0 }");
  }
  f.book.Put("near.css", "@import 's4.css'; p { margin-left: 0 }");
  f.book.Put("s4.css", "@import 'deep.css'; p { margin-left: 0 }");
  f.book.Put("deep.css", "p { margin-left: 0 }");
  EXPECT_EQ(f.Find("far.xhtml"), (Paths{"s3.css", "s2.css", "s1.css", "s0.css", "deep.css", "s4.css", "near.css"}));
  EXPECT_EQ(f.LeftOut(SheetLeftOut::kImportTooDeep), 0U);
}

TEST(DocumentSheets, DoesNotFollowAnImportForAnotherMedium) {
  Fixture f;
  f.book.Put("page.xhtml", Page(LinkTo("a.css")));
  f.book.Put("a.css", "@import 'print.css' print; @import 'screen.css' screen; p { margin-left: 0 }");
  f.book.Put("print.css", "p { margin-left: 0 }");
  f.book.Put("screen.css", "p { margin-left: 0 }");
  EXPECT_EQ(f.Find("page.xhtml"), (Paths{"screen.css", "a.css"}));
}

TEST(DocumentSheets, FollowsImportsOnlyToAFixedDepthBelowALink) {
  Fixture f;
  f.book.Put("page.xhtml", Page(LinkTo("s0.css")));
  for (int i = 0; i < 7; ++i) {
    f.book.Put("s" + std::to_string(i) + ".css", "@import 's" + std::to_string(i + 1) + ".css'; p { margin-left: 0 }");
  }
  EXPECT_EQ(DocumentSheets::kMaxDepth, 4U);
  EXPECT_EQ(f.Find("page.xhtml"), (Paths{"s4.css", "s3.css", "s2.css", "s1.css", "s0.css"}));
  EXPECT_EQ(f.LeftOut(SheetLeftOut::kImportTooDeep), 1U);
  EXPECT_EQ(f.told.leftOut, (Paths{"import too deep: s5.css"}));
  // DocumentSheets does not read a sheet that is too far down.
  EXPECT_EQ(std::count(f.book.opened.begin(), f.book.opened.end(), "s5.css"), 0);

  // When a document links it directly, the sheet that was fourth down is the
  // first, and the sheets under it are now near enough to be read.
  f.book.Put("deep.xhtml", Page(LinkTo("s4.css")));
  EXPECT_EQ(f.Find("deep.xhtml"), (Paths{"s6.css", "s5.css", "s4.css"}));
  EXPECT_EQ(f.LeftOut(SheetLeftOut::kImportTooDeep), 1U);
  // s6.css imports s7.css, which the book does not have.
  EXPECT_EQ(f.LeftOut(SheetLeftOut::kImportNotInBook), 1U);
}

TEST(DocumentSheets, SkipsAnImportOfASheetOnTheChainLeadingToIt) {
  Fixture f;
  f.book.Put("page.xhtml", Page(LinkTo("a.css") + LinkTo("self.css")));
  f.book.Put("a.css", "@import 'b.css'; p { margin-left: 0 }");
  f.book.Put("b.css", "@import 'a.css'; p { margin-left: 0 }");
  f.book.Put("self.css", "@import 'self.css'; p { margin-left: 0 }");
  EXPECT_EQ(f.Find("page.xhtml"), (Paths{"b.css", "a.css", "self.css"}));
  EXPECT_EQ(f.LeftOut(SheetLeftOut::kImportLoop), 2U);
  EXPECT_EQ(f.told.leftOut, (Paths{"circular import: a.css", "circular import: self.css"}));
}

TEST(DocumentSheets, CountsAnImportOfNoFileOfTheBookForEachDocumentThatReachesIt) {
  Fixture f;
  f.book.Put("one.xhtml", Page(LinkTo("a.css")));
  f.book.Put("two.xhtml", Page(LinkTo("a.css")));
  f.book.Put("a.css", "@import 'gone.css'; @import url(http://example.org/fonts.css); p { margin-left: 0 }");
  EXPECT_EQ(f.Find("one.xhtml"), (Paths{"a.css"}));
  EXPECT_EQ(f.told.leftOut, (Paths{"import of a file not in the book: gone.css",
                                   "import of a file not in the book: http://example.org/fonts.css"}));
  EXPECT_EQ(f.Find("two.xhtml"), (Paths{"a.css"}));
  EXPECT_EQ(f.LeftOut(SheetLeftOut::kImportNotInBook), 4U);
}

TEST(DocumentSheets, ListsASheetNamedTwiceWhereItWasNamedLast) {
  Fixture f;
  f.book.Put("links.xhtml", Page(LinkTo("a.css") + LinkTo("b.css") + LinkTo("a.css")));
  f.book.Put("imports.xhtml", Page(LinkTo("c.css") + LinkTo("d.css")));
  f.book.Put("a.css", "p { margin-left: 0 }");
  f.book.Put("b.css", "p { margin-left: 0 }");
  f.book.Put("c.css", "@import 'shared.css'; p { margin-left: 0 }");
  f.book.Put("d.css", "@import 'shared.css'; p { margin-left: 0 }");
  f.book.Put("shared.css", "p { margin-left: 0 }");
  EXPECT_EQ(f.Find("links.xhtml"), (Paths{"b.css", "a.css"}));
  // Before the second sheet that imports it, and so after the first.
  EXPECT_EQ(f.Find("imports.xhtml"), (Paths{"c.css", "shared.css", "d.css"}));
}

TEST(DocumentSheets, ReadsEachSheetOnceForTheWholeBook) {
  Fixture f;
  f.book.Put("one.xhtml", Page(LinkTo("a.css") + LinkTo("b.css")));
  f.book.Put("two.xhtml", Page(LinkTo("b.css") + LinkTo("a.css")));
  f.book.Put("a.css", "@import 'c.css'; p { margin-left: 0 }");
  f.book.Put("b.css", "p { margin-left: 0 }");
  f.book.Put("c.css", "p { margin-left: 0 }");
  EXPECT_EQ(f.Find("one.xhtml"), (Paths{"c.css", "a.css", "b.css"}));
  EXPECT_EQ(f.book.opens, 4U);
  const std::uint32_t rules = f.rules.Rules();
  EXPECT_EQ(f.Find("two.xhtml"), (Paths{"b.css", "c.css", "a.css"}));
  // DocumentSheets opened the second document and nothing else.
  EXPECT_EQ(f.book.opened, (Paths{"one.xhtml", "a.css", "c.css", "b.css", "two.xhtml"}));
  EXPECT_EQ(f.rules.Rules(), rules);
  EXPECT_EQ(f.rules.Sheets(), 3U);
  EXPECT_EQ(f.sheets.SheetsRead(), 3U);
}

TEST(DocumentSheets, ReadsASheetOnceInWhateverCaseOfAsciiLettersTheBookNamesIt) {
  Fixture f;
  f.book.Put("one.xhtml", Page(LinkTo("Css/Main.css") + LinkTo("css/other.css")));
  f.book.Put("two.xhtml", Page(LinkTo("css/MAIN.css") + LinkTo("css/Other.css") + LinkTo("CSS/main.css")));
  f.book.Put("css/main.css", "p { margin-left: 0 }");
  // It imports the first sheet, and itself, in other cases.
  f.book.Put("css/other.css", "@import 'main.CSS'; @import 'OTHER.css'; p { margin-left: 0 }");
  // Each sheet has the path that named it first.
  EXPECT_EQ(f.Find("one.xhtml"), (Paths{"Css/Main.css", "css/other.css"}));
  EXPECT_EQ(f.told.leftOut, (Paths{"circular import: css/other.css"}));
  EXPECT_EQ(f.Find("two.xhtml"), (Paths{"css/other.css", "Css/Main.css"}));
  EXPECT_EQ(f.book.opened, (Paths{"one.xhtml", "Css/Main.css", "css/other.css", "two.xhtml"}));
  EXPECT_EQ(f.rules.Sheets(), 2U);
  EXPECT_EQ(f.rules.Rules(), 2U);
  EXPECT_EQ(f.sheets.NamesBytes(), std::string_view("Css/Main.csscss/other.css").size());
}

TEST(DocumentSheets, KeepsApartSheetsWhosePathsDifferInMoreThanTheCaseOfAsciiLetters) {
  Fixture f;
  // "É.css" and "é.css", whose letters are beyond ASCII, and two names
  // that differ in characters that are no letters, by the bit that makes an
  // ASCII letter small.
  const Paths names = {"\xC3\x89.css", "\xC3\xA9.css", "x[1].css", "x{1}.css"};
  std::string head;
  for (const std::string& name : names) {
    f.book.Put(name, "p { margin-left: 0 }");
    head += LinkTo(name);
  }
  f.book.Put("page.xhtml", Page(head));
  EXPECT_EQ(f.Find("page.xhtml"), names);
  EXPECT_EQ(f.rules.Sheets(), 4U);

  // An import of no file of the book is the same only as it is written.
  f.book.Put("away.xhtml", Page(LinkTo("away.css")));
  f.book.Put("away.css", "@import 'http://example.org/A.css'; @import 'http://example.org/a.css';");
  EXPECT_EQ(f.Find("away.xhtml"), (Paths{"away.css"}));
  EXPECT_EQ(f.told.leftOut, (Paths{"import of a file not in the book: http://example.org/A.css",
                                   "import of a file not in the book: http://example.org/a.css"}));
}

TEST(DocumentSheets, KeepsADocumentsOwnStyleAfterItsLinkedSheetsAndOnlyForThatDocument) {
  Fixture f;
  // The `<style>` comes before the link, and DocumentSheets still places it
  // after the link's sheet.
  f.book.Put("styled.xhtml",
             Page("<style type='text/css'>p { text-indent: 2em } h1 { font-weight: bold }</style>" + LinkTo("a.css")));
  f.book.Put("plain.xhtml", Page(LinkTo("a.css")));
  f.book.Put("a.css", "p { text-indent: 1em }");
  EXPECT_EQ(f.Find("styled.xhtml"), (Paths{"a.css", "<style>"}));
  EXPECT_TRUE(f.sheets.HasOwnStyle());
  EXPECT_EQ(f.rules.Sheets(), 2U);
  EXPECT_EQ(f.rules.Rules(), 3U);

  EXPECT_EQ(f.Find("plain.xhtml"), (Paths{"a.css"}));
  EXPECT_FALSE(f.sheets.HasOwnStyle());
  EXPECT_EQ(f.rules.Sheets(), 1U);
  EXPECT_EQ(f.rules.Rules(), 1U);

  // And again, the same as the first time.
  EXPECT_EQ(f.Find("styled.xhtml"), (Paths{"a.css", "<style>"}));
  EXPECT_EQ(f.rules.Rules(), 3U);
  EXPECT_EQ(f.LeftOutInAll(), 0U);
}

TEST(DocumentSheets, ReturnsAListWhoseOrderTheCascadeFollows) {
  Fixture f;
  f.book.Put("page.xhtml",
             Page(LinkTo("first.css") + LinkTo("second.css") + "<style>p.own { text-indent: 4em }</style>"));
  f.book.Put("first.css", "@import 'imported.css'; p { text-indent: 2em; margin-left: 2em }");
  f.book.Put("imported.css", "p { text-indent: 1em; margin-left: 1em; margin-right: 1em }");
  f.book.Put("second.css", "p { text-indent: 3em } p.own { text-indent: 3.5em }");
  ASSERT_EQ(f.Find("page.xhtml"), (Paths{"imported.css", "first.css", "second.css", "<style>"}));

  std::vector<std::uint8_t> memory(4096);
  bn::epub::CssCascade cascade(f.rules, memory);
  cascade.Begin(f.sheets.Sheets());
  const auto indent = [&](const char* className) {
    const char* const pairs[] = {"class", className, nullptr};
    bn::epub::CssStyle style;
    bn::epub::CssStyle firstLetter;
    cascade.Open("p", bn::epub::XmlAttributes(className == nullptr ? nullptr : pairs), style, firstLetter);
    cascade.Close();
    return std::pair(style[bn::epub::CssProperty::kTextIndent].number,
                     style[bn::epub::CssProperty::kMarginLeft].number);
  };
  // The later sheet wins over the earlier, the importing sheet over the
  // imported, and the document's own style over them all.
  EXPECT_EQ(indent(nullptr), std::pair(3000, 2000));
  EXPECT_EQ(indent("own"), std::pair(4000, 2000));
}

TEST(DocumentSheets, ReadsSeveralStyleElementsAsOneSheetAndClosesEachAtItsEnd) {
  Fixture f;
  // The first style's rule is not closed: the style's end closes it, as the end
  // of a sheet does, and DocumentSheets reads the second as written.
  f.book.Put("page.xhtml", Page("<style>p { text-indent: 1em</style><style>h1 { font-weight: bold }</style>"));
  EXPECT_EQ(f.Find("page.xhtml"), (Paths{"<style>"}));
  EXPECT_EQ(f.rules.Sheets(), 1U);
  EXPECT_EQ(f.rules.Rules(), 2U);
}

TEST(DocumentSheets, LeavesOutAStyleThatDoesNotFitAndKeepsThoseThatDo) {
  Fixture f(DocumentSheets::kNamesBytes, 64);
  const std::string longOne = "p { text-indent: 1em } " + std::string(60, ' ');
  f.book.Put("page.xhtml", Page("<style>h1 { font-weight: bold }</style><style>" + longOne +
                                "</style><style>h2 { font-style: italic }</style>"));
  EXPECT_EQ(f.Find("page.xhtml"), (Paths{"<style>"}));
  EXPECT_EQ(f.rules.Rules(), 2U);
  EXPECT_EQ(f.LeftOut(SheetLeftOut::kStyleTooLong), 1U);

  // To the byte: a style of 63 bytes fits in 64 with the byte that ends it, and
  // one of 64 does not.
  Fixture exact(DocumentSheets::kNamesBytes, 64);
  exact.book.Put("fits.xhtml", Page("<style>" + std::string(63, ' ') + "</style>"));
  exact.book.Put("over.xhtml", Page("<style>" + std::string(64, ' ') + "</style>"));
  EXPECT_EQ(exact.Find("fits.xhtml"), (Paths{"<style>"}));
  EXPECT_EQ(exact.LeftOut(SheetLeftOut::kStyleTooLong), 0U);
  EXPECT_EQ(exact.Find("over.xhtml"), (Paths{}));
  EXPECT_EQ(exact.LeftOut(SheetLeftOut::kStyleTooLong), 1U);
}

TEST(DocumentSheets, SkipsAStyleOfAnotherTypeOrForAnotherMedium) {
  Fixture f;
  f.book.Put("page.xhtml", Page("<style type='text/x-other'>p { text-indent: 1em }</style>"
                                "<style media='print'>p { text-indent: 2em }</style>"
                                "<style media='screen' type='TEXT/CSS'>p { text-indent: 3em }</style>"
                                "<style></style>"));
  EXPECT_EQ(f.Find("page.xhtml"), (Paths{"<style>"}));
  EXPECT_EQ(f.rules.Rules(), 1U);
  EXPECT_EQ(f.told.leftOut, (Paths{"style for another medium: print"}));
}

TEST(DocumentSheets, DoesNotFollowAnImportInsideAStyleAndCountsIt) {
  Fixture f;
  f.book.Put("page.xhtml", Page("<style>@import 'a.css'; p { text-indent: 1em }</style>"));
  f.book.Put("a.css", "p { text-indent: 2em }");
  EXPECT_EQ(f.Find("page.xhtml"), (Paths{"<style>"}));
  EXPECT_EQ(f.told.leftOut, (Paths{"import in a style: a.css"}));
  EXPECT_EQ(f.book.opened, (Paths{"page.xhtml"}));
}

TEST(DocumentSheets, IgnoresAStyleInsideAComment) {
  Fixture f;
  f.book.Put("page.xhtml", Page("<!--[if gte mso 9]><style>p { text-indent: 1em }</style><![endif]-->"));
  EXPECT_EQ(f.Find("page.xhtml"), (Paths{}));
  EXPECT_EQ(f.rules.Rules(), 0U);
  EXPECT_EQ(f.LeftOutInAll(), 0U);
}

TEST(DocumentSheets, ReadsTheHeadAndNothingOfTheBody) {
  Fixture f;
  // DocumentSheets does not see a link and a style in the body, and does not
  // read a body of 200 KB.
  const std::string body =
      LinkTo("late.css") + "<style>p { text-indent: 1em }</style>" + std::string(200000, 'x') + "<p>The end.</p>";
  f.book.Put("page.xhtml", Page(LinkTo("a.css"), body));
  f.book.Put("a.css", "p { margin-left: 0 }");
  f.book.Put("late.css", "p { margin-left: 0 }");
  EXPECT_EQ(f.Find("page.xhtml"), (Paths{"a.css"}));
  EXPECT_LT(f.book.bytesRead, 4096U);
  EXPECT_EQ(f.LeftOutInAll(), 0U);
}

TEST(DocumentSheets, ReturnsNoSheetsForADocumentThatIsNotHtml) {
  Fixture f;
  f.book.Put("page.svg",
             "<?xml-stylesheet href='a.css' type='text/css'?><svg xmlns='http://www.w3.org/2000/svg'>"
             "<link rel='stylesheet' href='a.css'/><style>p { text-indent: 1em }</style>" +
                 std::string(50000, ' ') + "</svg>");
  f.book.Put("a.css", "p { margin-left: 0 }");
  EXPECT_EQ(f.Find("page.svg"), (Paths{}));
  EXPECT_LT(f.book.bytesRead, 2048U);
  EXPECT_EQ(f.LeftOutInAll(), 0U);
}

TEST(DocumentSheets, CountsAHeadItCannotParseToTheEndAndKeepsWhatCameBeforeIt) {
  Fixture f;
  f.book.Put("broken.xhtml", "<html><head>" + LinkTo("a.css") +
                                 "<style>p { text-indent: 1em }</style><meta charset='utf-8' charset='x'>"
                                 "</head><body/></html>");
  f.book.Put("cut.xhtml", "<html><head>" + LinkTo("a.css") + "<style>p { text-indent: 1em }");
  f.book.Put("a.css", "p { margin-left: 0 }");
  // `<meta>` has an attribute twice, which the parser does not repair: the
  // style before it was whole, and DocumentSheets keeps it.
  EXPECT_EQ(f.Find("broken.xhtml"), (Paths{"a.css", "<style>"}));
  EXPECT_EQ(f.told.leftOut, (Paths{"head read only in part: not well-formed"}));
  // A `<style>` that the document ends inside is closed there, as a browser
  // closes it.
  EXPECT_EQ(f.Find("cut.xhtml"), (Paths{"a.css", "<style>"}));
  EXPECT_EQ(f.LeftOut(SheetLeftOut::kHeadNotRead), 1U);

  // A file that fails partway yields the same result.
  f.book.Put("failing.xhtml", Page(LinkTo("a.css") + std::string(3000, ' ') + LinkTo("b.css")));
  f.book.Put("b.css", "p { margin-left: 0 }");
  f.book.FailAfter("failing.xhtml", 2000);
  EXPECT_EQ(f.Find("failing.xhtml"), (Paths{"a.css"}));
  EXPECT_EQ(f.told.leftOut.back(), "head read only in part: source failed");
}

TEST(DocumentSheets, CountsAFileThatFailsUnlessTheParserHasReportedTheBody) {
  const std::string page = Page(LinkTo("a.css"));
  const std::size_t body = page.find("<body>") + 6;

  // When the file is read in whole pieces, the parser reports the body in the
  // piece that holds it, and reading stops there, so the file never reaches the
  // point where it fails.
  Fixture whole;
  whole.book.Put("page.xhtml", page);
  whole.book.Put("a.css", "p { margin-left: 0 }");
  whole.book.FailAfter("page.xhtml", body + 3);
  EXPECT_EQ(whole.Find("page.xhtml"), (Paths{"a.css"}));
  EXPECT_EQ(whole.LeftOutInAll(), 0U);

  // A byte at a time yields the same result: the parser reports the tag as soon
  // as it has the tag's last byte.
  Fixture bytes;
  bytes.book = whole.book;
  bytes.book.FailAfter("page.xhtml", body + 3);
  bytes.book.pieceBytes = 1;
  EXPECT_EQ(bytes.Find("page.xhtml"), (Paths{"a.css"}));
  EXPECT_EQ(bytes.LeftOutInAll(), 0U);

  // A file that fails inside the tag, however its bytes come, counts as a head
  // that was not read through, as far as anything can tell.
  for (const bool byteAtATime : {false, true}) {
    Fixture inside;
    inside.book = whole.book;
    inside.book.FailAfter("page.xhtml", body - 2);
    if (byteAtATime) {
      inside.book.pieceBytes = 1;
    }
    EXPECT_EQ(inside.Find("page.xhtml"), (Paths{"a.css"})) << byteAtATime;
    ASSERT_FALSE(inside.told.leftOut.empty()) << byteAtATime;
    EXPECT_EQ(inside.told.leftOut.back(), "head read only in part: source failed") << byteAtATime;
    EXPECT_EQ(inside.LeftOutInAll(), 1U) << byteAtATime;
  }

  // And a file that fails well after its head is not counted, however its
  // bytes come.
  Fixture later;
  later.book.Put("page.xhtml", Page(LinkTo("a.css"), std::string(2000, 'x')));
  later.book.Put("a.css", "p { margin-left: 0 }");
  later.book.FailAfter("page.xhtml", later.book.Contents("page.xhtml").size() - 20);
  later.book.pieceBytes = 1;
  EXPECT_EQ(later.Find("page.xhtml"), (Paths{"a.css"}));
  EXPECT_EQ(later.LeftOutInAll(), 0U);
}

TEST(DocumentSheets, AcceptsADocumentItsCallerHasOpenedAndOpensOnlyItsSheets) {
  Fixture f;
  const std::string page = Page(LinkTo("../css/a.css") + "<style>p { text-indent: 1em }</style>");
  f.book.Put("text/page.xhtml", page);
  f.book.Put("css/a.css", "@import 'b.css'; p { margin-left: 0 }");
  f.book.Put("css/b.css", "h1 { margin-left: 0 }");
  // The document is whatever its caller opened: the name only sets the folder
  // that its links start from, and DocumentSheets does not look for it in the
  // book.
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): characters as the bytes they are.
  bn::core::MemoryByteSource source({reinterpret_cast<const std::uint8_t*>(page.data()), page.size()});
  EXPECT_EQ(f.sheets.Find("text/not-in-the-book.xhtml", source), SheetsStatus::kOk);
  EXPECT_TRUE(f.sheets.Finished());
  EXPECT_EQ(f.Listed(), (Paths{"css/b.css", "css/a.css", "<style>"}));
  EXPECT_EQ(f.book.opened, (Paths{"css/a.css", "css/b.css"}));
  EXPECT_EQ(f.LeftOutInAll(), 0U);

  // The same list as when it is opened by its path.
  Fixture byPath;
  byPath.book = f.book;
  EXPECT_EQ(byPath.Find("text/page.xhtml"), f.Listed());
  EXPECT_EQ(byPath.rules.Rules(), f.rules.Rules());
}

TEST(DocumentSheets, AcceptsADocumentOpenOnTheSameSourceAsItsSheets) {
  // The book has a single source for whatever is open, as a book in a ZIP file
  // has a single entry reader. The document comes from that source, and opening
  // the first sheet takes it over. DocumentSheets has read the head by then,
  // and never reads the long body.
  Fixture f;
  f.book.Put("page.xhtml", Page(LinkTo("a.css") + LinkTo("b.css"), std::string(100'000, 'x')));
  f.book.Put("a.css", "p { margin-left: 0 }");
  f.book.Put("b.css", "h1 { margin-left: 0 }");
  bn::core::ByteSource* const document = f.book.Open("page.xhtml");
  ASSERT_NE(document, nullptr);
  f.sheets.Begin("page.xhtml", *document);
  // The first step reads nothing and opens nothing: the document is open.
  EXPECT_TRUE(f.sheets.Step());
  EXPECT_EQ(f.book.opens, 1U);
  EXPECT_EQ(f.book.bytesRead, 0U);
  while (f.sheets.Step()) {
  }
  EXPECT_EQ(f.Listed(), (Paths{"a.css", "b.css"}));
  EXPECT_EQ(f.book.opened, (Paths{"page.xhtml", "a.css", "b.css"}));
  EXPECT_LT(f.book.bytesRead, 3000U);
  EXPECT_EQ(f.rules.Rules(), 2U);
}

TEST(DocumentSheets, ReturnsNoDocumentForAnOpenDocumentWithAnEmptyOrTooLongPath) {
  Fixture f;
  f.book.Put("page.xhtml", Page(LinkTo("a.css")));
  f.book.Put("a.css", "p { margin-left: 0 }");
  bn::core::ByteSource* const document = f.book.Open("page.xhtml");
  ASSERT_NE(document, nullptr);
  EXPECT_EQ(f.sheets.Find("", *document), SheetsStatus::kNoDocument);
  EXPECT_EQ(f.sheets.Find(std::string(bn::epub::kMaxBookPath + 1, 'x'), *document), SheetsStatus::kNoDocument);
  EXPECT_TRUE(f.sheets.Sheets().empty());
  // DocumentSheets read none of it, and looked for no sheet.
  EXPECT_EQ(f.book.bytesRead, 0U);
  EXPECT_EQ(f.book.opens, 1U);
  // A path exactly as long as a path may be is accepted.
  f.book.Put(std::string(bn::epub::kMaxBookPath - 6, 'x') + "/a.css", "p { margin-left: 0 }");
  bn::core::ByteSource* const again = f.book.Open("page.xhtml");
  ASSERT_NE(again, nullptr);
  EXPECT_EQ(f.sheets.Find(std::string(bn::epub::kMaxBookPath - 6, 'x') + "/p.htm", *again), SheetsStatus::kOk);
  EXPECT_EQ(f.Listed().size(), 1U);
}

TEST(DocumentSheets, ForgetsAGivenDocumentWhenItBeginsAnother) {
  Fixture f;
  const std::string first = Page(LinkTo("a.css"));
  f.book.Put("b.xhtml", Page(LinkTo("b.css")));
  f.book.Put("a.css", "p { margin-left: 0 }");
  f.book.Put("b.css", "h1 { margin-left: 0 }");
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): characters as the bytes they are.
  bn::core::MemoryByteSource source({reinterpret_cast<const std::uint8_t*>(first.data()), first.size()});
  // DocumentSheets begins with a source, and then begins another document by
  // its path before taking a step: it opens that document and leaves the source
  // alone.
  f.sheets.Begin("a.xhtml", source);
  EXPECT_EQ(f.Find("b.xhtml"), (Paths{"b.css"}));
  EXPECT_EQ(f.book.opened, (Paths{"b.xhtml", "b.css"}));
  // And beginning a book leaves nothing to step.
  f.sheets.Begin("a.xhtml", source);
  f.sheets.BeginBook();
  EXPECT_FALSE(f.sheets.Step());
  EXPECT_EQ(f.sheets.Status(), SheetsStatus::kNotStarted);
  // The source is unchanged, and the caller can still pass it.
  EXPECT_EQ(f.sheets.Find("a.xhtml", source), SheetsStatus::kOk);
  EXPECT_EQ(f.Listed(), (Paths{"a.css"}));
}

TEST(DocumentSheets, ReportsADocumentTheBookDoesNotHave) {
  Fixture f;
  EXPECT_EQ(f.sheets.Status(), SheetsStatus::kNotStarted);
  EXPECT_FALSE(f.sheets.Step());
  EXPECT_EQ(f.sheets.Find("gone.xhtml"), SheetsStatus::kNoDocument);
  EXPECT_FALSE(f.sheets.Finished());
  EXPECT_TRUE(f.sheets.Sheets().empty());
  EXPECT_EQ(f.sheets.Find(""), SheetsStatus::kNoDocument);
  EXPECT_EQ(f.sheets.Find(std::string(bn::epub::kMaxBookPath + 1, 'a')), SheetsStatus::kNoDocument);
  EXPECT_STREQ(bn::epub::SheetsStatusName(SheetsStatus::kNoDocument), "no document");
  // And DocumentSheets finds the next document as usual.
  f.book.Put("page.xhtml", Page(""));
  EXPECT_EQ(f.Find("page.xhtml"), (Paths{}));
}

TEST(DocumentSheets, CountsASheetWhoseFileFailsAndKeepsWhatWasReadOfIt) {
  Fixture f;
  f.book.Put("one.xhtml", Page(LinkTo("a.css")));
  f.book.Put("two.xhtml", Page(LinkTo("a.css")));
  f.book.Put("a.css",
             "@import 'b.css'; p { text-indent: 1em } " + std::string(2000, ' ') + " h1 { font-weight: bold }");
  f.book.Put("b.css", "p { margin-left: 0 }");
  f.book.FailAfter("a.css", 1500);
  EXPECT_EQ(f.Find("one.xhtml"), (Paths{"b.css", "a.css"}));
  EXPECT_EQ(f.told.leftOut, (Paths{"sheet read only in part: a.css"}));
  EXPECT_EQ(f.rules.Rules(), 2U);
  // Reported once: DocumentSheets does not read the sheet again for the next
  // document.
  EXPECT_EQ(f.Find("two.xhtml"), (Paths{"b.css", "a.css"}));
  EXPECT_EQ(f.LeftOut(SheetLeftOut::kSheetNotRead), 1U);
}

TEST(DocumentSheets, OpensOneFileOrReadsOnePieceAtEachStepAndNeverBoth) {
  Fixture f;
  std::string big = "@import 'b.css'; ";
  for (int i = 0; i < 400; ++i) {
    big += "p.c" + std::to_string(i) + " { text-indent: " + std::to_string(i) + "px }\n";
  }
  f.book.Put("page.xhtml", Page(std::string(5000, ' ') + LinkTo("a.css") + "<style>" + std::string(3000, ' ') +
                                "p { text-indent: 1em }</style>"));
  f.book.Put("a.css", big);
  f.book.Put("b.css", big);
  f.sheets.Begin("page.xhtml");
  int steps = 0;
  bool more = true;
  while (more) {
    const std::size_t opens = f.book.openSteps;
    const std::uint64_t bytes = f.book.bytesRead;
    more = f.sheets.Step();
    ++steps;
    const std::size_t opened = f.book.openSteps - opens;
    const std::uint64_t read = f.book.bytesRead - bytes;
    ASSERT_LE(opened, 1U) << "step " << steps;
    ASSERT_LE(read, DocumentSheets::kMostBytesPerStep) << "step " << steps;
    ASSERT_TRUE(opened == 0 || read == 0) << "step " << steps;
    ASSERT_LT(steps, 1000);
  }
  EXPECT_EQ(DocumentSheets::kMostBytesPerStep, 1024U);
  EXPECT_EQ(f.Listed(), (Paths{"b.css", "a.css", "<style>"}));
  // Many steps: the files are 30 KB between them.
  EXPECT_GT(steps, 30);
}

TEST(DocumentSheets, OpensAFileInAsManyStepsAsTheBookTakesAndDoesNothingElseInThem) {
  // A book in which finding any file takes seven steps, as finding a file
  // among thousands does.
  Fixture f;
  std::string big;
  for (int i = 0; i < 120; ++i) {
    big += "p.c" + std::to_string(i) + " { text-indent: " + std::to_string(i) + "px }\n";
  }
  f.book.Put("page.xhtml", Page(LinkTo("a.css") + LinkTo("gone.css") + "<style>" + big + "</style>"));
  f.book.Put("a.css", "@import 'b.css';\n" + big);
  f.book.Put("b.css", "p { margin-left: 0 }");
  f.book.Put("other.xhtml", Page(""));
  Fixture whole;
  whole.book = f.book;
  const Paths expected = whole.Find("page.xhtml");
  ASSERT_EQ(expected, (Paths{"b.css", "a.css", "<style>"}));
  f.book.stepsToOpen = 7;

  f.sheets.Begin("page.xhtml");
  int steps = 0;
  bool more = true;
  while (more) {
    const std::size_t openSteps = f.book.openSteps;
    const std::uint64_t bytes = f.book.bytesRead;
    more = f.sheets.Step();
    ++steps;
    const std::size_t opening = f.book.openSteps - openSteps;
    const std::uint64_t read = f.book.bytesRead - bytes;
    ASSERT_LE(opening, 1U) << "step " << steps;
    ASSERT_LE(read, DocumentSheets::kMostBytesPerStep) << "step " << steps;
    ASSERT_TRUE(opening == 0 || read == 0) << "step " << steps;
    ASSERT_LT(steps, 1000);
  }
  // The document, the two sheets, and the sheet that the book does not have.
  EXPECT_EQ(f.book.opened, (Paths{"page.xhtml", "a.css", "b.css", "gone.css"}));
  EXPECT_EQ(f.book.openSteps, 28U);
  EXPECT_EQ(f.Listed(), expected);
  EXPECT_EQ(f.rules.Rules(), whole.rules.Rules());
  EXPECT_EQ(f.rules.Bytes(), whole.rules.Bytes());
  EXPECT_EQ(f.told.leftOut, whole.told.leftOut);
  EXPECT_EQ(f.told.read, whole.told.read);
  // A document that the book does not have, found missing after seven steps.
  EXPECT_EQ(f.sheets.Find("nowhere.xhtml"), SheetsStatus::kNoDocument);
  EXPECT_EQ(f.book.openSteps, 35U);

  // Abandoned after each possible number of steps, which includes every step
  // of finding the document and each sheet. The next document finds the table
  // without the sheet that DocumentSheets had begun, and finding the first
  // document again yields the same result as an uninterrupted search.
  for (int stop = 0; stop < 90; ++stop) {
    f.sheets.BeginBook();
    f.sheets.Begin("page.xhtml");
    for (int step = 0; step < stop; ++step) {
      static_cast<void>(f.sheets.Step());
    }
    ASSERT_EQ(f.Find("other.xhtml"), (Paths{})) << stop;
    ASSERT_EQ(f.rules.Sheets(), f.sheets.SheetsRead()) << stop;
    ASSERT_EQ(f.Find("page.xhtml"), expected) << stop;
    ASSERT_EQ(f.rules.Rules(), whole.rules.Rules()) << stop;
    ASSERT_EQ(f.rules.Bytes(), whole.rules.Bytes()) << stop;
  }
  // And a book that begins part way through.
  for (int stop = 0; stop < 90; ++stop) {
    f.sheets.Begin("page.xhtml");
    for (int step = 0; step < stop; ++step) {
      static_cast<void>(f.sheets.Step());
    }
    f.sheets.BeginBook();
    ASSERT_EQ(f.rules.Sheets(), 0U) << stop;
    ASSERT_EQ(f.rules.Rules(), 0U) << stop;
    ASSERT_EQ(f.Find("page.xhtml"), expected) << stop;
    ASSERT_EQ(f.rules.Rules(), whole.rules.Rules()) << stop;
    ASSERT_EQ(f.rules.Bytes(), whole.rules.Bytes()) << stop;
  }
}

TEST(DocumentSheets, CountsASheetWithNoRoomInTheTableOrAmongTheNames) {
  // Nine documents with eight sheets each: the table holds 64.
  Fixture f(8192);
  for (int document = 0; document < 9; ++document) {
    std::string head;
    for (int sheet = 0; sheet < 8; ++sheet) {
      const std::string name = "s" + std::to_string((document * 8) + sheet) + ".css";
      head += LinkTo(name);
      f.book.Put(name, "p { margin-left: 0 }");
    }
    f.book.Put("d" + std::to_string(document) + ".xhtml", Page(head));
  }
  for (int document = 0; document < 8; ++document) {
    EXPECT_EQ(f.Find("d" + std::to_string(document) + ".xhtml").size(), 8U);
  }
  EXPECT_EQ(f.LeftOutInAll(), 0U);
  EXPECT_EQ(f.rules.Sheets(), 64U);
  EXPECT_EQ(f.Find("d8.xhtml"), (Paths{}));
  EXPECT_EQ(f.LeftOut(SheetLeftOut::kSheetTooMany), 8U);
  EXPECT_EQ(f.told.leftOut.back(), "sheet over the limit: s71.css");
  // And a document's own rules, with the table full.
  f.book.Put("own.xhtml", Page("<style>p { text-indent: 1em }</style>"));
  EXPECT_EQ(f.Find("own.xhtml"), (Paths{}));
  EXPECT_EQ(f.told.leftOut.back(), "sheet over the limit: style");

  // Room for the names of two sheets and no more.
  Fixture small(10);
  small.book.Put("page.xhtml", Page(LinkTo("a.css") + LinkTo("b.css") + LinkTo("c.css") + LinkTo("a.css")));
  for (const char* name : {"a.css", "b.css", "c.css"}) {
    small.book.Put(name, "p { margin-left: 0 }");
  }
  EXPECT_EQ(small.Find("page.xhtml"), (Paths{"b.css", "a.css"}));
  EXPECT_EQ(small.told.leftOut, (Paths{"sheet over the limit: c.css"}));
  EXPECT_EQ(small.sheets.NamesBytes(), 10U);
}

// A sheet of `count` rules, each for a class of its own that no document has,
// and then `rules`.
std::string LongSheet(int count, const std::string& rules) {
  std::string sheet;
  for (int i = 0; i < count; ++i) {
    sheet.append(".unused-").append(std::to_string(i)).append(" { margin-left: 1px; text-indent: 2em }\n");
  }
  return sheet + rules;
}

// Reads the names of the document at `path` in the fixture's book.
struct NamesOf {
  NamesOf(Fixture& f, std::string_view path) {
    names.Clear();
    bn::core::ByteSource* const source = f.book.Open(path);
    EXPECT_NE(source, nullptr);
    if (source != nullptr) {
      EXPECT_EQ(f.parser.Parse(*source, names), bn::epub::XmlStatus::kOk);
    }
  }
  std::vector<std::uint8_t> memory = std::vector<std::uint8_t>(bn::epub::DocumentNames::kBytes);
  bn::epub::DocumentNames names{memory};
};

// Finds the sheets of the document at `path` with its names.
Paths FindWithNames(Fixture& f, std::string_view path) {
  const NamesOf of(f, path);
  bn::core::ByteSource* const source = f.book.Open(path);
  EXPECT_NE(source, nullptr);
  if (source == nullptr) {
    return {};
  }
  f.sheets.Begin(path, *source, of.names);
  while (f.sheets.Step()) {
  }
  EXPECT_EQ(f.sheets.Status(), SheetsStatus::kOk);
  return f.Listed();
}

TEST(DocumentSheets, KeepsTheRulesThatADocumentCanUseWhereTheTableHasNoRoomForAll) {
  Fixture f(DocumentSheets::kNamesBytes, DocumentSheets::kStyleBytes, 2048);
  f.book.Put("a.xhtml", Page(LinkTo("long.css") + "<style>.own { width: 1px } .not-here { width: 2px }</style>",
                             "<p class='a own'/>"));
  f.book.Put("b.xhtml", Page(LinkTo("long.css"), "<p class='b'/>"));
  f.book.Put("long.css",
             "@import 'fonts.css';\n" + LongSheet(300, "p { float: left } .a { width: 3px } .b { width: 4px }"));
  f.book.Put("fonts.css", "body { font-family: serif } q { font-family: serif }");
  EXPECT_FALSE(f.sheets.Overflowed());
  EXPECT_EQ(f.Find("a.xhtml"), (Paths{"fonts.css", "long.css", "<style>"}));
  EXPECT_TRUE(f.sheets.Overflowed());
  EXPECT_GT(f.sheets.RulesLeftOut(), 200U);

  // With the document's names, the same list, and only the rules for them:
  // `body`, `p`, `.a` and the document's own.
  EXPECT_EQ(FindWithNames(f, "a.xhtml"), (Paths{"fonts.css", "long.css", "<style>"}));
  EXPECT_EQ(f.rules.Rules(), 4U);
  EXPECT_EQ(f.sheets.RulesLeftOut(), 0U);
  EXPECT_EQ(f.sheets.SheetsRead(), 2U);
  EXPECT_TRUE(f.sheets.Overflowed()) << "the book still has more than there is room for";
  EXPECT_EQ(FindWithNames(f, "b.xhtml"), (Paths{"fonts.css", "long.css"}));
  EXPECT_EQ(f.rules.Rules(), 3U);

  // Without names, it reads the sheets again for every document: the table
  // holds the rules of `b.xhtml` alone.
  EXPECT_EQ(f.Find("a.xhtml"), (Paths{"fonts.css", "long.css", "<style>"}));
  EXPECT_GT(f.rules.Rules(), 10U);
  EXPECT_GT(f.sheets.RulesLeftOut(), 200U);

  // The next book begins with nothing over the limit.
  f.sheets.BeginBook();
  EXPECT_FALSE(f.sheets.Overflowed());
  EXPECT_EQ(f.rules.Sheets(), 0U);
}

TEST(DocumentSheets, CountsOnlyTheRulesThatTheDocumentCanUseAmongThoseLeftOut) {
  // Of 300 rules that each name the document's element, few fit.
  std::string sheet;
  for (int i = 0; i < 300; ++i) {
    sheet += "p { margin-left: " + std::to_string(i) + "px; text-indent: 70000px } .unused { float: left }\n";
  }
  Fixture f(DocumentSheets::kNamesBytes, DocumentSheets::kStyleBytes, 1024);
  f.book.Put("page.xhtml", Page(LinkTo("long.css")));
  f.book.Put("long.css", sheet);
  EXPECT_EQ(FindWithNames(f, "page.xhtml"), (Paths{"long.css"}));
  EXPECT_GT(f.rules.Rules(), 20U);
  EXPECT_EQ(f.rules.Rules() + f.sheets.RulesLeftOut(), 300U);
}

TEST(DocumentSheets, KnowsAtTheStepThatLeavesOutARuleThatTheBookHasMoreThanThereIsRoomFor) {
  Fixture f(DocumentSheets::kNamesBytes, DocumentSheets::kStyleBytes, 2048);
  f.book.Put("page.xhtml", Page(LinkTo("long.css"), "<p class='last'/>"));
  f.book.Put("long.css", LongSheet(3000, ".last { float: left }"));
  f.sheets.Begin("page.xhtml");
  while (!f.sheets.Overflowed()) {
    ASSERT_TRUE(f.sheets.Step());
  }
  // It has read little of the sheet, and a caller may begin again there.
  EXPECT_LT(f.book.bytesRead, 12000U);
  EXPECT_EQ(FindWithNames(f, "page.xhtml"), (Paths{"long.css"}));
  EXPECT_EQ(f.rules.Rules(), 1U);
}

TEST(DocumentSheets, MakesRoomForTheSheetsOfEachDocumentWhereTheBookHasTooMany) {
  // Nine documents with eight sheets each, as above: the last eight sheets are
  // over the limit until DocumentSheets forgets the others.
  Fixture f(8192);
  for (int document = 0; document < 9; ++document) {
    std::string head;
    for (int sheet = 0; sheet < 8; ++sheet) {
      const std::string name = "s" + std::to_string((document * 8) + sheet) + ".css";
      head += LinkTo(name);
      f.book.Put(name, "p { margin-left: 0 }");
    }
    f.book.Put("d" + std::to_string(document) + ".xhtml", Page(head));
  }
  for (int document = 0; document < 8; ++document) {
    (void)f.Find("d" + std::to_string(document) + ".xhtml");
    EXPECT_FALSE(f.sheets.Overflowed());
  }
  EXPECT_EQ(f.Find("d8.xhtml"), (Paths{}));
  EXPECT_TRUE(f.sheets.Overflowed());
  EXPECT_EQ(FindWithNames(f, "d8.xhtml").size(), 8U);
  EXPECT_EQ(f.rules.Rules(), 8U);
}

TEST(DocumentSheets, RemembersAFixedNumberOfImportsInABookAndCountsTheRest) {
  Fixture f(8192);
  std::string imports;
  for (int i = 0; i < 70; ++i) {
    imports += "@import 'i" + std::to_string(i % 35) + ".css';\n";
  }
  f.book.Put("page.xhtml", Page(LinkTo("a.css")));
  f.book.Put("a.css", imports);
  for (int i = 0; i < 35; ++i) {
    f.book.Put("i" + std::to_string(i) + ".css", "p { margin-left: 0 }");
  }
  EXPECT_EQ(DocumentSheets::kMaxImports, 64U);
  // The 35 it imports, and itself; the last six of its 70 imports are of
  // sheets it had imported already.
  EXPECT_EQ(f.Find("page.xhtml").size(), 36U);
  EXPECT_EQ(f.LeftOut(SheetLeftOut::kImportTooMany), 6U);
  EXPECT_TRUE(f.sheets.Overflowed());
}

TEST(DocumentSheets, LeavesTheTableIntactWhenItBeginsADocumentPartWayThroughAnother) {
  Fixture f;
  std::string big;
  for (int i = 0; i < 120; ++i) {
    big += "p.c" + std::to_string(i) + " { text-indent: " + std::to_string(i) + "px }\n";
  }
  f.book.Put("page.xhtml", Page(LinkTo("a.css") + "<style>" + big + "</style>"));
  f.book.Put("a.css", "@import 'b.css';\n" + big);
  f.book.Put("b.css", "p { margin-left: 0 }");
  f.book.Put("other.xhtml", Page(""));
  // Abandoned after each possible number of steps: the next document finds the
  // table without the sheet that was half read, and finding the first document
  // again yields the same result as an uninterrupted search.
  Fixture whole;
  whole.book = f.book;
  const Paths expected = whole.Find("page.xhtml");
  ASSERT_EQ(expected, (Paths{"b.css", "a.css", "<style>"}));
  for (int stop = 0; stop < 60; ++stop) {
    f.sheets.BeginBook();
    f.sheets.Begin("page.xhtml");
    for (int step = 0; step < stop; ++step) {
      static_cast<void>(f.sheets.Step());
    }
    ASSERT_EQ(f.Find("other.xhtml"), (Paths{})) << stop;
    const std::uint32_t rulesBetween = f.rules.Rules();
    ASSERT_EQ(f.rules.Sheets(), f.sheets.SheetsRead()) << stop;
    ASSERT_EQ(f.Find("page.xhtml"), expected) << stop;
    ASSERT_EQ(f.rules.Rules(), whole.rules.Rules()) << stop;
    ASSERT_EQ(f.rules.Bytes(), whole.rules.Bytes()) << stop;
    ASSERT_LE(rulesBetween, whole.rules.Rules()) << stop;
  }
}

TEST(DocumentSheets, ForgetsEverySheetAndEveryCountWhenABookBegins) {
  Fixture f;
  f.book.Put("page.xhtml", Page(LinkTo("a.css") + LinkTo("gone.css") + "<style>p { text-indent: 1em }</style>"));
  f.book.Put("a.css", "p { margin-left: 0 }");
  EXPECT_EQ(f.Find("page.xhtml"), (Paths{"a.css", "<style>"}));
  EXPECT_EQ(f.LeftOutInAll(), 1U);
  f.sheets.BeginBook();
  EXPECT_EQ(f.rules.Sheets(), 0U);
  EXPECT_EQ(f.sheets.SheetsRead(), 0U);
  EXPECT_EQ(f.sheets.NamesBytes(), 0U);
  EXPECT_EQ(f.LeftOutInAll(), 0U);
  EXPECT_TRUE(f.sheets.Sheets().empty());
  f.book.opened.clear();
  EXPECT_EQ(f.Find("page.xhtml"), (Paths{"a.css", "<style>"}));
  EXPECT_EQ(f.book.opened, (Paths{"page.xhtml", "a.css", "gone.css"}));
}

TEST(DocumentSheets, StartsCleanWhenABookBeginsPartWayThroughADocument) {
  Fixture f;
  std::string big;
  for (int i = 0; i < 120; ++i) {
    big += "p.c" + std::to_string(i) + " { text-indent: " + std::to_string(i) + "px }\n";
  }
  f.book.Put("page.xhtml", Page(LinkTo("a.css") + "<style>" + big + "</style>"));
  f.book.Put("a.css", big);
  Fixture whole;
  whole.book = f.book;
  const Paths expected = whole.Find("page.xhtml");
  // After each possible number of steps: in the head, in the sheet, and in the
  // document's own rules.
  for (int stop = 0; stop < 40; ++stop) {
    f.sheets.Begin("page.xhtml");
    for (int step = 0; step < stop; ++step) {
      static_cast<void>(f.sheets.Step());
    }
    f.sheets.BeginBook();
    ASSERT_EQ(f.rules.Sheets(), 0U) << stop;
    ASSERT_EQ(f.rules.Rules(), 0U) << stop;
    ASSERT_EQ(f.Find("page.xhtml"), expected) << stop;
    ASSERT_EQ(f.rules.Rules(), whole.rules.Rules()) << stop;
    ASSERT_EQ(f.rules.Bytes(), whole.rules.Bytes()) << stop;
  }
}

TEST(DocumentSheets, CountsAHeadItHasNoMemoryToParse) {
  // A parser with no room to begin: the document exists, and the parser could
  // read none of its head.
  FakeBook book;
  book.Put("page.xhtml", Page(LinkTo("a.css")));
  book.Put("a.css", "p { margin-left: 0 }");
  std::vector<std::uint8_t> none(16);
  bn::epub::XmlParser parser(none);
  bn::epub::CssReader reader;
  std::vector<std::uint8_t> tableMemory(4096);
  CssRules rules(tableMemory);
  std::vector<char> names(DocumentSheets::kNamesBytes);
  std::vector<std::uint8_t> style(DocumentSheets::kStyleBytes);
  DocumentSheets sheets(book, parser, reader, rules, names, style);
  Told told;
  sheets.SetListener(&told);
  sheets.BeginBook();
  EXPECT_EQ(sheets.Find("page.xhtml"), SheetsStatus::kOk);
  EXPECT_TRUE(sheets.Sheets().empty());
  EXPECT_EQ(told.leftOut, (Paths{"head read only in part: no memory"}));
}

TEST(DocumentSheets, SkipsAnEntityInTheHead) {
  Fixture f;
  f.book.Put("page.xhtml",
             "<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML 1.1//EN' 'http://www.w3.org/TR/xhtml11/DTD/xhtml11.dtd'>"
             "<html><head><title>A&nbsp;page</title>" +
                 LinkTo("a.css") +
                 "<style>p { text-indent:&nbsp;1em } h1 { font-weight: bold }</style>"
                 "</head><body/></html>");
  f.book.Put("a.css", "p { margin-left: 0 }");
  EXPECT_EQ(f.Find("page.xhtml"), (Paths{"a.css", "<style>"}));
  EXPECT_EQ(f.LeftOutInAll(), 0U);
  // The entity is not text: the style's text is what surrounds it, which holds
  // two rules besides the sheet's one.
  EXPECT_EQ(f.rules.Rules(), 3U);
}

TEST(DocumentSheets, ReadsTheTextOfAnElementInsideAStyleWithTheRest) {
  Fixture f;
  f.book.Put("page.xhtml",
             Page("<style><b>p { text-indent: 1em }</b> h1 { font-weight: bold }<i/></style>" + LinkTo("a.css")));
  f.book.Put("a.css", "p { margin-left: 0 }");
  // The link after it is still a link: the style ended at its end tag.
  EXPECT_EQ(f.Find("page.xhtml"), (Paths{"a.css", "<style>"}));
  EXPECT_EQ(f.rules.Rules(), 3U);
}

TEST(DocumentSheets, CountsAnImportWhoseNameDoesNotFit) {
  Fixture f(12);
  f.book.Put("page.xhtml", Page(LinkTo("a.css")));
  f.book.Put("a.css", "@import 'a-longer-name.css'; @import 'b.css'; p { margin-left: 0 }");
  f.book.Put("a-longer-name.css", "p { margin-left: 0 }");
  f.book.Put("b.css", "p { margin-left: 0 }");
  EXPECT_EQ(f.Find("page.xhtml"), (Paths{"b.css", "a.css"}));
  EXPECT_EQ(f.told.leftOut, (Paths{"sheet over the limit: a-longer-name.css"}));
  EXPECT_EQ(f.sheets.NamesBytes(), 10U);
}

TEST(DocumentSheets, LeavesOutEverySheetWhenSomethingElseHasFilledTheTable) {
  // DocumentSheets expects to be the only one adding to the table. If something
  // else has filled it, DocumentSheets leaves out and counts the sheets that a
  // document requests, and does not open them.
  Fixture f;
  for (std::size_t i = 0; i < CssRules::kMaxSheets; ++i) {
    std::uint8_t number = 0;
    ASSERT_TRUE(f.rules.BeginSheet(number));
    f.rules.EndSheet();
  }
  f.book.Put("page.xhtml", Page(LinkTo("a.css") + "<style>p { text-indent: 1em }</style>"));
  f.book.Put("a.css", "p { margin-left: 0 }");
  EXPECT_EQ(f.Find("page.xhtml"), (Paths{}));
  EXPECT_EQ(f.told.leftOut, (Paths{"sheet over the limit: a.css", "sheet over the limit: style"}));
  EXPECT_EQ(f.book.opened, (Paths{"page.xhtml"}));
}

TEST(DocumentSheets, NamesEveryKindOfThingItLeavesOut) {
  EXPECT_STREQ(bn::epub::SheetsStatusName(SheetsStatus::kOk), "ok");
  EXPECT_STREQ(bn::epub::SheetsStatusName(SheetsStatus::kNotStarted), "not started");
  std::vector<std::string> names;
  for (std::size_t kind = 0; kind < bn::epub::kSheetLeftOutKinds; ++kind) {
    names.emplace_back(bn::epub::SheetLeftOutName(static_cast<SheetLeftOut>(kind)));
    EXPECT_NE(names.back(), "?");
  }
  std::sort(names.begin(), names.end());
  EXPECT_EQ(std::adjacent_find(names.begin(), names.end()), names.end());
}

// ---- Books made at random, compared with a plain reference ----

std::string RandomHead(std::mt19937& random, int sheets) {
  const auto pick = [&](int below) { return static_cast<int>(random() % static_cast<unsigned>(below)); };
  std::string head;
  const int things = pick(7);
  for (int i = 0; i < things; ++i) {
    const int kind = pick(10);
    if (kind < 6) {
      static const char* const kRels[] = {"stylesheet", "stylesheet",           "stylesheet",
                                          "Stylesheet", "alternate stylesheet", "icon"};
      static const char* const kMore[] = {"",
                                          "",
                                          "",
                                          "type='text/css'",
                                          "media='screen'",
                                          "media='print'",
                                          "type='text/plain'",
                                          "media='(min-width: 1px)'"};
      const char* const letter = pick(6) == 0 ? "S" : "s";
      const std::string href =
          pick(8) == 0 ? "http://example.org/x.css" : letter + std::to_string(pick(sheets + 2)) + ".css";
      const char* const rel = kRels[pick(6)];
      const char* const more = kMore[pick(8)];
      head += std::string("<link rel='") + rel + "' href='" + href + "' " + more + "/>";
    } else if (kind < 8) {
      static const char* const kStyles[] = {"p { text-indent: 1em }", "", "@import 's0.css'; h1 { font-weight: bold }",
                                            "p { margin: 0", "h2 { font-style: italic } p { text-indent: 0 }"};
      const char* const media = pick(5) == 0 ? " media='print'" : "";
      const char* const style = kStyles[pick(5)];
      const auto spaces = static_cast<std::size_t>(pick(3) == 0 ? pick(200) : 0);
      head += std::string("<style") + media + ">" + style + std::string(spaces, ' ') + "</style>";
    } else if (kind == 8) {
      head += "<meta name='x' content='y'/>";
    } else {
      head += "<!-- a comment <style>p { margin: 0 }</style> -->";
    }
  }
  return head;
}

TEST(DocumentSheets, AgreesWithTheReferenceImplementationOnRandomBooks) {
  std::mt19937 random(20261124);  // NOLINT(bugprone-random-generator-seed): the same run every time.
  const auto pick = [&](int below) { return static_cast<int>(random() % static_cast<unsigned>(below)); };
  std::uint32_t leftOut = 0;
  std::uint32_t ownRules = 0;
  std::size_t listed = 0;
  for (int book = 0; book < 300; ++book) {
    Fixture f(DocumentSheets::kNamesBytes, 160);
    f.book.pieceBytes = pick(3) == 0 ? static_cast<std::size_t>(1 + pick(700)) : FakeBook::kNever;
    const int sheets = 1 + pick(9);
    for (int sheet = 0; sheet < sheets; ++sheet) {
      std::string text;
      for (int imports = pick(4) == 0 ? 1 + pick(3) : 0; imports > 0; --imports) {
        if (pick(10) == 0) {
          text += "@import 'http://example.org/y.css';";
        } else {
          const int imported = pick(sheets + 1);
          const char* const media = pick(6) == 0 ? " print" : "";
          const char* const ending = pick(6) == 0 ? ".CSS" : ".css";
          text += "@import 's" + std::to_string(imported) + ending + "'" + media + ";";
        }
      }
      text += "p.s" + std::to_string(sheet) + " { text-indent: " + std::to_string(sheet) + "em }";
      f.book.Put("s" + std::to_string(sheet) + ".css", text);
      if (pick(12) == 0) {
        f.book.FailAfter("s" + std::to_string(sheet) + ".css", static_cast<std::size_t>(pick(40)));
      }
    }
    const int documents = 1 + pick(5);
    for (int document = 0; document < documents; ++document) {
      std::string page = Page(RandomHead(random, sheets));
      if (pick(10) == 0) {
        page.resize(static_cast<std::size_t>(pick(static_cast<int>(page.size()))));
      }
      f.book.Put("d" + std::to_string(document) + ".xhtml", page);
    }
    bn::test::SheetsReference reference(f.book, 160, f.parserMemory.size());
    for (int turn = 0; turn < documents + 2; ++turn) {
      const std::string name = "d" + std::to_string(pick(documents)) + ".xhtml";
      std::array<std::uint32_t, bn::epub::kSheetLeftOutKinds> before{};
      for (std::size_t kind = 0; kind < before.size(); ++kind) {
        before[kind] = f.sheets.LeftOut(static_cast<SheetLeftOut>(kind));
      }
      const bn::test::SheetsExpected expected = reference.For(name);
      ASSERT_TRUE(expected.document);
      // Every other document is passed already open, which yields the same
      // result.
      ASSERT_EQ(turn % 2 == 0 ? f.Find(name) : f.FindGiven(name), expected.sheets)
          << "book " << book << ", " << name << ":\n"
          << f.book.Contents(name);
      for (std::size_t kind = 0; kind < before.size(); ++kind) {
        ASSERT_EQ(f.sheets.LeftOut(static_cast<SheetLeftOut>(kind)) - before[kind], expected.leftOut[kind])
            << "book " << book << ", " << name << ", " << bn::epub::SheetLeftOutName(static_cast<SheetLeftOut>(kind))
            << ":\n"
            << f.book.Contents(name);
        leftOut += expected.leftOut[kind];
      }
      listed += expected.sheets.size();
      // The document's own rules, which beginning a document removes again: the
      // rules of its `<style>` texts, each read to its own end.
      ASSERT_EQ(f.rules.LeftOutForRoom() + f.rules.LeftOutForNodes(), 0U);
      const std::uint32_t with = f.rules.Rules();
      f.sheets.Begin(name);
      ASSERT_EQ(with - f.rules.Rules(), bn::test::SheetsReference::OwnRules(expected))
          << "book " << book << ", " << name << ":\n"
          << f.book.Contents(name);
      ownRules += with - f.rules.Rules();
    }
    // Nothing here is large enough to need more room than there is.
    ASSERT_EQ(f.LeftOut(SheetLeftOut::kSheetTooMany), 0U);
    ASSERT_EQ(f.LeftOut(SheetLeftOut::kImportTooMany), 0U);
  }
  // The books were worth making: they listed sheets and left things out.
  EXPECT_GT(listed, 500U);
  EXPECT_GT(leftOut, 300U);
  EXPECT_GT(ownRules, 100U);
}

TEST(DocumentSheets, ListsWhatGoingAlongEveryChainOfImportsLists) {
  // Books whose sheets import one another in every way: again and again, in
  // rings, and further down than imports are followed. The reference goes along
  // every chain of imports from every link, and DocumentSheets through a sheet
  // only a few times, and their lists must be the same.
  std::mt19937 random(20261223);  // NOLINT(bugprone-random-generator-seed): the same run every time.
  const auto pick = [&](int below) { return static_cast<int>(random() % static_cast<unsigned>(below)); };
  Fixture f;
  bn::test::SheetsReference reference(f.book, DocumentSheets::kStyleBytes, f.parserMemory.size());
  std::array<std::uint32_t, bn::epub::kSheetLeftOutKinds> leftOut{};
  std::size_t compared = 0;
  std::size_t mostListed = 0;
  std::size_t mostGiven = 0;
  for (int book = 0; book < 1500; ++book) {
    // Each book has a folder of its own, and imports reach nothing outside it.
    const std::string folder = std::to_string(book) + "/";
    const auto path = [&folder](int sheet) { return folder + "s" + std::to_string(sheet) + ".css"; };
    f.sheets.BeginBook();
    reference.BeginBook();
    const int sheets = 2 + pick(10);
    // The most imports that a sheet has, and how far on a sheet's imports lead:
    // in a quarter of the books any sheet may import any other, and in the rest
    // most imports lead to a later sheet, so that chains are long.
    const int mostImports = 1 + pick(8);
    const bool anyway = pick(4) == 0;
    for (int sheet = 0; sheet < sheets; ++sheet) {
      std::string text;
      for (int imports = pick(mostImports + 1); imports > 0; --imports) {
        const int back = pick(12);
        const int ahead = 1 + pick(3);
        const int other = pick(sheets + 1);
        text += "@import 's" + std::to_string(anyway || back == 0 ? other : sheet + ahead) + ".css';";
      }
      f.book.Put(path(sheet), text + "p { margin-left: 0 }");
    }
    std::string links;
    for (int link = 1 + pick(4); link > 0; --link) {
      links += LinkTo("s" + std::to_string(pick(sheets)) + ".css");
    }
    f.book.Put(folder + "page.xhtml", Page(links));
    const bn::test::SheetsExpected expected = reference.For(folder + "page.xhtml");
    mostGiven = std::max(mostGiven, reference.Given());
    if (!expected.whole) {
      continue;
    }
    ++compared;
    const auto written = [&] {
      std::string text = links;
      for (int sheet = 0; sheet < sheets; ++sheet) {
        text += "\n" + path(sheet) + ": " + std::string(f.book.Contents(path(sheet)));
      }
      return text;
    };
    ASSERT_EQ(f.Find(folder + "page.xhtml"), expected.sheets) << written();
    mostListed = std::max(mostListed, expected.sheets.size());
    for (std::size_t kind = 0; kind < leftOut.size(); ++kind) {
      const auto what = static_cast<SheetLeftOut>(kind);
      ASSERT_EQ(f.LeftOut(what), expected.leftOut[kind]) << bn::epub::SheetLeftOutName(what) << ":\n" << written();
      leftOut[kind] += expected.leftOut[kind];
    }
  }
  // The books were worth making: nearly all could be compared, some of them had
  // many more chains than sheets, and every reason to leave an import out came up.
  EXPECT_GT(compared, 1400U);
  EXPECT_GE(mostListed, 10U);
  EXPECT_GT(mostGiven, 1000U);
  for (const SheetLeftOut what :
       {SheetLeftOut::kImportNotInBook, SheetLeftOut::kImportTooDeep, SheetLeftOut::kImportLoop}) {
    EXPECT_GT(leftOut[std::to_underlying(what)], 100U) << bn::epub::SheetLeftOutName(what);
  }
}

}  // namespace
