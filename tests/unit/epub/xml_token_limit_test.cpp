#include "epub/xml_token_limit.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/byte_source.h"
#include "epub/xml.h"

namespace {

using bn::epub::XmlAttributes;
using bn::epub::XmlParser;
using bn::epub::XmlStatus;
using bn::epub::XmlTokenLimiter;

// What a limiter keeps of a document, and how many tokens it shortened.
struct Kept {
  std::string document;
  std::uint32_t shortened = 0;
};

// Passes `document` through a limiter, `pieceBytes` at a time.
Kept Shorten(std::string_view document, std::size_t mostTokenBytes, std::size_t pieceBytes = 1024) {
  XmlTokenLimiter limiter;
  limiter.Begin(mostTokenBytes);
  Kept kept;
  for (std::size_t at = 0; at < document.size(); at += pieceBytes) {
    std::string piece(document.substr(at, pieceBytes));
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): characters, as the bytes they are.
    const std::span<std::uint8_t> bytes(reinterpret_cast<std::uint8_t*>(piece.data()), piece.size());
    const std::size_t count = limiter.Shorten(bytes);
    EXPECT_LE(count, piece.size());
    kept.document += piece.substr(0, count);
  }
  kept.shortened = limiter.Shortened();
  return kept;
}

// One thing that the parser reports.
struct Event {
  char kind = ' ';  // '(' a start tag, ')' an end tag, '&' an entity.
  std::string name;
  std::vector<std::pair<std::string, std::string>> attributes;
};

// What the parser reports for a document: its tags and entities in order, and
// all of its text joined together.
struct Report {
  XmlStatus status = XmlStatus::kNotStarted;
  std::vector<Event> events;
  std::string text;
};

class Reporter final : public bn::epub::XmlHandler {
 public:
  void OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept override {
    Event event{.kind = '(', .name = std::string(name), .attributes = {}};
    for (std::size_t i = 0; i < attributes.Count(); ++i) {
      event.attributes.emplace_back(attributes.Name(i), attributes.Value(i));
    }
    report.events.push_back(std::move(event));
  }
  void OnEndElement(std::string_view name) noexcept override {
    report.events.push_back({.kind = ')', .name = std::string(name), .attributes = {}});
  }
  void OnText(std::string_view text) noexcept override { report.text += text; }
  void OnEntity(std::string_view name) noexcept override {
    report.events.push_back({.kind = '&', .name = std::string(name), .attributes = {}});
  }

  Report report;
};

// Parses `document` with a megabyte of memory, in which the parser itself
// shortens nothing of these documents.
Report Parse(std::string_view document) {
  static std::vector<std::uint8_t> memory(1'048'576);
  XmlParser parser(memory);
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): characters, as the bytes they are.
  bn::core::MemoryByteSource source({reinterpret_cast<const std::uint8_t*>(document.data()), document.size()});
  Reporter reporter;
  reporter.report.status = parser.Parse(source, reporter);
  EXPECT_EQ(parser.TokensShortened(), 0u);
  return std::move(reporter.report);
}

// Checks that the shortened document is the original with nothing changed but
// what the limiter promises: the same tags and the same text, with each
// attribute's value the start of the original's, and no attributes but the
// first ones of each tag.
void ExpectSameButShorter(const Report& whole, const Report& shortened, const std::string& what) {
  ASSERT_EQ(whole.status, XmlStatus::kOk) << what;
  ASSERT_EQ(shortened.status, XmlStatus::kOk) << what;
  EXPECT_EQ(shortened.text, whole.text) << what;
  ASSERT_EQ(shortened.events.size(), whole.events.size()) << what;
  for (std::size_t i = 0; i < whole.events.size(); ++i) {
    const Event& before = whole.events[i];
    const Event& after = shortened.events[i];
    ASSERT_EQ(after.kind, before.kind) << what << ", event " << i;
    ASSERT_EQ(after.name, before.name) << what << ", event " << i;
    ASSERT_LE(after.attributes.size(), before.attributes.size()) << what << ", event " << i;
    for (std::size_t a = 0; a < after.attributes.size(); ++a) {
      EXPECT_EQ(after.attributes[a].first, before.attributes[a].first) << what << ", event " << i;
      EXPECT_TRUE(before.attributes[a].second.starts_with(after.attributes[a].second))
          << what << ", event " << i << ": " << after.attributes[a].second;
    }
  }
}

