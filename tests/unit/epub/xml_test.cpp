#include "epub/xml.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <numeric>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "clock_fakes.h"
#include "core/byte_source.h"
#include "core/checksum.h"
#include "core/metrics.h"
#include "core/work_slice.h"
#include "epub/xml_digest.h"
#include "source_fakes.h"

namespace {

using bn::epub::XmlAttributes;
using bn::epub::XmlParser;
using bn::epub::XmlRepairs;
using bn::epub::XmlStatus;
using bn::test::PieceSource;

// expat's numbers for the errors that the tests cause (its XML_Error).
constexpr int kSyntax = 2;
constexpr int kNoElements = 3;
constexpr int kInvalidToken = 4;
constexpr int kUnclosedToken = 5;
constexpr int kTagMismatch = 7;
constexpr int kDuplicateAttribute = 8;
constexpr int kJunkAfterDocument = 9;
constexpr int kUndefinedEntity = 11;
constexpr int kUnknownEncoding = 18;

std::span<const std::uint8_t> BytesOf(std::string_view text) {
  return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

// Records everything that a parser reports, one line for each event:
//
//   (name          an element begins
//   Aname value    one of its attributes
//   )name          an element ends
//   -text          text, with the pieces it came in joined together
//   &name          an entity that the parser did not expand
//
// with the line ends, tabs, carriage returns and backslashes in text and
// values written as \n, \t, \r and \\.
class Recorder final : public bn::epub::XmlHandler {
 public:
  void OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept override {
    FlushText();
    events += "(" + std::string(name) + "\n";
    for (std::size_t i = 0; i < attributes.Count(); ++i) {
      events += "A" + std::string(attributes.Name(i)) + " " + Escaped(attributes.Value(i)) + "\n";
    }
    if (stopAt == name && parser != nullptr) {
      parser->Stop();
    }
    if (onStart) {
      onStart(name);
    }
  }
  void OnEndElement(std::string_view name) noexcept override {
    FlushText();
    events += ")" + std::string(name) + "\n";
  }
  void OnText(std::string_view piece) noexcept override {
    text_ += piece;
    pieces.emplace_back(piece);
  }
  void OnEntity(std::string_view name) noexcept override {
    FlushText();
    events += "&" + std::string(name) + "\n";
  }

  // Returns every event so far.
  std::string Events() {
    FlushText();
    return events;
  }

  std::string events;
  std::vector<std::string> pieces;  // Text in exactly the pieces the parser reported.
  // Stops the parser when an element of this name begins.
  std::string stopAt;
  XmlParser* parser = nullptr;
  void (*onStart)(std::string_view name) = nullptr;

 private:
  static std::string Escaped(std::string_view raw) {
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
  void FlushText() {
    if (!text_.empty()) {
      events += "-" + Escaped(text_) + "\n";
      text_.clear();
    }
  }
  std::string text_;
};

// A parser with its own memory.
struct XmlFixture {
  explicit XmlFixture(std::size_t memoryBytes = 32'768) : memory(memoryBytes), parser(memory) {}

  // Parses `document`, read `pieceBytes` at a time and repaired as `repairs`
  // says, and returns the events.
  std::string Parse(std::string_view document, std::size_t pieceBytes = 4096, XmlRepairs repairs = XmlRepairs::kNone) {
    recorder = Recorder();
    recorder.parser = &parser;
    PieceSource source(document, pieceBytes);
    status = parser.Begin(source, recorder, XmlParser::kAllTags, repairs);
    while (parser.Step()) {
    }
    status = parser.Status();
    EXPECT_EQ(status, parser.Status());
    EXPECT_TRUE(parser.Memory().IsConsistent());
    EXPECT_EQ(parser.Memory().MisuseCount(), 0u);
    return recorder.Events();
  }

  std::vector<std::uint8_t> memory;
  XmlParser parser;
  Recorder recorder;
  XmlStatus status = XmlStatus::kNotStarted;
};

TEST(XmlParser, LendsMemoryOnlyAfterTheDocumentAndTakesItBackOnBegin) {
  XmlFixture f;
  PieceSource source("<p>text</p>", 3);
  ASSERT_EQ(f.parser.Begin(source, f.recorder), XmlStatus::kOk);
  EXPECT_EQ(f.parser.ScratchAfterDocument(64), nullptr);
  while (f.parser.Step()) {
  }
  ASSERT_TRUE(f.parser.Finished());
  const auto offset = f.parser.ByteOffset();
  auto* scratch = static_cast<std::uint8_t*>(f.parser.ScratchAfterDocument(24000));
  ASSERT_NE(scratch, nullptr);
  std::fill_n(scratch, 24000, std::uint8_t{0xff});
  EXPECT_EQ(f.parser.ScratchAfterDocument(1), nullptr);
  EXPECT_EQ(f.parser.ByteOffset(), offset);
  EXPECT_EQ(f.parser.Status(), XmlStatus::kOk);
  f.Parse("<broken>");
  ASSERT_EQ(f.status, XmlStatus::kNotWellFormed);
  const auto failedAt = f.parser.ByteOffset();
  EXPECT_NE(f.parser.ScratchAfterDocument(24000), nullptr);
  EXPECT_EQ(f.parser.ByteOffset(), failedAt);
  f.Parse("<ok/>");
  EXPECT_TRUE(f.parser.Finished());
}

TEST(XmlParser, ReportsElementsAttributesAndText) {
  XmlFixture f;
  const std::string events = f.Parse(R"(<?xml version="1.0" encoding="UTF-8"?>
<package version="3.0" unique-identifier="id">
  <metadata><title>The Book</title></metadata>
  <item id="c1" href="text/chapter%201.xhtml" media-type="application/xhtml+xml"/>
</package>)");
  EXPECT_EQ(f.status, XmlStatus::kOk);
  EXPECT_TRUE(f.parser.Finished());
  EXPECT_EQ(events,
            "(package\n"
            "Aversion 3.0\n"
            "Aunique-identifier id\n"
            "-\\n  \n"
            "(metadata\n"
            "(title\n"
            "-The Book\n"
            ")title\n"
            ")metadata\n"
            "-\\n  \n"
            "(item\n"
            "Aid c1\n"
            "Ahref text/chapter%201.xhtml\n"
            "Amedia-type application/xhtml+xml\n"
            ")item\n"
            "-\\n\n"
            ")package\n");
  EXPECT_EQ(f.parser.ErrorCode(), 0);
  EXPECT_EQ(f.parser.Line(), 5u);
}

TEST(XmlParser, ReportsNamesAsWrittenWithTheirPrefixes) {
  XmlFixture f;
  // The document never declares the epub prefix, which strict namespace
  // processing would reject. Books do this.
  EXPECT_EQ(
      f.Parse(R"(<opf:package xmlns:opf="http://www.idpf.org/2007/opf" xmlns:dc="http://purl.org/dc/elements/1.1/">)"
              R"(<dc:title xml:lang="en">T</dc:title><nav epub:type="toc"/></opf:package>)"),
      "(opf:package\n"
      "Axmlns:opf http://www.idpf.org/2007/opf\n"
      "Axmlns:dc http://purl.org/dc/elements/1.1/\n"
      "(dc:title\n"
      "Axml:lang en\n"
      "-T\n"
      ")dc:title\n"
      "(nav\n"
      "Aepub:type toc\n"
      ")nav\n"
      ")opf:package\n");
  EXPECT_EQ(f.status, XmlStatus::kOk);

  EXPECT_EQ(bn::epub::XmlLocalName("dc:title"), "title");
  EXPECT_EQ(bn::epub::XmlLocalName("title"), "title");
  EXPECT_EQ(bn::epub::XmlLocalName("a:b:c"), "c");
  EXPECT_EQ(bn::epub::XmlLocalName("odd:"), "");
  EXPECT_EQ(bn::epub::XmlLocalName(""), "");
}

TEST(XmlAttributes, LooksUpAttributesByNumberAndByName) {
  const std::array<const char*, 7> pairs = {"id", "c1", "href", "a b.xhtml", "empty", "", nullptr};
  const XmlAttributes attributes(pairs.data());
  ASSERT_EQ(attributes.Count(), 3u);
  EXPECT_EQ(attributes.Name(0), "id");
  EXPECT_EQ(attributes.Value(0), "c1");
  EXPECT_EQ(attributes.Name(2), "empty");
  EXPECT_EQ(attributes.Value(2), "");
  EXPECT_EQ(attributes.Name(3), "") << "a name past the end is empty";
  EXPECT_EQ(attributes.Value(3), "");

  std::string_view value = "untouched";
  EXPECT_TRUE(attributes.Find("href", value));
  EXPECT_EQ(value, "a b.xhtml");
  EXPECT_TRUE(attributes.Find("empty", value));
  EXPECT_EQ(value, "");
  value = "untouched";
  EXPECT_FALSE(attributes.Find("HREF", value)) << "Find() matches names exactly";
  EXPECT_FALSE(attributes.Find("hre", value));
  EXPECT_FALSE(attributes.Find("", value));
  EXPECT_EQ(value, "untouched");

  const XmlAttributes none(nullptr);
  EXPECT_EQ(none.Count(), 0u);
  EXPECT_FALSE(none.Find("id", value));
  const std::array<const char*, 1> empty = {nullptr};
  EXPECT_EQ(XmlAttributes(empty.data()).Count(), 0u);
}

TEST(XmlParser, NormalizesAttributeValuesAsXmlSpecifies) {
  XmlFixture f;
  // A line end or a tab inside a value becomes a space, a reference becomes
  // what it stands for, and either kind of quote works.
  EXPECT_EQ(f.Parse("<a one=\"x\ny\tz\" two='say \"hi\"' three=\"Q&amp;A &#169; &#x2014;\" four=\"\"/>"),
            "(a\n"
            "Aone x y z\n"
            "Atwo say \"hi\"\n"
            "Athree Q&A \xC2\xA9 \xE2\x80\x94\n"
            "Afour \n"
            ")a\n");
  EXPECT_EQ(f.status, XmlStatus::kOk);
}

TEST(XmlParser, ExpandsTheBuiltInEntitiesAndCharacterReferencesInText) {
  XmlFixture f;
  EXPECT_EQ(f.Parse("<p>&lt;b&gt; &amp; &quot;q&quot; &apos;a&apos; &#160;|&#xA0;|&#8212;|&#x1F600;</p>"),
            "(p\n"
            "-<b> & \"q\" 'a' \xC2\xA0|\xC2\xA0|\xE2\x80\x94|\xF0\x9F\x98\x80\n"
            ")p\n");
  EXPECT_EQ(f.status, XmlStatus::kOk);
}

TEST(XmlParser, ReportsAnEntityItDoesNotExpandWhenTheDocumentNamesADtd) {
  XmlFixture f;
  // The way XHTML in an EPUB 2 book begins.
  const std::string doctype = R"(<!DOCTYPE html PUBLIC "-//W3C//DTD XHTML 1.1//EN" )"
                              R"("http://www.w3.org/TR/xhtml11/DTD/xhtml11.dtd">)";
  EXPECT_EQ(f.Parse(doctype + "<html><p>one&nbsp;two&mdash;three &amp; four</p></html>"),
            "(html\n"
            "(p\n"
            "-one\n"
            "&nbsp\n"
            "-two\n"
            "&mdash\n"
            "-three & four\n"
            ")p\n"
            ")html\n");
  EXPECT_EQ(f.status, XmlStatus::kOk);

  // A SYSTEM identifier alone also names a DTD.
  EXPECT_EQ(f.Parse(R"(<!DOCTYPE html SYSTEM "about:legacy-compat"><p>&nbsp;</p>)"), "(p\n&nbsp\n)p\n");
  EXPECT_EQ(f.status, XmlStatus::kOk);
}

TEST(XmlParser, StopsAtAnUndefinedEntityWhenTheDocumentNamesNoDtd) {
  XmlFixture f;
  for (const char* start : {"", "<!DOCTYPE html>", "<?xml version=\"1.0\"?>\n"}) {
    const std::string events = f.Parse(std::string(start) + "<html><p>one&nbsp;two</p></html>");
    EXPECT_EQ(f.status, XmlStatus::kNotWellFormed) << start;
    EXPECT_EQ(f.parser.ErrorCode(), kUndefinedEntity) << start;
    EXPECT_FALSE(f.parser.Finished());
    // The parser still reported what came before it.
    EXPECT_EQ(events, "(html\n(p\n-one\n") << start;
  }
}

TEST(XmlParser, DoesNotExpandEntitiesADocumentDeclaresForItself) {
  XmlFixture f;
  // The reference comes out as text, as it was written, whether or not
  // the document names a DTD as well.
  EXPECT_EQ(f.Parse(R"(<!DOCTYPE a [<!ENTITY me "a long piece of text">]><a>it is &me;.</a>)"),
            "(a\n-it is &me;.\n)a\n");
  EXPECT_EQ(f.status, XmlStatus::kOk);
  EXPECT_EQ(f.Parse(R"(<!DOCTYPE a PUBLIC "x" "y" [<!ENTITY me "text">]><a>&me;&nbsp;</a>)"), "(a\n-&me;\n&nbsp\n)a\n");
  EXPECT_EQ(f.status, XmlStatus::kOk);

  // The well-known way to make a small document enormous has no effect: the
  // parser expands nothing, so nothing grows.
  const std::string events = f.Parse(R"(<!DOCTYPE a [<!ENTITY a "aaaaaaaaaa">)"
                                     R"(<!ENTITY b "&a;&a;&a;&a;&a;&a;&a;&a;&a;&a;">)"
                                     R"(<!ENTITY c "&b;&b;&b;&b;&b;&b;&b;&b;&b;&b;">]><a>&c;&c;&c;</a>)");
  EXPECT_EQ(events, "(a\n-&c;&c;&c;\n)a\n");
  EXPECT_EQ(f.status, XmlStatus::kOk);
}

TEST(XmlParser, IgnoresTheParameterEntitiesOfADtd) {
  XmlFixture f;
  // Parameter entities, declared and used inside the document's own DTD.
  EXPECT_EQ(f.Parse(R"(<!DOCTYPE a PUBLIC "p" "s" [<!ENTITY % pe "<!ENTITY x 'y'>"> %pe; %other; ]><a>t</a>)"),
            "(a\n-t\n)a\n");
  EXPECT_EQ(f.status, XmlStatus::kOk);
}

TEST(XmlParser, LeavesOutCommentsInstructionsAndDeclarations) {
  XmlFixture f;
  EXPECT_EQ(f.Parse("<?xml version=\"1.0\"?><!-- before --><?style x?><!DOCTYPE a><a><!-- in -->x<?pi y?>y"
                    "<![CDATA[<raw> & ]]]>z</a><!-- after -->"),
            "(a\n-xy<raw> & ]z\n)a\n");
  EXPECT_EQ(f.status, XmlStatus::kOk);
}

TEST(XmlParser, DecodesTheEncodingsItSupportsToUtf8) {
  XmlFixture f;
  const std::string expected = "(a\nAt caf\xC3\xA9\n-na\xC3\xAFve \xE2\x80\x94 \xE6\x96\x87\n)a\n";
  // UTF-8, with and without the byte order mark that some editors write at
  // the start.
  const std::string utf8 = "<a t=\"caf\xC3\xA9\">na\xC3\xAFve \xE2\x80\x94 \xE6\x96\x87</a>";
  EXPECT_EQ(f.Parse(utf8), expected);
  EXPECT_EQ(f.Parse("\xEF\xBB\xBF" + utf8), expected);
  EXPECT_EQ(f.status, XmlStatus::kOk);

  // UTF-16 in either byte order, recognized by its byte order mark.
  const std::u16string wide = u"<a t=\"café\">naïve — 文</a>";
  std::string little = "\xFF\xFE";
  std::string big = "\xFE\xFF";
  for (const char16_t unit : wide) {
    little += static_cast<char>(unit & 0xFFU);
    little += static_cast<char>(unit >> 8U);
    big += static_cast<char>(unit >> 8U);
    big += static_cast<char>(unit & 0xFFU);
  }
  EXPECT_EQ(f.Parse(little), expected);
  EXPECT_EQ(f.status, XmlStatus::kOk);
  EXPECT_EQ(f.Parse(big, 3), expected);
  EXPECT_EQ(f.status, XmlStatus::kOk);

  // ISO-8859-1, named by its declaration.
  EXPECT_EQ(f.Parse("<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><a t=\"caf\xE9\">na\xEFve</a>"),
            "(a\nAt caf\xC3\xA9\n-na\xC3\xAFve\n)a\n");
  EXPECT_EQ(f.status, XmlStatus::kOk);
}

TEST(XmlParser, RejectsAnUnsupportedEncoding) {
  XmlFixture f;
  EXPECT_EQ(f.Parse("<?xml version=\"1.0\" encoding=\"windows-1252\"?><a>caf\xE9</a>"), "");
  EXPECT_EQ(f.status, XmlStatus::kUnsupportedEncoding);
  EXPECT_EQ(f.parser.ErrorCode(), kUnknownEncoding);
  EXPECT_FALSE(f.parser.Finished());
}

TEST(XmlParser, ReportsTheErrorAndWhereItIsInADocumentThatIsNotXml) {
  struct Case {
    const char* document;
    int code;
    std::uint32_t line;
    const char* eventsBefore;
  };
  const std::array<Case, 9> cases = {{
      {"<a>\n<b>text</c>\n</a>", kTagMismatch, 2, "(a\n-\\n\n(b\n-text\n"},
      {"<a><b></b>", kNoElements, 1, "(a\n(b\n)b\n"},
      {"", kNoElements, 1, ""},
      {"   \n  ", kNoElements, 2, ""},
      {"just some words", kSyntax, 1, ""},
      {"<a/>\n\n<b/>", kJunkAfterDocument, 3, "(a\n)a\n"},
      {"<a x=\"1\" x=\"2\"/>", kDuplicateAttribute, 1, ""},
      {"<a>one\n<b two", kUnclosedToken, 2, "(a\n-one\\n\n"},
      {"<a>bad \xC3\x28 bytes</a>", kInvalidToken, 1, "(a\n-bad \n"},
  }};
  XmlFixture f;
  for (const Case& test : cases) {
    const std::string events = f.Parse(test.document);
    EXPECT_EQ(f.status, XmlStatus::kNotWellFormed) << test.document;
    EXPECT_EQ(f.parser.ErrorCode(), test.code) << test.document;
    EXPECT_EQ(f.parser.Line(), test.line) << test.document;
    EXPECT_EQ(events, test.eventsBefore) << test.document;
    EXPECT_FALSE(f.parser.Finished());
  }
  // The parser reports an error's position in bytes too: here, at the name
  // that does not match.
  f.Parse("<a>12345</b>");
  EXPECT_EQ(f.parser.ByteOffset(), 10u);
}

TEST(XmlParser, ReportsTheSameEventsHoweverTheDocumentIsSplit) {
  const std::string doctype = R"(<!DOCTYPE html PUBLIC "-//W3C//DTD XHTML 1.1//EN" "xhtml11.dtd">)";
  const std::string document =
      "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n" + doctype +
      "\n<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>\xE6\x96\x87 &amp; \xC3\xA9</title></head>\n"
      "<body class=\"main text\" id='b'><!-- a comment -->"
      "<p>na\xC3\xAFve&nbsp;\xE2\x80\x94 <i>caf\xC3\xA9</i> &#x1F600; <![CDATA[a < b]]></p>"
      "<img src=\"images/cover%20one.jpg\" alt=\"\"/><?pi here?></body></html>\n";
  XmlFixture f;
  const std::string whole = f.Parse(document, document.size());
  ASSERT_EQ(f.status, XmlStatus::kOk);
  ASSERT_NE(whole.find("&nbsp\n"), std::string::npos);
  for (std::size_t pieceBytes = 1; pieceBytes <= 70; ++pieceBytes) {
    EXPECT_EQ(f.Parse(document, pieceBytes), whole) << pieceBytes;
    EXPECT_EQ(f.status, XmlStatus::kOk) << pieceBytes;
  }
}

// Returns whether `text` holds only whole UTF-8 characters.
bool IsWholeUtf8(std::string_view text) {
  std::size_t i = 0;
  while (i < text.size()) {
    const auto lead = static_cast<unsigned char>(text[i]);
    const std::size_t length = lead < 0x80            ? 1
                               : (lead >> 5U) == 0x6  ? 2
                               : (lead >> 4U) == 0xE  ? 3
                               : (lead >> 3U) == 0x1E ? 4
                                                      : 0;
    if (length == 0 || i + length > text.size()) {
      return false;
    }
    for (std::size_t k = 1; k < length; ++k) {
      if ((static_cast<unsigned char>(text[i + k]) >> 6U) != 0x2) {
        return false;
      }
    }
    i += length;
  }
  return true;
}

TEST(XmlParser, NeverCutsTextInsideACharacter) {
  std::string text;
  for (int i = 0; i < 400; ++i) {
    text += "a\xC3\xA9\xE2\x80\x94\xF0\x9F\x98\x80";  // One, two, three and four bytes long.
  }
  XmlFixture f;
  for (const std::size_t pieceBytes : {1u, 2u, 3u, 5u, 7u, 1024u}) {
    EXPECT_EQ(f.Parse("<p>" + text + "</p>", pieceBytes), "(p\n-" + text + "\n)p\n");
    ASSERT_EQ(f.status, XmlStatus::kOk);
    ASSERT_GT(f.recorder.pieces.size(), 1u) << pieceBytes;
    for (const std::string& piece : f.recorder.pieces) {
      ASSERT_TRUE(IsWholeUtf8(piece)) << pieceBytes;
    }
  }
}

TEST(XmlParser, ReadsADocumentAPieceAtATime) {
  // About 100 KB of a chapter.
  std::string document = "<html><body>";
  for (int i = 0; i < 2'000; ++i) {
    document += "<p class=\"x\">paragraph " + std::to_string(i) + " of the chapter, with words in it</p>\n";
  }
  document += "</body></html>";
  XmlFixture f;
  PieceSource source(document, 100'000);
  Recorder recorder;
  ASSERT_EQ(f.parser.Begin(source, recorder), XmlStatus::kOk);
  EXPECT_EQ(source.Calls(), 0) << "the parser reads nothing until the first step";
  EXPECT_EQ(f.parser.Status(), XmlStatus::kOk);
  EXPECT_FALSE(f.parser.Finished());

  int steps = 0;
  std::uint32_t lastLine = 1;
  while (f.parser.Step()) {
    ++steps;
    EXPECT_EQ(source.Calls(), steps) << "one read of the source per step";
    EXPECT_EQ(f.parser.Status(), XmlStatus::kOk);
    EXPECT_FALSE(f.parser.Finished());
    EXPECT_GE(f.parser.Line(), lastLine);
    lastLine = f.parser.Line();
  }
  EXPECT_EQ(f.parser.Status(), XmlStatus::kOk);
  EXPECT_TRUE(f.parser.Finished());
  EXPECT_EQ(source.LargestAsked(), XmlParser::kChunkBytes);
  EXPECT_EQ(static_cast<std::size_t>(steps), (document.size() + XmlParser::kChunkBytes - 1) / XmlParser::kChunkBytes);
  EXPECT_EQ(f.parser.Line(), 2'001u);
  EXPECT_EQ(f.parser.ByteOffset(), document.size());
  const std::string events = recorder.Events();
  EXPECT_EQ(std::count(events.begin(), events.end(), '('), 2'002);
  EXPECT_NE(events.find("-paragraph 1999 of the chapter, with words in it\n"), std::string::npos);

  // Once parsing is over, a step does nothing.
  EXPECT_FALSE(f.parser.Step());
  EXPECT_EQ(source.Calls(), steps + 1);
  // A long document takes no more memory than a short one of the same shape.
  EXPECT_LT(f.parser.Memory().HighWater(), 12'288u);
}

TEST(XmlParser, ReportsNoMoreInAStepThanItsPieceAndWhatThatPieceCompletes) {
  // A declaration far longer than a piece, which expat has to hold whole
  // until it ends, followed by elements packed as closely as they can be.
  std::string document = "<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML 1.1//EN' '";
  document.append(5'000, 'x');
  document += "'><html><body>";
  for (int i = 0; i < 3'000; ++i) {
    document += "<a/>";
  }
  document += "</body></html>";
  XmlFixture f(65'536);
  PieceSource source(document, XmlParser::kChunkBytes);
  Recorder recorder;
  ASSERT_EQ(f.parser.Begin(source, recorder), XmlStatus::kOk);
  std::size_t most = 0;
  std::size_t told = 0;
  bool more = true;
  while (more) {
    more = f.parser.Step();
    const auto begun = static_cast<std::size_t>(std::count(recorder.events.begin(), recorder.events.end(), '('));
    most = std::max(most, begun - told);
    told = begun;
  }
  EXPECT_EQ(f.parser.Status(), XmlStatus::kOk);
  EXPECT_EQ(told, 3'002U);
  // A piece's worth of elements, at four bytes each, and not the elements of
  // the pieces that arrived while the declaration was unfinished.
  EXPECT_LE(most, XmlParser::kChunkBytes / 3 + 1);
  EXPECT_LE(most, XmlParser::kChunkBytes / 4 + 2);
}

// Forwards every call to a recorder, and counts the tags. Given a parser, it
// notes the parser's position at each call, and asks for a pause after each tag
// if `pauses` is true.
class TagCounter final : public bn::epub::XmlHandler {
 public:
  void OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept override {
    ++tags;
    recorder.OnStartElement(name, attributes);
    Called(true);
  }
  void OnEndElement(std::string_view name) noexcept override {
    ++tags;
    recorder.OnEndElement(name);
    Called(true);
  }
  void OnText(std::string_view piece) noexcept override {
    recorder.OnText(piece);
    Called(false);
  }
  void OnEntity(std::string_view name) noexcept override {
    recorder.OnEntity(name);
    Called(false);
  }

  Recorder recorder;
  std::size_t tags = 0;
  XmlParser* parser = nullptr;
  bool pauses = false;
  std::vector<std::uint32_t> offsets;

 private:
  void Called(bool tag) {
    if (parser == nullptr) {
      return;
    }
    offsets.push_back(parser->ByteOffset());
    if (tag && pauses) {
      parser->PauseAfterTag();
    }
  }
};

// The calls that a document produced, step by step.
struct Stepped {
  std::string events;
  std::vector<std::string> pieces;     // Each piece of text, as the handler received it.
  std::vector<std::size_t> tags;       // Tags reported in each step.
  std::vector<int> reads;              // Source reads in each step.
  std::vector<std::uint32_t> offsets;  // The parser's position at each call.
  XmlStatus status = XmlStatus::kNotStarted;
  int errorCode = 0;
  std::uint32_t line = 0;
  std::uint32_t byteOffset = 0;
};

// Parses `document` step by step, with the source returning `pieceBytes`
// at a time and each step limited to `tagsPerStep` tags. The parser reports it
// in batches if `batch` is enough memory for that, and the handler asks for a
// pause after each tag if `pauses` is true.
Stepped StepThrough(XmlParser& parser, std::string_view document, std::size_t pieceBytes, std::size_t tagsPerStep,
                    Recorder recorder = Recorder(), XmlRepairs repairs = XmlRepairs::kNone,
                    std::span<std::uint8_t> batch = {}, bool pauses = false) {
  Stepped out;
  PieceSource source(document, pieceBytes);
  TagCounter counter;
  counter.recorder = std::move(recorder);
  counter.parser = &parser;
  counter.pauses = pauses;
  if (parser.Begin(source, counter, tagsPerStep, repairs, batch) != XmlStatus::kOk) {
    ADD_FAILURE() << "Begin() failed";
    return out;
  }
  for (bool more = true; more;) {
    const std::size_t tags = counter.tags;
    const int reads = source.Calls();
    more = parser.Step();
    out.tags.push_back(counter.tags - tags);
    out.reads.push_back(source.Calls() - reads);
  }
  out.events = counter.recorder.Events();
  out.pieces = counter.recorder.pieces;
  out.offsets = counter.offsets;
  out.status = parser.Status();
  out.errorCode = parser.ErrorCode();
  out.line = parser.Line();
  out.byteOffset = parser.ByteOffset();
  return out;
}

TEST(XmlParser, ReportsNoMoreTagsInAStepThanItsLimitAndResumesWhereItPaused) {
  std::string document = "<?xml version=\"1.0\"?>\n<html><body>";
  for (int i = 0; i < 200; ++i) {
    document += "<p class=\"c\">a <i>b</i> c&amp;</p><hr/>\n";
  }
  document += "</body></html>";
  XmlFixture f;
  const Stepped whole = StepThrough(f.parser, document, XmlParser::kChunkBytes, XmlParser::kAllTags);
  ASSERT_EQ(whole.status, XmlStatus::kOk);
  const int reads = std::accumulate(whole.reads.begin(), whole.reads.end(), 0);
  EXPECT_EQ(static_cast<std::size_t>(reads),
            ((document.size() + XmlParser::kChunkBytes - 1) / XmlParser::kChunkBytes) + 1);

  for (const std::size_t most : {std::size_t{1}, std::size_t{2}, std::size_t{5}, std::size_t{16}}) {
    const Stepped stepped = StepThrough(f.parser, document, XmlParser::kChunkBytes, most);
    EXPECT_EQ(stepped.status, XmlStatus::kOk) << most;
    EXPECT_TRUE(f.parser.Finished()) << most;
    EXPECT_EQ(f.parser.ByteOffset(), document.size()) << most;
    // The same calls, with the same text in each, from the same reads.
    EXPECT_EQ(stepped.events, whole.events) << most;
    EXPECT_EQ(stepped.pieces, whole.pieces) << most;
    EXPECT_EQ(std::accumulate(stepped.reads.begin(), stepped.reads.end(), 0), reads) << most;
    EXPECT_GE(stepped.tags.size(), 1'202 / (most + 1)) << most;
    for (std::size_t step = 0; step < stepped.tags.size(); ++step) {
      EXPECT_LE(stepped.tags[step], most + 1) << most << " step " << step;
      EXPECT_LE(stepped.reads[step], 1) << most << " step " << step;
      // A step resumes without reading when the previous step reached the
      // limit, and otherwise reads a piece.
      if (step > 0) {
        EXPECT_EQ(stepped.reads[step] == 0, stepped.tags[step - 1] >= most) << most << " step " << step;
      }
    }
  }
}

TEST(XmlParser, ReportsTheEndOfAnEmptyElementTagWithItsStart) {
  // With a limit of 2, the first step reaches it at the start of b, and the
  // second at the end of c.
  const std::string_view document = "<a><b/><c/><d/></a>";
  XmlFixture f;
  const Stepped two = StepThrough(f.parser, document, XmlParser::kChunkBytes, 2);
  EXPECT_EQ(two.status, XmlStatus::kOk);
  EXPECT_EQ(two.events, "(a\n(b\n)b\n(c\n)c\n(d\n)d\n)a\n");
  EXPECT_EQ(two.tags, (std::vector<std::size_t>{3, 2, 2, 1, 0}));
  EXPECT_EQ(two.reads, (std::vector<int>{1, 0, 0, 0, 1}));

  // With a limit of 1, a step pauses at the end of a, with nothing after it
  // in the piece. The next step resumes with nothing left to parse, and the
  // step after that reads the end of the document.
  const Stepped one = StepThrough(f.parser, document, XmlParser::kChunkBytes, 1);
  EXPECT_EQ(one.status, XmlStatus::kOk);
  EXPECT_EQ(one.events, two.events);
  EXPECT_EQ(one.tags, (std::vector<std::size_t>{1, 2, 2, 2, 1, 0, 0}));
  EXPECT_EQ(one.reads, (std::vector<int>{1, 0, 0, 0, 0, 0, 1}));
}

// Asks the parser for a pause after each tag of the elements with these names,
// at their starts, their ends or both.
class Pauser final : public bn::epub::XmlHandler {
 public:
  Pauser(XmlParser& parser, std::string_view atStarts, std::string_view atEnds)
      : parser_(parser), atStarts_(atStarts), atEnds_(atEnds) {}
  void OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept override {
    counter.OnStartElement(name, attributes);
    if (atStarts_.find(name) != std::string_view::npos) {
      parser_.PauseAfterTag();
    }
  }
  void OnEndElement(std::string_view name) noexcept override {
    counter.OnEndElement(name);
    if (atEnds_.find(name) != std::string_view::npos) {
      parser_.PauseAfterTag();
    }
  }
  void OnText(std::string_view piece) noexcept override { counter.OnText(piece); }
  void OnEntity(std::string_view name) noexcept override { counter.OnEntity(name); }

  TagCounter counter;

 private:
  XmlParser& parser_;
  std::string_view atStarts_;
  std::string_view atEnds_;
};

TEST(XmlParser, EndsAStepAfterATagWhereItsHandlerAsksForAPause) {
  const std::string_view document = "<a>one<b>two</b><c/><d>three</d>four</a>";
  XmlFixture f;
  const Stepped whole = StepThrough(f.parser, document, XmlParser::kChunkBytes, XmlParser::kAllTags);
  ASSERT_EQ(whole.status, XmlStatus::kOk);
  struct Case {
    std::string_view atStarts;
    std::string_view atEnds;
    std::size_t limit;
    std::vector<std::size_t> tags;  // In each step; the last reads the document's end.
  };
  const std::array<Case, 7> cases = {{
      {.atStarts = "", .atEnds = "", .limit = XmlParser::kAllTags, .tags = {8, 0}},
      {.atStarts = "b", .atEnds = "", .limit = XmlParser::kAllTags, .tags = {2, 6, 0}},
      {.atStarts = "", .atEnds = "b", .limit = XmlParser::kAllTags, .tags = {3, 5, 0}},
      // The parser reports the end of an empty element with its start, and
      // pauses once, however often the handler asks.
      {.atStarts = "c", .atEnds = "", .limit = XmlParser::kAllTags, .tags = {5, 3, 0}},
      {.atStarts = "c", .atEnds = "c", .limit = XmlParser::kAllTags, .tags = {5, 3, 0}},
      // The count of tags begins again with each step, whatever ended the last.
      {.atStarts = "b", .atEnds = "", .limit = 3, .tags = {2, 3, 3, 0, 0}},
      // At the limit itself.
      {.atStarts = "abd", .atEnds = "abd", .limit = 1, .tags = {1, 1, 1, 2, 1, 1, 1, 0, 0}},
  }};
  for (const Case& it : cases) {
    PieceSource source(document, XmlParser::kChunkBytes);
    Pauser pauser(f.parser, it.atStarts, it.atEnds);
    ASSERT_EQ(f.parser.Begin(source, pauser, it.limit), XmlStatus::kOk);
    std::vector<std::size_t> tags;
    for (bool more = true; more;) {
      f.parser.PauseAfterTag();  // Between steps, this does nothing.
      const std::size_t before = pauser.counter.tags;
      more = f.parser.Step();
      tags.push_back(pauser.counter.tags - before);
    }
    EXPECT_EQ(tags, it.tags) << it.atStarts << "/" << it.atEnds << "/" << it.limit;
    EXPECT_EQ(f.parser.Status(), XmlStatus::kOk);
    EXPECT_TRUE(f.parser.Finished());
    EXPECT_EQ(f.parser.ByteOffset(), document.size());
    EXPECT_EQ(pauser.counter.recorder.Events(), whole.events);
    EXPECT_EQ(pauser.counter.recorder.pieces, whole.pieces);
  }
}

TEST(XmlParser, ReportsTheSameErrorForADocumentThatIsNotXmlAtAnyTagLimit) {
  std::string document = "<a>";
  for (int i = 0; i < 300; ++i) {
    document += "<b>x</b>\n";
  }
  document += "<c></a>";
  XmlFixture f;
  const Stepped whole = StepThrough(f.parser, document, XmlParser::kChunkBytes, XmlParser::kAllTags);
  ASSERT_EQ(whole.status, XmlStatus::kNotWellFormed);
  EXPECT_EQ(whole.errorCode, kTagMismatch);
  const Stepped one = StepThrough(f.parser, document, XmlParser::kChunkBytes, 1);
  EXPECT_EQ(one.status, whole.status);
  EXPECT_EQ(one.errorCode, whole.errorCode);
  EXPECT_EQ(one.line, whole.line);
  EXPECT_EQ(one.byteOffset, whole.byteOffset);
  EXPECT_EQ(one.events, whole.events);
}

TEST(XmlParser, CanBeStoppedOrRestartedWhilePausedPartwayThroughAPiece) {
  const std::string_view document = "<a><b/><c/><d/></a>";
  XmlFixture f;

  // Stopped between steps.
  PieceSource source(document, XmlParser::kChunkBytes);
  Recorder recorder;
  ASSERT_EQ(f.parser.Begin(source, recorder, 1), XmlStatus::kOk);
  ASSERT_TRUE(f.parser.Step());
  EXPECT_EQ(recorder.Events(), "(a\n");
  f.parser.Stop();
  EXPECT_EQ(f.parser.Status(), XmlStatus::kStopped);
  EXPECT_FALSE(f.parser.Step());
  EXPECT_EQ(recorder.Events(), "(a\n");
  EXPECT_EQ(source.Calls(), 1);

  // Stopped from inside a handler during a resumed step: the handler
  // receives nothing more, not even the end of the element where it
  // stopped the parser.
  Recorder stopper;
  stopper.parser = &f.parser;
  stopper.stopAt = "c";
  const Stepped stopped = StepThrough(f.parser, document, XmlParser::kChunkBytes, 1, stopper);
  EXPECT_EQ(stopped.status, XmlStatus::kStopped);
  EXPECT_EQ(stopped.events, "(a\n(b\n)b\n(c\n");
  EXPECT_EQ(stopped.tags, (std::vector<std::size_t>{1, 2, 1}));

  // Restarted partway through a document: the parser reads the new
  // document correctly, with no limit.
  PieceSource again(document, XmlParser::kChunkBytes);
  Recorder before;
  ASSERT_EQ(f.parser.Begin(again, before, 1), XmlStatus::kOk);
  ASSERT_TRUE(f.parser.Step());
  ASSERT_TRUE(f.parser.Step());
  EXPECT_EQ(f.Parse("<x><y/>after</x>"), "(x\n(y\n)y\n-after\n)x\n");
  EXPECT_EQ(f.status, XmlStatus::kOk);
  EXPECT_TRUE(f.parser.Memory().IsConsistent());
}

// ---- Batches ----

TEST(XmlParser, SplitBatchResumesAfterEveryEventWithAnExpiredDeadline) {
  XmlFixture f;
  TagCounter counter;
  counter.parser = &f.parser;
  PieceSource source("<a>one<b/>two</a>", 4096);
  std::array<std::uint8_t, 4096> batch{};
  bn::test::SteppingClock clock;
  const bn::core::Deadline deadline{clock, 0};
  ASSERT_EQ(f.parser.Begin(source, counter, 16, XmlRepairs::kNone, batch), XmlStatus::kOk);
  ASSERT_TRUE(f.parser.Step(true, &deadline));
  EXPECT_TRUE(counter.offsets.empty());
  for (std::size_t event = 1; event <= 6; ++event) {
    const bool more = f.parser.Step(true, &deadline);
    ASSERT_EQ(counter.offsets.size(), event);
    if (event < 6) {
      ASSERT_TRUE(more);
    }
  }
  EXPECT_FALSE(f.parser.Step(true, &deadline));
  EXPECT_TRUE(f.parser.Finished());
  EXPECT_EQ(counter.recorder.Events(), f.Parse("<a>one<b/>two</a>"));
}

// Documents whose events fill a batch in different ways, each with a name for
// the messages of a test that fails.
struct Batched {
  std::string_view name;
  std::string document;
};
std::vector<Batched> BatchedDocuments() {
  const auto repeated = [](std::string_view piece, std::size_t times) {
    std::string out;
    for (std::size_t i = 0; i < times; ++i) {
      out += piece;
    }
    return out;
  };
  constexpr std::string_view kNamesADtd = R"(<!DOCTYPE html PUBLIC "x" "y">)";
  constexpr std::string_view kLatin = R"(<?xml version="1.0" encoding="ISO-8859-1"?>)";
  // A tag of attributes with values as short as they can be.
  std::string attributes = "<p";
  for (int i = 0; i < 150; ++i) {
    attributes += " a" + std::to_string(i) + "=''";
  }
  attributes += '>';
  std::string wide = "\xFF\xFE";
  for (const char ch : "<a>" + repeated("<b c='~~~'>~~~~~~~~</b>", 200) + "</a>") {
    // Each of these is a character of three bytes in UTF-8.
    wide += ch == '~' ? std::string("\x2D\x4E") : std::string{ch, '\0'};
  }
  return {
      {.name = "prose",
       .document = std::string(kNamesADtd) + "<html><body>" +
                   repeated("<p class=\"c\" id='i'>Some <i>text</i> &nbsp; &amp; more,\n<!-- of -->"
                            "which <br/>there is<![CDATA[ <enough> ]]>here.</p>\n",
                            150) +
                   "</body></html>"},
      {.name = "entities", .document = std::string(kNamesADtd) + "<a>" + repeated("&a;", 3000) + "</a>"},
      {.name = "line ends", .document = "<a>" + repeated("\n", 5000) + "</a>"},
      {.name = "tags", .document = "<a>" + repeated("<b/>", 2000) + "</a>"},
      {.name = "attributes", .document = "<a>" + repeated(attributes + "</p>", 20) + "</a>"},
      {.name = "Latin-1 text", .document = std::string(kLatin) + "<a>" + repeated("\xE9", 9000) + "</a>"},
      {.name = "Latin-1 names",
       .document = std::string(kLatin) + "<a>" + repeated("<" + repeated("\xE9", 900) + "/>", 12) + "</a>"},
      {.name = "Latin-1 values",
       .document = std::string(kLatin) + "<a>" + repeated("<b c='" + repeated("\xE9", 300) + "'/>", 40) + "</a>"},
      {.name = "a tag longer than the batch",
       .document = std::string(kLatin) + "<a>" +
                   repeated("<b/><b c='" + repeated("\xE9", 950) + "' d='" + repeated("\xE9", 950) + "' e='" +
                                repeated("\xE9", 900) + "'>x</b>",
                            4) +
                   "</a>"},
      {.name = "short tags before a long one",
       .document = std::string(kLatin) + "<a>" +
                   repeated(repeated("<b/>", 70) + "<b c='" + repeated("\xE9", 700) + "'/>", 40) + "</a>"},
      {.name = "UTF-16", .document = wide},
      {.name = "an entity of its own",
       .document = "<!DOCTYPE a [<!ENTITY me 'text'>]><a>" + repeated("<b c='&me;'>&me;</b>", 200) + "</a>"},
      {.name = "a declared attribute",
       .document = "<!DOCTYPE a [<!ATTLIST b c CDATA '" + repeated("long ", 400) + "'>]><a>" +
                   repeated("<b/><b>x</b>", 100) + "</a>"},
      {.name = "not XML", .document = "<a>" + repeated("<b>x</b>\n", 300) + "<c></a>"},
      {.name = "cut short", .document = "<a>" + repeated("<b>x</b>\n", 300) + "<c"},
  };
}

TEST(XmlParser, ReportsTheSameCallsInBatchesAsWithoutThem) {
  XmlFixture f;
  std::vector<std::uint8_t> memory(4096);
  for (const Batched& each : BatchedDocuments()) {
    for (const std::size_t limit : {XmlParser::kAllTags, std::size_t{1}, std::size_t{5}, std::size_t{16}}) {
      const Stepped plain = StepThrough(f.parser, each.document, XmlParser::kChunkBytes, limit);
      for (const std::size_t bytes : {std::size_t{4096}, XmlParser::kLeastBatchBytes}) {
        const std::string where =
            std::string(each.name) + ", " + std::to_string(limit) + " tags, " + std::to_string(bytes) + " bytes";
        const Stepped batched = StepThrough(f.parser, each.document, XmlParser::kChunkBytes, limit, Recorder(),
                                            XmlRepairs::kNone, std::span<std::uint8_t>(memory).first(bytes));
        EXPECT_EQ(batched.events, plain.events) << where;
        EXPECT_EQ(batched.pieces, plain.pieces) << where;
        EXPECT_EQ(batched.offsets, plain.offsets) << where;
        EXPECT_EQ(batched.status, plain.status) << where;
        EXPECT_EQ(batched.errorCode, plain.errorCode) << where;
        EXPECT_EQ(batched.line, plain.line) << where;
        EXPECT_EQ(batched.byteOffset, plain.byteOffset) << where;
        EXPECT_EQ(std::accumulate(batched.reads.begin(), batched.reads.end(), 0),
                  std::accumulate(plain.reads.begin(), plain.reads.end(), 0))
            << where;
        EXPECT_LE(*std::ranges::max_element(batched.reads), 1) << where;
        if (limit != XmlParser::kAllTags) {
          EXPECT_LE(*std::ranges::max_element(batched.tags), limit + 1) << where;
        }
      }
    }
  }
}

TEST(XmlParser, EndsAStepInTheMiddleOfABatchAtEachTagWhereItsHandlerAsksForAPause) {
  XmlFixture f;
  std::vector<std::uint8_t> memory(4096);
  for (const Batched& each : BatchedDocuments()) {
    for (const std::size_t limit : {std::size_t{16}, XmlParser::kAllTags}) {
      const Stepped plain = StepThrough(f.parser, each.document, XmlParser::kChunkBytes, limit);
      for (const std::size_t bytes : {std::size_t{4096}, XmlParser::kLeastBatchBytes}) {
        const std::string where =
            std::string(each.name) + ", " + std::to_string(limit) + " tags, " + std::to_string(bytes) + " bytes";
        const Stepped batched = StepThrough(f.parser, each.document, XmlParser::kChunkBytes, limit, Recorder(),
                                            XmlRepairs::kNone, std::span<std::uint8_t>(memory).first(bytes), true);
        EXPECT_EQ(batched.events, plain.events) << where;
        EXPECT_EQ(batched.pieces, plain.pieces) << where;
        EXPECT_EQ(batched.offsets, plain.offsets) << where;
        EXPECT_EQ(batched.status, plain.status) << where;
        EXPECT_EQ(batched.errorCode, plain.errorCode) << where;
        EXPECT_EQ(batched.byteOffset, plain.byteOffset) << where;
        // However the events of a step fill the batch, the handler receives no
        // tag after the one where it asks. The exceptions are tags that no batch
        // holds, which expat reports with the end of an empty element.
        const bool kept = each.name != "a declared attribute" && each.name != "a tag longer than the batch";
        EXPECT_LE(*std::ranges::max_element(batched.tags), kept ? 1U : 2U) << where;
      }
    }
  }
}

TEST(XmlParser, ReadsNothingUntilTheHandlerHasReceivedTheWholeBatch) {
  // One piece of a document that is not XML at its end: the steps that report
  // the rest of the batch read nothing, and the error comes after all of it.
  const std::string_view document = "<a>one<b>two</b><c/>three</d>";
  XmlFixture f;
  std::vector<std::uint8_t> memory(4096);
  const Stepped steps =
      StepThrough(f.parser, document, XmlParser::kChunkBytes, 16, Recorder(), XmlRepairs::kNone, memory, true);
  EXPECT_EQ(steps.events, "(a\n-one\n(b\n-two\n)b\n(c\n)c\n-three\n");
  EXPECT_EQ(steps.tags, (std::vector<std::size_t>{1, 1, 1, 1, 1, 0}));
  EXPECT_EQ(steps.reads, (std::vector<int>{1, 0, 0, 0, 0, 0}));
  EXPECT_EQ(steps.status, XmlStatus::kNotWellFormed);
  EXPECT_EQ(steps.errorCode, kTagMismatch);
}

TEST(XmlParser, HasReadTheWholePieceBeforeItReportsABatchUnlessTheDocumentDeclaresAttributes) {
  // Line() is where expat is, so it tells whether the parser reports in batches.
  class Lines final : public bn::epub::XmlHandler {
   public:
    explicit Lines(XmlParser& parser) : parser_(parser) {}
    void OnStartElement(std::string_view /*name*/, const XmlAttributes& /*attributes*/) noexcept override {
      lines.push_back(parser_.Line());
    }
    void OnEndElement(std::string_view /*name*/) noexcept override {}
    void OnText(std::string_view /*piece*/) noexcept override {}
    void OnEntity(std::string_view /*name*/) noexcept override {}
    std::vector<std::uint32_t> lines;

   private:
    XmlParser& parser_;
  };
  XmlFixture f;
  std::vector<std::uint8_t> memory(4096);
  const auto lines = [&](std::string_view document, std::size_t batchBytes) {
    PieceSource source(document, XmlParser::kChunkBytes);
    Lines handler(f.parser);
    EXPECT_EQ(f.parser.Begin(source, handler, 16, XmlRepairs::kNone, std::span<std::uint8_t>(memory).first(batchBytes)),
              XmlStatus::kOk);
    while (f.parser.Step()) {
    }
    EXPECT_TRUE(f.parser.Finished());
    return handler.lines;
  };
  const std::string_view body = "<a>\n<b/>\n<b/>\n</a>";
  const std::vector<std::uint32_t> each = {1, 2, 3};
  const std::vector<std::uint32_t> last = {4, 4, 4};
  EXPECT_EQ(lines(body, 4096), last);
  EXPECT_EQ(lines(body, XmlParser::kLeastBatchBytes), last);
  EXPECT_EQ(lines(body, XmlParser::kLeastBatchBytes - 1), each);
  EXPECT_EQ(lines(body, 0), each);
  // A default for an attribute can be of any length; a declaration without one
  // gives a tag nothing.
  EXPECT_EQ(lines("<!DOCTYPE a [<!ATTLIST b c CDATA 'd'>]>" + std::string(body), 4096), each);
  EXPECT_EQ(lines("<!DOCTYPE a [<!ATTLIST b c CDATA #IMPLIED>]>" + std::string(body), 4096), last);
  // The next document is reported in batches again.
  EXPECT_EQ(lines(body, 4096), last);
}

TEST(XmlParser, CanBeStoppedOrRestartedInTheMiddleOfABatch) {
  const std::string_view document = "<a><b/><c/><d/></a>";
  XmlFixture f;
  std::vector<std::uint8_t> memory(4096);
  Recorder stopper;
  stopper.parser = &f.parser;
  stopper.stopAt = "c";
  const Stepped stopped =
      StepThrough(f.parser, document, XmlParser::kChunkBytes, 16, stopper, XmlRepairs::kNone, memory);
  EXPECT_EQ(stopped.status, XmlStatus::kStopped);
  EXPECT_EQ(stopped.events, "(a\n(b\n)b\n(c\n");

  // Stopped between two steps, with the rest of the batch not yet reported.
  PieceSource source(document, XmlParser::kChunkBytes);
  TagCounter counter;
  counter.parser = &f.parser;
  counter.pauses = true;
  ASSERT_EQ(f.parser.Begin(source, counter, 16, XmlRepairs::kNone, memory), XmlStatus::kOk);
  ASSERT_TRUE(f.parser.Step());
  EXPECT_EQ(counter.recorder.Events(), "(a\n");
  f.parser.Stop();
  EXPECT_EQ(f.parser.Status(), XmlStatus::kStopped);
  EXPECT_FALSE(f.parser.Step());
  EXPECT_EQ(counter.recorder.Events(), "(a\n");

  // Another document begins with nothing of that batch.
  EXPECT_EQ(f.Parse("<x><y/>after</x>"), "(x\n(y\n)y\n-after\n)x\n");
  EXPECT_EQ(f.status, XmlStatus::kOk);
}

TEST(XmlParser, DoesNothingUntilItIsBegun) {
  XmlFixture f;
  EXPECT_EQ(f.parser.Status(), XmlStatus::kNotStarted);
  EXPECT_FALSE(f.parser.Step());
  f.parser.Stop();
  EXPECT_EQ(f.parser.Status(), XmlStatus::kNotStarted);
  EXPECT_FALSE(f.parser.Finished());
  EXPECT_EQ(f.parser.Memory().Used(), 0u);
}

TEST(XmlParser, CanBeStoppedFromInsideAHandlerOrBetweenSteps) {
  XmlFixture f;
  // From inside a handler: the handler that stopped the parser is the last
  // one called.
  f.recorder = Recorder();
  f.recorder.parser = &f.parser;
  f.recorder.stopAt = "spine";
  const std::string_view document = "<package><manifest><item/><item/></manifest><spine><itemref/></spine></package>";
  bn::core::MemoryByteSource source(BytesOf(document));
  EXPECT_EQ(f.parser.Parse(source, f.recorder), XmlStatus::kStopped);
  EXPECT_EQ(f.recorder.Events(), "(package\n(manifest\n(item\n)item\n(item\n)item\n)manifest\n(spine\n");
  EXPECT_FALSE(f.parser.Finished());
  EXPECT_FALSE(f.parser.Step());
  EXPECT_EQ(f.parser.ByteOffset(), document.find("<spine>") + 7) << "just past the tag it stopped at";

  // Between steps.
  std::string longDocument = "<a>";
  for (int i = 0; i < 500; ++i) {
    longDocument += "<b>some text</b>";
  }
  longDocument += "</a>";
  PieceSource pieces(longDocument, 4096);
  Recorder recorder;
  ASSERT_EQ(f.parser.Begin(pieces, recorder), XmlStatus::kOk);
  ASSERT_TRUE(f.parser.Step());
  const std::size_t eventsSoFar = recorder.Events().size();
  f.parser.Stop();
  EXPECT_EQ(f.parser.Status(), XmlStatus::kStopped);
  EXPECT_FALSE(f.parser.Step());
  EXPECT_EQ(pieces.Calls(), 1);
  EXPECT_EQ(recorder.Events().size(), eventsSoFar);

  // And the parser is ready for another document afterwards.
  EXPECT_EQ(f.Parse("<a>after</a>"), "(a\n-after\n)a\n");
  EXPECT_EQ(f.status, XmlStatus::kOk);
}

TEST(XmlParser, ReportsNothingMoreOnceAHandlerStopsItNotEvenTheEndOfAnEmptyElement) {
  XmlFixture f;
  f.recorder = Recorder();
  f.recorder.parser = &f.parser;
  f.recorder.stopAt = "item";
  // An element written as one tag begins and ends at the same place. The
  // parser does not report its end to a handler that stopped the parser at
  // its start.
  bn::core::MemoryByteSource source(BytesOf(R"(<package><item id="a"/><item id="b"/></package>)"));
  EXPECT_EQ(f.parser.Parse(source, f.recorder), XmlStatus::kStopped);
  EXPECT_EQ(f.recorder.Events(), "(package\n(item\nAid a\n");
  EXPECT_FALSE(f.parser.Finished());

  // Nor does it report text that it was assembling when a handler stopped
  // it at an element's end, or anything else that follows.
  struct StopsAtAnEnd final : bn::epub::XmlHandler {
    void OnStartElement(std::string_view name, const XmlAttributes& /*attributes*/) noexcept override {
      events += "(" + std::string(name) + "\n";
    }
    void OnEndElement(std::string_view name) noexcept override {
      events += ")" + std::string(name) + "\n";
      parser->Stop();
    }
    void OnText(std::string_view piece) noexcept override { events += "-" + std::string(piece) + "\n"; }
    void OnEntity(std::string_view name) noexcept override { events += "&" + std::string(name) + "\n"; }
    XmlParser* parser = nullptr;
    std::string events;
  };
  StopsAtAnEnd stopper;
  stopper.parser = &f.parser;
  bn::core::MemoryByteSource second(BytesOf("<a><b/>text<c/></a>"));
  EXPECT_EQ(f.parser.Parse(second, stopper), XmlStatus::kStopped);
  EXPECT_EQ(stopper.events, "(a\n(b\n)b\n");
}

TEST(XmlParser, ReportsThatItWasStoppedRatherThanAnErrorFoundAtTheSamePoint) {
  // A document that ends, unfinished, on a carriage return. The parser
  // holds that last character back until it knows that no line feed
  // follows, which it knows only at the document's end. So the parser
  // reports the character to the handler at the same moment as it finds the
  // document cut short. When a handler stops the parser there, the parser
  // reports that it was stopped, not that the document was also invalid.
  struct StopsAtText final : bn::epub::XmlHandler {
    void OnStartElement(std::string_view /*name*/, const XmlAttributes& /*attributes*/) noexcept override {}
    void OnEndElement(std::string_view /*name*/) noexcept override {}
    void OnText(std::string_view piece) noexcept override {
      text += piece;
      if (piece == stopAt) {
        parser->Stop();
      }
    }
    void OnEntity(std::string_view /*name*/) noexcept override {}
    XmlParser* parser = nullptr;
    std::string stopAt;
    std::string text;
  };
  XmlFixture f;
  StopsAtText stopper;
  stopper.parser = &f.parser;
  stopper.stopAt = "\n";  // How the parser reports a carriage return.
  bn::core::MemoryByteSource source(BytesOf("<a>one\r"));
  EXPECT_EQ(f.parser.Parse(source, stopper), XmlStatus::kStopped);
  EXPECT_EQ(stopper.text, "one\n");
  EXPECT_EQ(f.parser.ErrorCode(), 0);
  EXPECT_FALSE(f.parser.Finished());

  // When the handler does not stop it, the parser reports the same document
  // as what it is: cut short.
  stopper.stopAt = "never";
  stopper.text.clear();
  bn::core::MemoryByteSource again(BytesOf("<a>one\r"));
  EXPECT_EQ(f.parser.Parse(again, stopper), XmlStatus::kNotWellFormed);
  EXPECT_EQ(stopper.text, "one\n");
}

TEST(XmlParser, RejectsCallsFromInsideOneOfItsOwnHandlers) {
  // A handler that tries to start its parser on another document, and to
  // step it, while the parser is in the middle of reporting this one to it.
  struct Meddler final : bn::epub::XmlHandler {
    void OnStartElement(std::string_view name, const XmlAttributes& /*attributes*/) noexcept override {
      events += "(" + std::string(name) + "\n";
      if (name == "b") {
        begun = parser->Begin(*other, *this);
        parsed = parser->Parse(*other, *this);
        stepped = parser->Step();
      }
    }
    void OnEndElement(std::string_view name) noexcept override { events += ")" + std::string(name) + "\n"; }
    void OnText(std::string_view piece) noexcept override { events += "-" + std::string(piece) + "\n"; }
    void OnEntity(std::string_view /*name*/) noexcept override {}
    XmlParser* parser = nullptr;
    bn::core::ByteSource* other = nullptr;
    XmlStatus begun = XmlStatus::kOk;
    XmlStatus parsed = XmlStatus::kOk;
    bool stepped = true;
    std::string events;
  };
  XmlFixture f;
  Meddler meddler;
  bn::core::MemoryByteSource other(BytesOf("<other/>"));
  meddler.parser = &f.parser;
  meddler.other = &other;
  bn::core::MemoryByteSource source(BytesOf("<a><b>one</b><c>two</c></a>"));
  // The parser rejects each call, and reads the current document to its end
  // as if no call had been made.
  EXPECT_EQ(f.parser.Parse(source, meddler), XmlStatus::kOk);
  EXPECT_EQ(meddler.begun, XmlStatus::kInUse);
  EXPECT_EQ(meddler.parsed, XmlStatus::kInUse);
  EXPECT_FALSE(meddler.stepped);
  EXPECT_EQ(meddler.events, "(a\n(b\n-one\n)b\n(c\n-two\n)c\n)a\n");
  EXPECT_TRUE(f.parser.Finished());
  EXPECT_EQ(other.Remaining(), 8u) << "the parser read nothing of the other document";
  EXPECT_TRUE(f.parser.Memory().IsConsistent());
  EXPECT_EQ(f.parser.Memory().MisuseCount(), 0u);
  EXPECT_STREQ(bn::epub::XmlStatusName(XmlStatus::kInUse), "in use");
}

TEST(XmlParser, LeavesAnUnknownEntityOutOfAnAttributeValue) {
  XmlFixture f;
  // In text, the parser reports such a reference. In the value of an
  // attribute there is nowhere to report it: the value comes without it, and
  // nothing indicates that anything was left out.
  EXPECT_EQ(f.Parse(R"(<!DOCTYPE html PUBLIC "x" "y"><img alt="caf&eacute; au lait &amp; tea"/>)"),
            "(img\nAalt caf au lait & tea\n)img\n");
  EXPECT_EQ(f.status, XmlStatus::kOk);
  // Where the document names no DTD, it is the same error as in text.
  (void)f.Parse(R"(<img alt="caf&eacute;"/>)");
  EXPECT_EQ(f.status, XmlStatus::kNotWellFormed);
  EXPECT_EQ(f.parser.ErrorCode(), kUndefinedEntity);
  // An entity that the document declares for itself behaves as it does in
  // text: the parser does not expand it, and leaves it as it was written.
  EXPECT_EQ(f.Parse(R"(<!DOCTYPE a [<!ENTITY me "a long piece of text">]><a b="it is &me;."/>)"),
            "(a\nAb it is &me;.\n)a\n");
  EXPECT_EQ(f.status, XmlStatus::kOk);
}

TEST(XmlParser, ReportsASourceThatFails) {
  XmlFixture f;
  const std::string document = "<a>" + std::string(3'000, 'x') + "</a>";
  PieceSource source(document, 1'000);
  source.FailAt(2'000);
  Recorder recorder;
  EXPECT_EQ(f.parser.Parse(source, recorder), XmlStatus::kSourceFailed);
  EXPECT_FALSE(f.parser.Finished());
  EXPECT_EQ(source.Calls(), 3);
  EXPECT_EQ(f.parser.ByteOffset(), 2'000U);
  EXPECT_EQ(f.parser.ErrorCode(), 0);

  // From the very first read.
  PieceSource dead(document, 1'000);
  dead.FailAt(0);
  EXPECT_EQ(f.parser.Parse(dead, recorder), XmlStatus::kSourceFailed);
  EXPECT_EQ(f.parser.ByteOffset(), 0U);
}

// A source that claims to have read more than there was room for.
class OverclaimingSource final : public bn::core::ByteSource {
 public:
  [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override {
    std::ranges::fill(dst, std::uint8_t{'x'});
    return static_cast<std::ptrdiff_t>(dst.size()) + 1;
  }
};

TEST(XmlParser, RejectsASourceThatClaimsToHaveReadMoreThanItWasAskedFor) {
  XmlFixture f;
  OverclaimingSource source;
  Recorder recorder;
  EXPECT_EQ(f.parser.Parse(source, recorder), XmlStatus::kSourceFailed);
  EXPECT_EQ(recorder.Events(), "");
  EXPECT_TRUE(f.parser.Memory().IsConsistent());
}

TEST(XmlParser, RejectsADocumentThatNeedsMoreMemoryThanItHas) {
  // Not enough memory to create a parser at all.
  XmlFixture tiny(512);
  EXPECT_EQ(tiny.Parse("<a/>"), "");
  EXPECT_EQ(tiny.status, XmlStatus::kNoMemory);
  EXPECT_GT(tiny.parser.Memory().FailureCount(), 0u);

  XmlFixture f(16'384);
  // A name longer than the memory: the parser has to hold a whole tag at
  // once, and it does not shorten names.
  const std::string longName = "<a><" + std::string(40'000, 'n') + "/></a>";
  EXPECT_EQ(f.Parse(longName, 1024), "(a\n");
  EXPECT_EQ(f.status, XmlStatus::kNoMemory);
  EXPECT_FALSE(f.parser.Finished());
  EXPECT_LE(f.parser.Memory().HighWater(), f.parser.Memory().Capacity());

  // Elements nested deeper than the memory can keep track of.
  std::string deep;
  for (int i = 0; i < 20'000; ++i) {
    deep += "<d>";
  }
  f.Parse(deep, 1024);
  EXPECT_EQ(f.status, XmlStatus::kNoMemory);

  // The parser does not hold text, so text of any length is fine, and after
  // a failure the parser is as good as new.
  const std::string longText = "<a>" + std::string(200'000, 't') + "</a>";
  EXPECT_EQ(f.Parse(longText, 1024).size(), 200'000u + 8);
  EXPECT_EQ(f.status, XmlStatus::kOk);
  // A value as long as the parser passes whole with this much memory.
  const std::string value(f.parser.MostTokenBytes() / 3, 'A');
  EXPECT_EQ(f.Parse("<a><img src=\"" + value + "\"/></a>", 1024), "(a\n(img\nAsrc " + value + "\n)img\n)a\n");
  EXPECT_EQ(f.status, XmlStatus::kOk);
  EXPECT_EQ(f.parser.TokensShortened(), 0u);
}

TEST(XmlParser, ReadsOneDocumentAfterAnotherInTheSameMemory) {
  XmlFixture f(16'384);
  std::size_t first = 0;
  for (int i = 0; i < 50; ++i) {
    const std::string name = "e" + std::to_string(i);
    std::string document;
    document.append("<").append(name).append(" a=\"1\"><x/><y>t</y></").append(name).append(">");
    std::string expected;
    expected.append("(").append(name).append("\nAa 1\n(x\n)x\n(y\n-t\n)y\n)").append(name).append("\n");
    EXPECT_EQ(f.Parse(document), expected);
    ASSERT_EQ(f.status, XmlStatus::kOk) << i;
    if (i == 0) {
      first = f.parser.Memory().HighWater();
    }
  }
  // Fifty documents used no more memory than one: each began with all of the
  // memory free.
  EXPECT_EQ(f.parser.Memory().HighWater(), first);
  EXPECT_GT(first, 1'000u);
  EXPECT_EQ(f.parser.Memory().FailureCount(), 0u);
}

TEST(XmlParser, ReportsHowMuchMemoryEachDocumentUsed) {
  XmlFixture f;
  f.Parse("<a>small</a>");
  const std::size_t small = f.parser.Memory().HighWaterSinceReset();
  const std::string value(900, 'A');
  f.Parse("<a b=\"" + value + "\" c=\"" + value + "\" d=\"" + value + "\"/>");
  const std::size_t large = f.parser.Memory().HighWaterSinceReset();
  EXPECT_GT(large, small + 2'700);
  // The figure is the document's own, not the highest so far.
  f.Parse("<a>small</a>");
  EXPECT_EQ(f.parser.Memory().HighWaterSinceReset(), small);
  EXPECT_EQ(f.parser.Memory().HighWater(), large);
}

TEST(XmlParser, HandlesManyAttributesLongNamesAndDeepNesting) {
  // More of each than the parser allocates room for at the start, so that
  // it has to allocate more as it goes.
  std::string document = "<root";
  std::string expected = "(root\n";
  for (int i = 0; i < 60; ++i) {
    const std::string name = "attribute-number-" + std::to_string(i);
    document.append(" ").append(name).append("=\"").append(std::to_string(i)).append("\"");
    expected.append("A").append(name).append(" ").append(std::to_string(i)).append("\n");
  }
  document += '>';
  const std::string longName = "an-element-with-a-name-" + std::string(200, 'n');
  for (int depth = 0; depth < 60; ++depth) {
    document.append("<").append(longName).append(std::to_string(depth)).append(">");
    expected.append("(").append(longName).append(std::to_string(depth)).append("\n");
  }
  document += "deep";
  expected += "-deep\n";
  for (int depth = 59; depth >= 0; --depth) {
    document.append("</").append(longName).append(std::to_string(depth)).append(">");
    expected.append(")").append(longName).append(std::to_string(depth)).append("\n");
  }
  document += "</root>";
  expected += ")root\n";
  // The parser keeps every distinct name for as long as the document lasts,
  // so this document needs far more memory than a book's chapter does.
  XmlFixture f(262'144);
  for (const std::size_t pieceBytes : {7u, 1024u}) {
    EXPECT_EQ(f.Parse(document, pieceBytes), expected);
    EXPECT_EQ(f.status, XmlStatus::kOk);
  }
  EXPECT_EQ(f.parser.Memory().FailureCount(), 0u);
}

TEST(XmlParser, ReleasesItsMemoryWhenItIsDestroyed) {
  std::vector<std::uint8_t> memory(16'384);
  {
    XmlParser parser(memory);
    Recorder recorder;
    bn::core::MemoryByteSource source(BytesOf("<a><b>unfinished"));
    ASSERT_EQ(parser.Begin(source, recorder), XmlStatus::kOk);
    ASSERT_TRUE(parser.Step());
    EXPECT_GT(parser.Memory().LivePieces(), 0u);
  }
  // In a build with AddressSanitizer, this would fail if any of the memory
  // were still poisoned.
  std::ranges::fill(memory, std::uint8_t{0x5A});
  EXPECT_EQ(memory[8'000], 0x5A);
}

// A parser working inside the handler of another, each with its own
// memory: the inner parser must not allocate from the outer one's memory,
// nor leave the outer one without its own memory when it is done.
TEST(XmlParser, CanBeUsedFromInsideTheHandlerOfAnother) {
  static std::string innerEvents;
  static std::size_t innerUsed = 0;
  innerEvents.clear();
  XmlFixture outer;
  outer.recorder = Recorder();
  outer.recorder.onStart = [](std::string_view name) {
    if (name != "include") {
      return;
    }
    XmlFixture inner(16'384);
    innerEvents += inner.Parse("<inner><leaf a=\"b\"/>text</inner>");
    innerUsed = inner.parser.Memory().HighWater();
  };
  bn::core::MemoryByteSource source(BytesOf("<outer><include/><after x=\"y\">more</after><include/></outer>"));
  EXPECT_EQ(outer.parser.Parse(source, outer.recorder), XmlStatus::kOk);
  EXPECT_EQ(outer.recorder.Events(),
            "(outer\n(include\n)include\n(after\nAx y\n-more\n)after\n(include\n)include\n)outer\n");
  EXPECT_EQ(innerEvents, "(inner\n(leaf\nAa b\n)leaf\n-text\n)inner\n(inner\n(leaf\nAa b\n)leaf\n-text\n)inner\n");
  EXPECT_GT(innerUsed, 1'000u);
  EXPECT_TRUE(outer.parser.Memory().IsConsistent());
  EXPECT_EQ(outer.parser.Memory().MisuseCount(), 0u);
}

TEST(XmlParser, ReportsTheSameEventsWithAnySalt) {
  XmlFixture f;
  const std::string document = "<a one=\"1\" two=\"2\" three=\"3\"><b/><c/><d/><e/><f/><g/></a>";
  const std::string plain = f.Parse(document);
  XmlParser::Salt salt{};
  for (std::size_t i = 0; i < salt.size(); ++i) {
    salt[i] = static_cast<std::uint8_t>(0xA5U ^ (i * 37U));
  }
  const XmlParser::Salt fixed = XmlParser::SetSalt(salt);
  EXPECT_NE(fixed, salt);
  EXPECT_EQ(f.Parse(document), plain);
  EXPECT_EQ(f.status, XmlStatus::kOk);
  // Every parser of this program has the salt, so the next test needs the
  // fixed one again.
  EXPECT_EQ(XmlParser::SetSalt(fixed), salt);
}

TEST(XmlParser, CountsStopsSeparatelyFromParseFailures) {
  const auto counter = [](const std::string& name) {
    std::array<char, 2048> line{};
    bn::core::DefaultMetrics().FormatLine(line);
    const std::string text(line.data());
    const std::size_t at = text.find(name + "=");
    EXPECT_NE(at, std::string::npos) << text;
    return at == std::string::npos ? 0UL : std::strtoul(text.c_str() + at + name.size() + 1, nullptr, 10);
  };
  XmlFixture f;
  const unsigned long documents = counter("xml_documents");
  const unsigned long failures = counter("xml_failures");
  const unsigned long stops = counter("xml_stops");
  f.Parse("<a/>");
  PieceSource source("<html><head/><body/></html>", 4096);
  f.recorder.stopAt = "body";
  EXPECT_EQ(f.parser.Parse(source, f.recorder), XmlStatus::kStopped);
  EXPECT_EQ(counter("xml_stops"), stops + 1);
  EXPECT_EQ(counter("xml_failures"), failures);

  PieceSource next("<b/>", 4096);
  ASSERT_EQ(f.parser.Begin(next, f.recorder), XmlStatus::kOk);
  f.parser.Stop();
  EXPECT_FALSE(f.parser.Step());
  EXPECT_EQ(counter("xml_stops"), stops + 2);
  EXPECT_EQ(counter("xml_failures"), failures);

  f.Parse("<a>");
  EXPECT_EQ(f.status, XmlStatus::kNotWellFormed);
  f.Parse("<b/>");
  EXPECT_EQ(counter("xml_documents"), documents + 5);
  EXPECT_EQ(counter("xml_failures"), failures + 1);
  EXPECT_EQ(counter("xml_stops"), stops + 2);
  EXPECT_GE(counter("xml_memory"), f.parser.Memory().HighWater());
}

TEST(XmlStatus, EveryStatusHasAName) {
  EXPECT_STREQ(bn::epub::XmlStatusName(XmlStatus::kOk), "ok");
  EXPECT_STREQ(bn::epub::XmlStatusName(XmlStatus::kNotStarted), "not started");
  EXPECT_STREQ(bn::epub::XmlStatusName(XmlStatus::kNotWellFormed), "not well-formed");
  EXPECT_STREQ(bn::epub::XmlStatusName(XmlStatus::kUnsupportedEncoding), "unsupported encoding");
  EXPECT_STREQ(bn::epub::XmlStatusName(XmlStatus::kNoMemory), "no memory");
  EXPECT_STREQ(bn::epub::XmlStatusName(XmlStatus::kSourceFailed), "source failed");
  EXPECT_STREQ(bn::epub::XmlStatusName(XmlStatus::kStopped), "stopped");
}

// The digest covers the same lines that the Recorder writes, checksummed
// as they pass and not kept.
TEST(XmlEventDigest, IsTheCountAndTheChecksumOfTheEventsWrittenAsLines) {
  const std::string doctype = R"(<!DOCTYPE html PUBLIC "-//W3C//DTD XHTML 1.1//EN" "xhtml11.dtd">)";
  const std::array<std::string, 5> documents = {
      "<a/>",
      "<a>text</a>",
      doctype + "<html><p class=\"a\tb\" id='c\\d'>one&nbsp;two &amp; three\n\tfour\\five&#13;six</p><br/>tail</html>",
      "<a x=\"1\" y=\"\">" + std::string(5'000, 't') + "<b/>" + std::string(3'000, 'u') + "</a>",
      "<a><b>text and then a mistake</c></a>",
  };
  std::vector<std::uint8_t> memory(32'768);
  XmlParser parser(memory);
  std::string allLines;
  bn::epub::XmlEventDigest running;
  for (const std::string& document : documents) {
    Recorder recorder;
    PieceSource whole(document, 4096);
    (void)parser.Parse(whole, recorder);
    const std::string lines = recorder.Events();
    const std::uint32_t checksum = bn::core::Crc32(BytesOf(lines));
    const auto count = static_cast<std::uint32_t>(std::count(lines.begin(), lines.end(), '\n'));
    ASSERT_GT(count, 0u) << document;

    // However the document, and so its text, is cut up.
    for (const std::size_t pieceBytes : {1u, 3u, 7u, 4096u}) {
      bn::epub::XmlEventDigest digest;
      PieceSource source(document, pieceBytes);
      (void)parser.Parse(source, digest);
      digest.EndDocument();
      EXPECT_EQ(digest.Checksum(), checksum) << document.substr(0, 40) << " " << pieceBytes;
      EXPECT_EQ(digest.Events(), count) << document.substr(0, 40);
      EXPECT_EQ(digest.Bytes(), lines.size()) << document.substr(0, 40);
    }

    // And one digest for several documents is the digest of them all, end to end.
    allLines += lines;
    PieceSource source(document, 100);
    (void)parser.Parse(source, running);
    running.EndDocument();
    EXPECT_EQ(running.Checksum(), bn::core::Crc32(BytesOf(allLines)));
    EXPECT_EQ(running.Bytes(), allLines.size());
  }
  EXPECT_NE(allLines.find("-one\n&nbsp\n-two & three\\n\\tfour\\\\five\\rsix\n"), std::string::npos) << allLines;

  running.Reset();
  EXPECT_EQ(running.Checksum(), 0u);
  EXPECT_EQ(running.Events(), 0u);
  EXPECT_EQ(running.Bytes(), 0u);
  running.EndDocument();
  EXPECT_EQ(running.Bytes(), 0u) << "with no text pending, EndDocument() has nothing to end";
}

TEST(XmlEventDigest, RecognizesAnXmlFileByItsNameEnding) {
  for (const char* name : {"a.xhtml", "OEBPS/text/chapter 1.XHTML", "b.html", "c.htm", "d.xml", "content.opf",
                           "toc.ncx", "TOC.NCX", ".xml", "two.dots.Html"}) {
    EXPECT_TRUE(bn::epub::HasXmlFileEnding(name)) << name;
  }
  for (const char* name : {"", "xml", "a.xhtm", "a.css", "a.jpg", "a.xhtml.bak", "a.xmlx", "html", "a.opf/", "mimetype",
                           "a.ht", "a_xml"}) {
    EXPECT_FALSE(bn::epub::HasXmlFileEnding(name)) << name;
  }
}

// A chapter with a little of everything in it, for the two tests below.
std::string SampleChapter() {
  return "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
         "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.1//EN\" \"xhtml11.dtd\" [<!ENTITY me \"x\">]>\n"
         "<html xmlns=\"http://www.w3.org/1999/xhtml\" xml:lang=\"en\"><head><title>T &amp; t</title></head>"
         "<body class='a b' id=\"c\"><!-- note --><p>na\xC3\xAFve&nbsp;\xE2\x80\x94 <i>x</i> &#x1F600;&me;"
         "<![CDATA[a < b]]></p><img src=\"i.jpg\" alt=\"\"/><?pi here?></body></html>\n";
}

TEST(XmlParser, ShortensATokenThatIsTooLongForItsMemory) {
  EXPECT_EQ(XmlParser::MostTokenBytesFor(24'576), 2'976u);
  EXPECT_EQ(XmlParser::MostTokenBytesFor(24'575), 928u);
  EXPECT_EQ(XmlParser::MostTokenBytesFor(65'536), 7'072u);
  EXPECT_EQ(XmlParser::MostTokenBytesFor(1'048'576), 129'952u);
  EXPECT_EQ(XmlParser::MostTokenBytesFor(0), 928u);

  // Each of these ended a document with kNoMemory before the parser
  // shortened long tokens. What follows the long token arrives whole.
  std::string many = "<img";
  for (int i = 0; i < 2'000; ++i) {
    many += " a" + std::to_string(i) + "=\"" + std::string(100, 'v') + "\"";
  }
  many += " src=\"last.jpg\"/>";
  const std::string threeLong = "<a><img alt=\"" + std::string(5'000, 'A') + "\" title=\"" + std::string(5'000, 'A') +
                                "\" aria-label=\"" + std::string(5'000, 'A') + "\" src=\"p.jpg\"/><p>after</p></a>";
  for (const std::size_t memoryBytes : std::initializer_list<std::size_t>{16'384, 24'576, 32'768, 65'536}) {
    XmlFixture f(memoryBytes);
    const std::size_t most = f.parser.MostTokenBytes();
    EXPECT_EQ(most, XmlParser::MostTokenBytesFor(memoryBytes));
    const std::string value(most / 3, 'A');

    // A long value: the handler receives its start, and the attributes after it.
    for (const std::size_t pieceBytes : std::initializer_list<std::size_t>{1024, 7}) {
      EXPECT_EQ(
          f.Parse("<a><img alt=\"" + std::string(200'000, 'A') + "\" src=\"p.jpg\"/><p>after</p></a>", pieceBytes),
          "(a\n(img\nAalt " + value + "\nAsrc p.jpg\n)img\n(p\n-after\n)p\n)a\n")
          << memoryBytes;
      EXPECT_EQ(f.status, XmlStatus::kOk) << memoryBytes;
      EXPECT_EQ(f.parser.TokensShortened(), 1u) << memoryBytes;
    }

    // Three long values, as an image described at length has: all three, and
    // the attribute after them.
    std::string expected;
    expected.append("(a\n(img\nAalt ").append(value).append("\nAtitle ").append(value).append("\nAaria-label ");
    expected.append(value, 0, most - (2 * value.size()) - 33).append("\n)img\n(p\n-after\n)p\n)a\n");
    EXPECT_EQ(f.Parse(threeLong), expected) << memoryBytes;
    EXPECT_EQ(f.status, XmlStatus::kOk) << memoryBytes;

    // More attributes than the tag has room for: the first of them.
    const std::string events = f.Parse("<a>" + many + "<p>after</p></a>");
    EXPECT_EQ(f.status, XmlStatus::kOk) << memoryBytes;
    EXPECT_TRUE(events.starts_with("(a\n(img\nAa0 " + std::string(100, 'v') + "\nAa1 ")) << memoryBytes;
    EXPECT_TRUE(events.ends_with("\n)img\n(p\n-after\n)p\n)a\n")) << memoryBytes;
    EXPECT_EQ(events.find("last.jpg"), std::string::npos) << memoryBytes;
    EXPECT_EQ(f.parser.TokensShortened(), 1u) << memoryBytes;

    // A long comment and a long processing instruction, which the parser
    // reports nothing of at any length.
    EXPECT_EQ(f.Parse("<a><!--" + std::string(200'000, 'c') + "--><?note " + std::string(200'000, 'n') +
                      "?><p>after</p></a>"),
              "(a\n(p\n-after\n)p\n)a\n")
        << memoryBytes;
    EXPECT_EQ(f.status, XmlStatus::kOk) << memoryBytes;
    EXPECT_EQ(f.parser.TokensShortened(), 2u) << memoryBytes;

    // The count is of the current document.
    EXPECT_EQ(f.Parse("<a/>"), "(a\n)a\n");
    EXPECT_EQ(f.parser.TokensShortened(), 0u);
    EXPECT_EQ(f.parser.Memory().FailureCount(), 0u) << memoryBytes;
  }
}

TEST(XmlParser, ReportsATokenAtItsLimitWhole) {
  for (const std::size_t memoryBytes : std::initializer_list<std::size_t>{16'384, 24'576, 65'536}) {
    XmlFixture f(memoryBytes);
    const std::size_t most = f.parser.MostTokenBytes();
    // A tag of exactly the limit, with three values of a third of it each,
    // less the tag's other bytes.
    const std::string value((most / 3) - 8, 'v');
    std::string tag;
    tag.append("<img a=\"").append(value).append("\" b=\"").append(value).append("\" c=\"").append(value);
    tag.append(most % 3, 'v').append("\"   />");
    ASSERT_EQ(tag.size(), most);
    std::string document;
    document.append("<a>").append(tag).append(tag).append("<!--").append(most - 7, 'c').append("--></a>");
    std::string one;
    one.append("(img\nAa ").append(value).append("\nAb ").append(value).append("\nAc ").append(value);
    one.append(most % 3, 'v').append("\n)img\n");
    std::string expected;
    expected.append("(a\n").append(one).append(one).append(")a\n");
    for (int tagsPerStep = 0; tagsPerStep < 2; ++tagsPerStep) {
      f.recorder = Recorder();
      PieceSource source(document, 1024);
      ASSERT_EQ(f.parser.Begin(source, f.recorder, tagsPerStep == 0 ? XmlParser::kAllTags : 1), XmlStatus::kOk);
      while (f.parser.Step()) {
      }
      EXPECT_EQ(f.parser.Status(), XmlStatus::kOk) << memoryBytes;
      EXPECT_EQ(f.recorder.Events(), expected) << memoryBytes;
      EXPECT_EQ(f.parser.TokensShortened(), 0u) << memoryBytes;
      EXPECT_EQ(f.parser.Memory().FailureCount(), 0u) << memoryBytes;
    }
  }
}

// The parser does not trust the document: whatever is done to it, parsing
// ends with a status, in bounded memory, and the memory's records stay in
// order. (In a build with AddressSanitizer, a byte read or written outside
// what the parser allocated also ends the test.)
TEST(XmlParser, SurvivesDamageAnywhereInADocument) {
  const std::string good = SampleChapter();
  XmlFixture f(12'288);
  f.Parse(good);
  ASSERT_EQ(f.status, XmlStatus::kOk);
  int refused = 0;
  // Flips every bit.
  for (std::size_t at = 0; at < good.size(); ++at) {
    for (unsigned bit = 0; bit < 8; ++bit) {
      std::string damaged = good;
      damaged[at] = static_cast<char>(static_cast<unsigned char>(damaged[at]) ^ (1U << bit));
      f.Parse(damaged, 64);
      refused += f.status == XmlStatus::kOk ? 0 : 1;
      ASSERT_TRUE(f.status == XmlStatus::kOk || f.status == XmlStatus::kNotWellFormed ||
                  f.status == XmlStatus::kUnsupportedEncoding)
          << at << " " << bit << " " << bn::epub::XmlStatusName(f.status);
    }
  }
  EXPECT_GT(refused, 1'000);
  // Cuts the document short at every length.
  for (std::size_t length = 0; length < good.size(); ++length) {
    f.Parse(good.substr(0, length), 64);
    ASSERT_NE(f.status, XmlStatus::kNoMemory) << length;
    if (length < good.size() - 1) {
      ASSERT_EQ(f.status, XmlStatus::kNotWellFormed) << length;
    }
  }
  // Inserts a byte, or removes one, anywhere.
  for (std::size_t at = 0; at < good.size(); ++at) {
    for (const char extra : {'<', '&', '"', '\0', '\xFF', ']'}) {
      std::string damaged = good;
      damaged.insert(at, 1, extra);
      f.Parse(damaged, 64);
    }
    std::string shorter = good;
    shorter.erase(at, 1);
    f.Parse(shorter, 64);
  }
  EXPECT_EQ(f.parser.Memory().MisuseCount(), 0u);
}

TEST(XmlParser, SurvivesDocumentsThatWereNeverXml) {
  XmlFixture f(12'288);
  std::mt19937 rng(20261113);  // NOLINT(bugprone-random-generator-seed): the same documents every time.
  const auto below = [&rng](std::uint32_t limit) { return static_cast<std::uint32_t>(rng() % limit); };
  const std::string_view pieces[] = {"<",  ">",        "</", "/>",   "a",    " x=\"", "\"",        "'",
                                     "&",  ";",        "#",  "x41",  "<!--", "-->",   "<![CDATA[", "]]>",
                                     "<?", "?>",       "=",  " ",    "\n",   "b:c",   "<!DOCTYPE", "[",
                                     "]",  "<!ENTITY", "%",  "\xC3", "\xA9", "\xFF"};
  int wellFormed = 0;
  for (int document = 0; document < 4'000; ++document) {
    std::string text;
    const std::uint32_t length = below(60);
    for (std::uint32_t i = 0; i < length; ++i) {
      if (below(8) == 0) {
        text += static_cast<char>(below(256));
      } else {
        text += pieces[below(static_cast<std::uint32_t>(std::size(pieces)))];
      }
    }
    f.Parse(text, 1 + below(40));
    wellFormed += f.status == XmlStatus::kOk ? 1 : 0;
    ASSERT_NE(f.status, XmlStatus::kNotStarted);
    ASSERT_NE(f.status, XmlStatus::kSourceFailed);
    ASSERT_NE(f.status, XmlStatus::kStopped);
  }
  // Hardly any of it is XML, and it does not have to be.
  EXPECT_LT(wellFormed, 400);
  EXPECT_EQ(f.parser.Memory().MisuseCount(), 0u);
}

TEST(XmlParser, RepairsTheMistakesOfXhtmlAndReadsTheDocumentToItsEnd) {
  XmlFixture f;
  const std::string page =
      "<!DOCTYPE html><html><head><link rel=stylesheet href=a.css></head><body>"
      "<p>One&nbsp;<b>two <i>three</b> four</i> AT&T<br>five < six</p><p>seven";
  EXPECT_EQ(f.Parse(page, 7, XmlRepairs::kHtml),
            "(html\n(head\n(link\nArel stylesheet\nAhref a.css\n)link\n)head\n(body\n(p\n-One\xC2\xA0\n(b\n-two \n(i\n"
            "-three\n)i\n)b\n- four AT&T\n(br\n)br\n-five < six\n)p\n(p\n-seven\n)p\n)body\n)html\n");
  EXPECT_EQ(f.status, XmlStatus::kOk);
  EXPECT_TRUE(f.parser.Finished());
  EXPECT_EQ(f.parser.Repairs(), 12U);
  // Without repairs, the same document ends at its first mistake.
  EXPECT_EQ(f.Parse(page, 7), "(html\n(head\n");
  EXPECT_EQ(f.status, XmlStatus::kNotWellFormed);
  EXPECT_EQ(f.parser.Repairs(), 0U);
}

TEST(XmlParser, RepairsNumbersWithoutSemicolonsRegardlessOfLeadingZeros) {
  XmlFixture f;
  // Without their leading zeros, the two references out of range take nine
  // bytes each. The counts put them on either side of the repairer's 40-byte
  // hold, and make the zeros fill it several times.
  for (const unsigned count : {0U, 30U, 31U, 32U, 200U}) {
    std::string page = "<p a='&#x";
    page.append(count, '0').append("110000'>&#");
    page.append(count, '0').append("1114112 &#");
    page.append(count, '0').append("65 &#x");
    page.append(count, '0').append("41</p>");
    EXPECT_EQ(f.Parse(page, 1, XmlRepairs::kHtml), "(p\nAa \xEF\xBF\xBD\n-\xEF\xBF\xBD A A\n)p\n") << count;
    EXPECT_EQ(f.status, XmlStatus::kOk);
  }
  EXPECT_EQ(f.Parse("<p>&# &#x &#X &#65", 1, XmlRepairs::kHtml), "(p\n-&# &#x &#X A\n)p\n");
  EXPECT_EQ(f.status, XmlStatus::kOk);
}

TEST(XmlParser, ReportsTheSameEventsForADocumentThatIsXmlWhetherItRepairsOrNot) {
  XmlFixture f;
  const std::vector<std::string> documents = {
      SampleChapter(),
      "<p>a<br></br" + std::string(100, ' ') + ">b</p>",
      "<?xml version='1.0'" + std::string(100, ' ') + "encoding='ISO-8859-1'?><p>caf\xE9</p>",
      "<p>]]&amp;> &#" + std::string(40, '0') + "65;</p>",
      "<!DOCTYPE p SYSTEM 'x.dtd'><p>&" + std::string(100, 'n') + ";</p>",
      R"(<!DOCTYPE html PUBLIC "-//W3C//DTD XHTML 1.1//EN" "x.dtd"><html><p>a&nbsp;b<br></br><img src="x"/></p></html>)",
      "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><p a='\xE9'>\xE9<![CDATA[<&>]]></p>\n<!-- after -->",
  };
  for (const std::string& document : documents) {
    for (const std::size_t piece : {std::size_t{1}, std::size_t{13}, std::size_t{4096}}) {
      const std::string plain = f.Parse(document, piece);
      ASSERT_EQ(f.status, XmlStatus::kOk) << document;
      const std::uint32_t offset = f.parser.ByteOffset();
      EXPECT_EQ(f.Parse(document, piece, XmlRepairs::kHtml), plain) << document;
      EXPECT_EQ(f.status, XmlStatus::kOk);
      EXPECT_EQ(f.parser.Repairs(), 0U);
      EXPECT_EQ(f.parser.ByteOffset(), offset);
    }
  }
}

TEST(XmlParser, TakesAsManyStepsToReadADocumentThatIsXmlWhetherItRepairsOrNot) {
  // The repairer holds an end tag or a reference that a kilobyte of the
  // document ends inside until it has the rest; the steps after that one
  // still read and write a kilobyte each.
  std::string document = "<html><body>";
  for (std::size_t i = 0; document.size() < 20000; ++i) {
    document += "<p class=\"c" + std::to_string(i % 7) + "\">a&amp;b <i>" + std::string(i % 5, 'x') + "</i></p>\n";
  }
  document += "</body></html>";
  XmlFixture f;
  const Stepped plain = StepThrough(f.parser, document, XmlParser::kChunkBytes, XmlParser::kAllTags);
  ASSERT_EQ(plain.status, XmlStatus::kOk);
  const Stepped repaired =
      StepThrough(f.parser, document, XmlParser::kChunkBytes, XmlParser::kAllTags, Recorder(), XmlRepairs::kHtml);
  EXPECT_EQ(repaired.status, XmlStatus::kOk);
  EXPECT_EQ(repaired.events, plain.events);
  EXPECT_EQ(repaired.reads, plain.reads);
}

TEST(XmlParser, TakesTheRepairersMemoryFromItsOwnAndKeepsItsTagLimit) {
  // The repairer's memory is the parser's: with too little for it, the
  // document is rejected.
  XmlFixture small(bn::epub::XmlRepairer::kMemoryBytes);
  small.Parse("<p>x</p>", 4096, XmlRepairs::kHtml);
  EXPECT_EQ(small.status, XmlStatus::kNoMemory);
  XmlFixture f;
  f.Parse("<p>x</p>", 4096, XmlRepairs::kHtml);
  EXPECT_GE(f.parser.Memory().HighWaterSinceReset(), bn::epub::XmlRepairer::kMemoryBytes);
  // The end tags that a repair adds count toward a step's tags.
  const Stepped stepped = StepThrough(f.parser, "<a><b><c><d><e><f>x", 4096, 2, Recorder(), XmlRepairs::kHtml);
  EXPECT_EQ(stepped.status, XmlStatus::kOk);
  EXPECT_EQ(stepped.events, "(a\n(b\n(c\n(d\n(e\n(f\n-x\n)f\n)e\n)d\n)c\n)b\n)a\n");
  for (const std::size_t tags : stepped.tags) {
    EXPECT_LE(tags, 3U);
  }
}

}  // namespace