TEST(XmlTokenLimiter, PassesADocumentWithNoLongTokenUnchanged) {
  const std::string document =
      "\xEF\xBB\xBF<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
      "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.1//EN\" \"xhtml11.dtd\" [\n"
      "  <!-- it's a subset -->\n"
      "  <!ENTITY me \"a > b, <c>, ]\">\n"
      "  <?note in the subset?>\n"
      "]>\n"
      "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>T &amp; t</title></head>\n"
      "<body class='a \"b\"' id=\"c>d\"><!-- a - note - > --><p>na\xC3\xAFve&nbsp;<i>x</i> \"quoted\" 'text'"
      "<![CDATA[a < b ]] > ]]></p><img src=\"i.jpg\" alt=\"\"/><br /><?pi here ? > ?></body></html>\n";
  for (const std::size_t pieceBytes : std::initializer_list<std::size_t>{1, 2, 3, 7, 64, 1024}) {
    const Kept kept = Shorten(document, 200, pieceBytes);
    EXPECT_EQ(kept.document, document) << pieceBytes;
    EXPECT_EQ(kept.shortened, 0u) << pieceBytes;
  }
}

TEST(XmlTokenLimiter, EndsALongCommentAtTheLimit) {
  const std::string document = "<a><!--" + std::string(500, 'c') + "--><b/></a>";
  const Kept kept = Shorten(document, 64);
  EXPECT_EQ(kept.document, "<a><!--" + std::string(60, 'c') + "--><b/></a>");
  EXPECT_EQ(kept.shortened, 1u);

  // A "-" that is the last byte before the limit becomes the first of the
  // two that end the comment, since a comment cannot hold "--".
  const std::string dash = "<a><!--" + std::string(59, 'c') + "-" + std::string(500, 'd') + "--><b/></a>";
  EXPECT_EQ(Shorten(dash, 64).document, "<a><!--" + std::string(59, 'c') + "--><b/></a>");

  // A comment of single "-" and other characters in turn, which never gives
  // the limiter two bytes in a row to remove.
  std::string dashes = "<a><!--";
  for (int i = 0; i < 500; ++i) {
    dashes += "- ";
  }
  dashes += "--></a>";
  const Kept few = Shorten(dashes, 64);
  EXPECT_LE(few.document.size(), 64 + XmlTokenLimiter::kMostBytesOver + 7);
  EXPECT_EQ(Parse(few.document).status, XmlStatus::kOk) << few.document;

  // A comment that ends exactly at the limit is whole.
  const std::string exact = "<a><!--" + std::string(57, 'c') + "--></a>";
  EXPECT_EQ(Shorten(exact, 64).document, exact);
  EXPECT_EQ(Shorten(exact, 64).shortened, 0u);
}

TEST(XmlTokenLimiter, EndsALongProcessingInstructionAtTheLimit) {
  const std::string document = "<a><?note " + std::string(500, 'c') + "?><b/></a>";
  const Kept kept = Shorten(document, 64);
  EXPECT_EQ(kept.document, "<a><?note " + std::string(57, 'c') + "?><b/></a>");
  EXPECT_EQ(kept.shortened, 1u);

  // A "?" that is the last byte before the limit ends the instruction.
  const std::string mark = "<a><?note " + std::string(56, 'c') + "?" + std::string(500, 'd') + "?><b/></a>";
  EXPECT_EQ(Shorten(mark, 64).document, "<a><?note " + std::string(56, 'c') + "?><b/></a>");

  // An instruction of nothing but "?".
  const std::string marks = "<a><?note " + std::string(500, '?') + "?></a>";
  const Kept few = Shorten(marks, 64);
  EXPECT_LE(few.document.size(), 64 + XmlTokenLimiter::kMostBytesOver + 7);
  EXPECT_EQ(Parse(few.document).status, XmlStatus::kOk) << few.document;
}

TEST(XmlTokenLimiter, LeavesTheXmlDeclarationWhole) {
  // The parser rejects a declaration cut short, so the document's first
  // token passes whole if it is a processing instruction.
  const std::string declaration = "<?xml version=\"1.0\"" + std::string(200, ' ') + "encoding=\"utf-8\"?>";
  const std::string instruction = "<?note " + std::string(500, 'c') + "?>";
  const std::string rest = declaration + instruction + "<a/>";
  const std::string restKept = declaration + "<?note " + std::string(57, 'c') + "?><a/>";
  for (const std::string_view mark : {"", "\xEF\xBB\xBF"}) {
    const Kept kept = Shorten(std::string(mark).append(rest), 64);
    EXPECT_EQ(kept.document, std::string(mark).append(restKept));
    EXPECT_EQ(kept.shortened, 1u);
    EXPECT_EQ(Parse(kept.document).status, XmlStatus::kOk);
  }
}

TEST(XmlTokenLimiter, CutsALongValueAndKeepsTheAttributesAfterIt) {
  // With a limit of 300 bytes for a tag, a value has 100.
  const std::string document = "<p><img alt=\"" + std::string(500, 'a') + "\" title='" + std::string(500, 't') +
                               "' src=\"picture.jpg\"/>text</p>";
  const Kept kept = Shorten(document, 300);
  EXPECT_EQ(kept.document, "<p><img alt=\"" + std::string(100, 'a') + "\" title='" + std::string(100, 't') +
                               "' src=\"picture.jpg\"/>text</p>");
  EXPECT_EQ(kept.shortened, 1u);

  // The other kind of quotation mark, and a ">" or a "<", do not end a value.
  const std::string marks = "<p a=\"" + std::string(98, 'a') + "'>" + std::string(500, '<') + "\" b='x'>text</p>";
  EXPECT_EQ(Shorten(marks, 300).document, "<p a=\"" + std::string(98, 'a') + "'>\" b='x'>text</p>");
}

TEST(XmlTokenLimiter, CountsATagThatLosesOnlyWhiteSpace) {
  // The limiter keeps a name at any length, and the byte that ends it. The
  // rest of the white space after a name that reaches the limit is all that
  // the tag loses.
  const std::string name(70, 'n');
  for (const std::string_view end : {">", "/>"}) {
    const Kept kept = Shorten("<" + name + " \r\n\t" + std::string(end) + "<a  />", 64);
    EXPECT_EQ(kept.document, "<" + name + " " + std::string(end) + "<a  />") << end;
    EXPECT_EQ(kept.shortened, 1u) << end;
  }
}

TEST(XmlTokenLimiter, DropsTheAttributesThatFollowATagsLimit) {
  std::string attributes;
  for (int i = 0; i < 40; ++i) {
    attributes += " a" + std::to_string(i) + "=\"" + std::string(20, 'v') + "\"";
  }
  // Ten attributes of 26 bytes, and thirty of 27.
  const std::string kept = attributes.substr(0, 1070 - (29 * 27));
  ASSERT_TRUE(kept.ends_with(" a10=\"" + std::string(20, 'v') + "\""));
  const std::string empty = Shorten("<a><img" + attributes + " />text</a>", 290).document;
  EXPECT_EQ(empty, "<a><img" + kept + "/>text</a>");
  const std::string open = Shorten("<a><div" + attributes + "\n>text</div></a>", 290).document;
  EXPECT_EQ(open, "<a><div" + kept + ">text</div></a>");
  EXPECT_EQ(Shorten("<a><div" + attributes + ">text</div></a>", 290).shortened, 1u);

  // Quotation marks, "/" and ">" in the values of the dropped attributes end
  // nothing. The tag is 81 bytes long at the end of `e`, and its limit is 90.
  const std::string start = "<a><b c=\"" + std::string(30, 'c') + "\" d=\"" + std::string(30, 'd') + "\" e=\"e>'/\"";
  const std::string rest = " f='\"/>' h=\"'/>\"/>text</a>";
  EXPECT_EQ(Shorten(start + " g=\"1234\"" + rest, 90).document, start + " g=\"1234\"/>text</a>");
  // White space that the limit follows stays.
  EXPECT_EQ(Shorten(start + " g=\"123\"" + rest, 90).document, start + " g=\"123\" />text</a>");
  // An attribute whose name the limit falls in keeps its name, with no value.
  EXPECT_EQ(Shorten(start + " g=\"12\"" + rest, 90).document, start + " g=\"12\" f=''/>text</a>");
}

TEST(XmlTokenLimiter, NeverCutsInsideACharacterOrAReference) {
  // The limit of 100 bytes for a value falls inside each of these in turn.
  for (const std::string_view item :
       {"\xC3\xA9", "\xE2\x80\x94", "\xF0\x9F\x98\x80", "&amp;", "&#x1F600;", "&eacute;"}) {
    for (std::size_t before = 100 - item.size(); before <= 100; ++before) {
      const std::string document =
          "<p a=\"" + std::string(before, 'a') + std::string(item) + std::string(300, 'z') + "\" b=\"b\">text</p>";
      const std::string kept = Shorten(document, 300).document;
      const bool whole = before + 1 <= 100;
      EXPECT_EQ(kept, "<p a=\"" + std::string(before, 'a') + (whole ? std::string(item) : std::string()) +
                          std::string(whole ? 100 - std::min<std::size_t>(100, before + item.size()) : 0, 'z') +
                          "\" b=\"b\">text</p>")
          << item << " after " << before;
    }
  }
  // The same in a comment, whose limit is the token's.
  const std::string comment = "<a><!--" + std::string(59, 'c') + "\xE2\x80\x94" + std::string(300, 'z') + "--></a>";
  EXPECT_EQ(Shorten(comment, 64).document, "<a><!--" + std::string(59, 'c') + "\xE2\x80\x94--></a>");

  // Bytes that continue no character, as in ISO-8859-1: the limiter keeps at
  // most three of them past the limit.
  const std::string latin = "<a><!--" + std::string(500, '\xA9') + "--></a>";
  EXPECT_EQ(Shorten(latin, 64).document, "<a><!--" + std::string(63, '\xA9') + "--></a>");
  // Something after "&" that is too long to be a reference.
  const std::string endless = "<p a=\"" + std::string(99, 'a') + "&" + std::string(500, 'n') + "\">text</p>";
  EXPECT_LE(Shorten(endless, 300).document.size(), 6 + 100 + XmlTokenLimiter::kMostBytesOver + 10);
}

TEST(XmlTokenLimiter, LeavesTextAndCdataOfAnyLength) {
  const std::string document = "<a>" + std::string(5'000, 't') + "<![CDATA[" + std::string(5'000, ']') + "<!-- -->]]>" +
                               std::string(5'000, '>') + "</a>";
  for (const std::size_t pieceBytes : std::initializer_list<std::size_t>{1, 1000, 1024}) {
    const Kept kept = Shorten(document, 64, pieceBytes);
    EXPECT_EQ(kept.document, document);
    EXPECT_EQ(kept.shortened, 0u);
  }
}

TEST(XmlTokenLimiter, FindsTheTokensAfterADoctypeWithASubset) {
  // Quotation marks, "<", ">" and "]" in the subset's strings and comments do
  // not hide the comment after it, and the limiter shortens a comment and an
  // instruction inside the subset too.
  const std::string subset = "<!DOCTYPE a SYSTEM \"a>.dtd\" [\n<!-- it's \" [ a ]> subset " + std::string(200, 's') +
                             " -->\n<!ENTITY b \"]><!-- '\">\n<!ENTITY c '\"]]>'>\n<?note " + std::string(200, 'n') +
                             "?>\n]  >\n";
  const std::string document = subset + "<a b=\"it's\"><!--" + std::string(200, 'c') + "-->text</a>";
  const Kept kept = Shorten(document, 64);
  EXPECT_EQ(kept.document, "<!DOCTYPE a SYSTEM \"a>.dtd\" [\n<!-- it's \" [ a ]> subset " + std::string(38, 's') +
                               "-->\n<!ENTITY b \"]><!-- '\">\n<!ENTITY c '\"]]>'>\n<?note " + std::string(57, 'n') +
                               "?>\n]  >\n<a b=\"it's\"><!--" + std::string(60, 'c') + "-->text</a>");
  EXPECT_EQ(kept.shortened, 3u);
  ExpectSameButShorter(Parse(document), Parse(kept.document), "a subset");
}

TEST(XmlTokenLimiter, PassesAUtf16DocumentUnchanged) {
  const std::string ascii = "<a><!--" + std::string(500, 'c') + "--></a>";
  std::string low;   // The low byte of each character first.
  std::string high;  // The high byte first.
  for (const char ch : ascii) {
    low += ch;
    low += '\0';
    high += '\0';
    high += ch;
  }
  for (const std::string& document : {low, high, std::string("\xFF\xFE") + low, std::string("\xFE\xFF") + high}) {
    for (const std::size_t pieceBytes : std::initializer_list<std::size_t>{1, 2, 1024}) {
      const Kept kept = Shorten(document, 64, pieceBytes);
      EXPECT_EQ(kept.document, document);
      EXPECT_EQ(kept.shortened, 0u);
    }
  }
  // UTF-8's byte order mark is not UTF-16's.
  EXPECT_EQ(Shorten("\xEF\xBB\xBF" + ascii, 64).shortened, 1u);
}

TEST(XmlTokenLimiter, RaisesALimitThatIsTooLow) {
  XmlTokenLimiter limiter;
  limiter.Begin(0);
  EXPECT_EQ(limiter.MostTokenBytes(), XmlTokenLimiter::kLeastTokenBytes);
  limiter.Begin(3'000);
  EXPECT_EQ(limiter.MostTokenBytes(), 3'000u);
  EXPECT_EQ(limiter.MostValueBytes(), 1'000u);
}

std::size_t Draw(std::mt19937& random, std::size_t below) { return static_cast<std::size_t>(random()) % below; }

// Text of `length` bytes drawn from `pieces`.
std::string Drawn(std::mt19937& random, std::size_t length, std::span<const std::string_view> pieces) {
  std::string text;
  while (text.size() < length) {
    text += pieces[Draw(random, pieces.size())];
  }
  return text;
}

// A well-formed document with tokens of every kind, some of them long.
std::string DrawnDocument(std::mt19937& random) {
  static constexpr std::string_view kValue[] = {
      "a",   "b c", "\xC3\xA9", "\xE2\x80\x94", "\xF0\x9F\x98\x80", "&amp;", "&#65;", "&lt;", ">", "/", "--", "?>",
      "]]>", "=",   "\n"};
  static constexpr std::string_view kComment[] = {"a",  " ", "- ", "\xE2\x80\x94", "<b c='d'>", "?>", "]]>",
                                                  "\"", "'", "-x"};
  static constexpr std::string_view kInstruction[] = {"a", " ", "?", "--", "\xC3\xA9", "<b>", "\"", "'", "? >"};
  static constexpr std::string_view kText[] = {"text ", "\xC3\xA9", "&amp;", "\"", "'", ">", "] ", "-- ", "?"};
  std::string document = "<?xml version=\"1.0\"?>\n";
  if (Draw(random, 2) == 0) {
    document += "<!DOCTYPE r [\n<!-- " + Drawn(random, Draw(random, 200), kComment) + " -->\n<!ENTITY e \"" +
                Drawn(random, Draw(random, 40), std::span<const std::string_view>(kComment).first(5)) + "\">\n]>\n";
  }
  document += "<r>";
  const std::size_t items = 1 + Draw(random, 12);
  for (std::size_t i = 0; i < items; ++i) {
    const std::size_t kind = Draw(random, 6);
    const std::size_t length = Draw(random, 2) == 0 ? Draw(random, 40) : Draw(random, 700);
    if (kind == 0) {
      document += "<!--" + Drawn(random, length, kComment) + " -->";
    } else if (kind == 1) {
      document += "<?note " + Drawn(random, length, kInstruction) + " ?>";
    } else if (kind == 2) {
      document += "<![CDATA[" + Drawn(random, length, kText) + "]]>";
    } else if (kind == 3) {
      document += Drawn(random, length, kText);
    } else {
      document += "<e";
      const std::size_t attributes = Draw(random, 8);
      for (std::size_t a = 0; a < attributes; ++a) {
        const char quote = Draw(random, 2) == 0 ? '"' : '\'';
        const std::size_t valueLength = Draw(random, 3) == 0 ? Draw(random, 400) : Draw(random, 30);
        std::string value = Drawn(random, valueLength, kValue);
        std::erase(value, quote);
        document += std::string(Draw(random, 2) == 0 ? " " : "\n  ") + "a" + std::to_string(a) + "=" + quote;
        document += value;
        document += quote;
      }
      document += kind == 4 ? "/>" : " >inside</e>";
    }
  }
  return document + "</r>\n";
}

TEST(XmlTokenLimiter, KeepsADocumentWellFormedWithTheSameTagsAndText) {
  std::mt19937 random(20261208);  // NOLINT(bugprone-random-generator-seed): the same run every time.
  std::uint32_t shortened = 0;
  for (int round = 0; round < 400; ++round) {
    const std::string document = DrawnDocument(random);
    const Report whole = Parse(document);
    for (const std::size_t most : std::initializer_list<std::size_t>{64, 100, 300}) {
      const std::string what = "round " + std::to_string(round) + ", limit " + std::to_string(most);
      const Kept kept = Shorten(document, most);
      ExpectSameButShorter(whole, Parse(kept.document), what);
      shortened += kept.shortened;
      // The bytes kept do not depend on how the document arrives.
      for (const std::size_t pieceBytes : std::initializer_list<std::size_t>{1, 5, 333}) {
        const Kept pieces = Shorten(document, most, pieceBytes);
        ASSERT_EQ(pieces.document, kept.document) << what << ", in pieces of " << pieceBytes;
        ASSERT_EQ(pieces.shortened, kept.shortened) << what << ", in pieces of " << pieceBytes;
      }
      if (::testing::Test::HasFailure()) {
        FAIL() << what << ":\n" << document << "\nkept:\n" << kept.document;
      }
    }
  }
  EXPECT_GT(shortened, 1'000u);
}

// The longest token in a document that the limiter has shortened: from each
// "<" outside a comment, an instruction or a value to its ">".
std::size_t LongestTagOrComment(std::string_view document) {
  std::size_t longest = 0;
  std::size_t at = 0;
  while ((at = document.find('<', at)) != std::string_view::npos) {
    std::size_t end = 0;
    if (document.substr(at, 4) == "<!--") {
      end = document.find("-->", at + 4) + 3;
    } else if (document.substr(at, 2) == "<?") {
      end = document.find("?>", at + 2) + 2;
    } else if (document.substr(at, 9) == "<![CDATA[") {
      at = document.find("]]>", at) + 3;
      continue;
    } else {
      end = at + 1;
      char quote = '\0';
      while (document[end] != '>' || quote != '\0') {
        if (quote == '\0' && (document[end] == '"' || document[end] == '\'')) {
          quote = document[end];
        } else if (document[end] == quote) {
          quote = '\0';
        }
        ++end;
      }
      ++end;
    }
    longest = std::max(longest, end - at);
    at = end;
  }
  return longest;
}

TEST(XmlTokenLimiter, KeepsEveryShortenedTokenNearTheLimit) {
  std::mt19937 random(8);  // NOLINT(bugprone-random-generator-seed): the same run every time.
  for (int round = 0; round < 200; ++round) {
    std::string document = DrawnDocument(random);
    // Without the DOCTYPE, whose declarations the limiter does not shorten.
    if (const std::size_t subset = document.find("]>\n<r>"); subset != std::string::npos) {
      document.erase(0, subset + 3);
    }
    for (const std::size_t most : std::initializer_list<std::size_t>{64, 100, 300}) {
      const std::string kept = Shorten(document, most).document;
      // An attribute's name and its "=" may follow the limit: "\n  a7=" here.
      ASSERT_LE(LongestTagOrComment(kept), most + XmlTokenLimiter::kMostBytesOver + 6)
          << "round " << round << ", limit " << most << ":\n"
          << kept;
    }
  }
}

}  // namespace
