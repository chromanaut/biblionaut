#include "draw/svg_tags.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace {

using bn::draw::SvgTagReader;
using bn::draw::SvgTagStatus;
using bn::draw::SvgTagToken;
using Kind = bn::draw::SvgTagToken::Kind;

// Returns a random generator that yields the same numbers on every run, so that
// a failure is reproducible.
std::mt19937 Repeatable(std::uint32_t seed) { return std::mt19937(seed); }

// The result of reading a document with an SvgTagReader.
struct Reading {
  // Every token that the tag reader returned, as text: `<a b="c">` for an
  // element and its attributes, `/>` for the end of an empty element, `{text}`
  // for text, and `</a>` for an element's end. Read() joins the pieces of a
  // value or of a run of text.
  std::string said;
  SvgTagStatus status = SvgTagStatus::kOk;
  std::uint32_t errorOffset = 0;
  std::uint32_t unknownEntities = 0;
  std::size_t calls = 0;
};

// Reads `document`, passing it to the tag reader `piece` bytes at a time.
Reading Read(std::string_view document, std::size_t piece = SIZE_MAX) {
  Reading reading;
  SvgTagReader reader;
  bool inValue = false;
  bool inText = false;
  const auto close = [&reading, &inValue, &inText]() {
    if (inValue) {
      reading.said += '"';
    }
    if (inText) {
      reading.said += '}';
    }
    inValue = false;
    inText = false;
  };
  for (std::size_t at = 0; at < document.size();) {
    std::string_view bytes = document.substr(at, piece);
    at += bytes.size();
    while (!bytes.empty()) {
      SvgTagToken token;
      const std::size_t taken = reader.Next(bytes, token);
      ++reading.calls;
      EXPECT_LE(taken, bytes.size());
      if (token.kind == Kind::kNone) {
        EXPECT_EQ(taken, bytes.size());
      }
      if (token.ofInput) {
        EXPECT_EQ(token.text.data() + token.text.size(), bytes.data() + taken);
      }
      bytes.remove_prefix(std::min(taken, bytes.size()));
      switch (token.kind) {
        case Kind::kNone:
          break;
        case Kind::kOpen:
          close();
          reading.said += "<" + std::string(token.text);
          break;
        case Kind::kAttribute:
          close();
          reading.said += " " + std::string(token.text) + "=";
          break;
        case Kind::kValue:
          if (!inValue) {
            reading.said += '"';
            inValue = true;
          }
          reading.said += token.text;
          break;
        case Kind::kOpened:
          close();
          reading.said += token.empty ? "/>" : ">";
          break;
        case Kind::kClose:
          close();
          reading.said += "</" + std::string(token.text) + ">";
          break;
        case Kind::kText:
          if (!inText) {
            reading.said += '{';
            inText = true;
          }
          reading.said += token.text;
          break;
      }
    }
  }
  close();
  reading.status = reader.Finish();
  reading.errorOffset = reader.ErrorOffset();
  reading.unknownEntities = reader.UnknownEntities();
  return reading;
}

std::string Said(std::string_view document) {
  const Reading reading = Read(document);
  EXPECT_EQ(reading.status, SvgTagStatus::kOk) << document;
  return reading.said;
}

TEST(SvgTags, ReportsElementsAttributesAndText) {
  EXPECT_EQ(Said("<svg width=\"10\"><g><rect x='1' y=\"2\"/>hello</g></svg>"),
            "<svg width=\"10\"><g><rect x=\"1\" y=\"2\"/>{hello}</g></svg>");
  // A tag may contain white space, including line ends.
  EXPECT_EQ(Said("<a\n  b = \"1\"\tc\r\n=\n'2'  >\n</a  >"), "<a b=\"1\" c=\"2\">{\n}</a>");
  // A value may contain the other kind of quote, and `>`.
  EXPECT_EQ(Said("<a b=\"it's\" c='say \"x > y\"'/>"), "<a b=\"it's\" c=\"say \"x > y\"\"/>");
  // Names with a prefix, digits, hyphens, periods, and characters beyond ASCII.
  EXPECT_EQ(Said("<svg:path xlink:href='#a' stroke-width='1' a.b_c9='x'/>"),
            "<svg:path xlink:href=\"#a\" stroke-width=\"1\" a.b_c9=\"x\"/>");
  EXPECT_EQ(Said("<\xC3\xA9l\xC3\xA9ment \xC3\xA0='1'/>"), "<\xC3\xA9l\xC3\xA9ment \xC3\xA0=\"1\"/>");
  // An attribute with an empty value, and an attribute without a value.
  EXPECT_EQ(Said("<a b='' c d='1'/>"), "<a b= c= d=\"1\"/>");
  // Text before, between, and after elements. The file begins with a BOM.
  EXPECT_EQ(Said("\xEF\xBB\xBF <a>one<b/>two</a>\n"), "{\xEF\xBB\xBF }<a>{one}<b/>{two}</a>{\n}");
}

TEST(SvgTags, ReportsTheSameTokensHoweverTheBytesAreSplit) {
  const std::string_view document =
      "<?xml version=\"1.0\"?>\n<!DOCTYPE svg PUBLIC \"-//W3C//DTD SVG 1.1//EN\" \"x.dtd\" [ <!ENTITY a \"b>c\"> ]>\n"
      "<!-- a comment -- with > and <tags/> in it -->\n"
      "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox='0 0 10 10'>\n"
      "  <style><![CDATA[ .a > .b { fill: red } ]] ]]]></style>\n"
      "  <path d=\"M0 0L5 5&#32;10 0z\" fill=\"&quot;&amp;&lt;&gt;&apos;\" title='&unknown;a&b;&#x41;'/>\n"
      "  <text>caf&#233; &amp; t&#xE9;&#x20AC;&#x1F600; & more</text>\n"
      "</svg>\n";
  const Reading whole = Read(document);
  ASSERT_EQ(whole.status, SvgTagStatus::kOk);
  EXPECT_EQ(whole.said,
            "{\n\n\n}<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 10 10\">{\n  }"
            "<style>{ .a > .b { fill: red } ]] ]}</style>{\n  }"
            "<path d=\"M0 0L5 5 10 0z\" fill=\"\"&<>'\" title=\"aA\"/>{\n  }"
            "<text>{caf\xC3\xA9 & t\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80 & more}</text>{\n}</svg>{\n}");
  EXPECT_EQ(whole.unknownEntities, 2u);
  for (const std::size_t piece : {std::size_t{1}, std::size_t{2}, std::size_t{3}, std::size_t{7}, std::size_t{64}}) {
    const Reading cut = Read(document, piece);
    EXPECT_EQ(cut.said, whole.said) << piece;
    EXPECT_EQ(cut.status, SvgTagStatus::kOk) << piece;
    EXPECT_EQ(cut.unknownEntities, 2u) << piece;
  }
}

TEST(SvgTags, ReadsTheFiveEntitiesAndCharactersByNumber) {
  EXPECT_EQ(Said("<a b='&lt;&gt;&amp;&quot;&apos;'>&lt;&gt;&amp;&quot;&apos;</a>"), "<a b=\"<>&\"'\">{<>&\"'}</a>");
  // Decimal and hexadecimal references to characters of one, two, three, and
  // four bytes in UTF-8.
  EXPECT_EQ(Said("<a b='&#65;&#x42;&#X43;&#233;&#x20AC;&#x1F600;&#x10FFFF;'/>"),
            "<a b=\"ABC\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80\xF4\x8F\xBF\xBF\"/>");
  // The last character of each length, and the first character of the next
  // length.
  EXPECT_EQ(Said("<a b='&#x7F;&#x80;&#x7FF;&#x800;&#xFFFF;&#x10000;'/>"),
            "<a b=\"\x7F\xC2\x80\xDF\xBF\xE0\xA0\x80\xEF\xBF\xBF\xF0\x90\x80\x80\"/>");
}

TEST(SvgTags, ExpandsAnUnknownEntityToNothing) {
  // An entity that a document type could declare, references that are not valid,
  // and numbers that are not characters: zero, UTF-16 surrogates, and numbers
  // above the last character.
  for (const std::string_view entity :
       {"&ns_svg;", "&#0;", "&#xD800;", "&#xDFFF;", "&#x110000;", "&#99999999;", "&#;", "&#x;", "&#12a;", "&;"}) {
    const Reading reading = Read("<a b='x" + std::string(entity) + "y'>p" + std::string(entity) + "q</a>");
    EXPECT_EQ(reading.status, SvgTagStatus::kOk) << entity;
    EXPECT_EQ(reading.said, "<a b=\"xy\">{pq}</a>") << entity;
    EXPECT_EQ(reading.unknownEntities, 2u) << entity;
  }
}

TEST(SvgTags, KeepsAnAmpersandThatBeginsNoEntity) {
  EXPECT_EQ(Said("<a b='fish & chips' c='a&&b' d='x&y z'>R&D, &c. &</a>"),
            "<a b=\"fish & chips\" c=\"a&&b\" d=\"x&y z\">{R&D, &c. &}</a>");
  // The text after the `&` is too long to be an entity's name.
  EXPECT_EQ(Said("<a b='&abcdefghijklmnop;'/>"), "<a b=\"&abcdefghijklmnop;\"/>");
  // The quote that ends the value also ends the entity.
  EXPECT_EQ(Said("<a b='x&amp' c=\"&\"/>"), "<a b=\"x&amp\" c=\"&\"/>");
  EXPECT_EQ(Read("<a b='&amp' c=\"&\"/>").unknownEntities, 0u);
}

TEST(SvgTags, SkipsCommentsProcessingInstructionsAndADocumentType) {
  // An instruction ends at the first `?>`, even inside quotes.
  EXPECT_EQ(Said("<?xml version='1.0'?><a><?php echo '?>'; ?>x</a>"), "<a>{'; ?>x}</a>");
  EXPECT_EQ(Said("<a><?b ? > ?? >?></a>"), "<a></a>");
  EXPECT_EQ(Said("<a><!----><!-- - -- > <b/> ---></a>"), "<a></a>");
  EXPECT_EQ(Said("<!DOCTYPE svg><a/>"), "<a/>");
  // A document type has its internal declarations in square brackets. They may
  // contain `>`, inside or outside quotes.
  EXPECT_EQ(Said("<!DOCTYPE svg PUBLIC '-//W3C//DTD SVG 1.1//EN' \"svg11.dtd\" [\n"
                 "  <!ENTITY ns_svg \"http://www.w3.org/2000/svg\">\n  <!ENTITY gt2 '>>'>\n]><a/>"),
            "<a/>");
  // Quotes, brackets, and `>` mean nothing inside a comment or a processing
  // instruction between the brackets.
  EXPECT_EQ(Said("<!DOCTYPE svg [\n<!-- it's > a ] comment -- - -->\n<?b ]> isn't ? > ?>\n"
                 "<!ENTITY e \"f\">\n]><a/>"),
            "<a/>");
  // `<!-e` does not begin a comment, so the quote after it opens a value.
  EXPECT_EQ(Said("<!DOCTYPE svg [ <!ENTITY e '<!--'> <!-e ']>' > ]><a/>"), "<a/>");
  // Outside the brackets, `<!--` does not begin a comment.
  EXPECT_EQ(Said("<!DOCTYPE svg <!-- ' --> '><a/>"), "<a/>");
  const std::string_view document =
      "<!-- a --><?b c?><!DOCTYPE d [ <!-- e's --><?f g'?> <!ENTITY e 'f'> ]><g/><!-- h -->";
  for (std::size_t piece = 1; piece < 12; ++piece) {
    EXPECT_EQ(Read(document, piece).said, "<g/>") << piece;
  }
}

TEST(SvgTags, ReturnsCdataSectionsAsWritten) {
  EXPECT_EQ(Said("<style><![CDATA[a < b && c > d &amp; <e/>]]></style>"), "<style>{a < b && c > d &amp; <e/>}</style>");
  // Square brackets that do not end the CDATA section are part of its text.
  EXPECT_EQ(Said("<a><![CDATA[x]y]]z]]]]></a>"), "<a>{x]y]]z]]}</a>");
  EXPECT_EQ(Said("<a><![CDATA[]]></a>"), "<a></a>");
  EXPECT_EQ(Said("<a><![CDATA[]]]></a>"), "<a>{]}</a>");
  EXPECT_EQ(Said("<a>one<![CDATA[two]]>three</a>"), "<a>{onetwothree}</a>");
  for (std::size_t piece = 1; piece < 8; ++piece) {
    EXPECT_EQ(Read("<a><![CDATA[x]y]]z]]]]></a>", piece).said, "<a>{x]y]]z]]}</a>") << piece;
  }
}

TEST(SvgTags, TruncatesANameThatIsTooLong) {
  const std::string name(SvgTagReader::kLongestName, 'n');
  EXPECT_EQ(Said("<" + name + " " + name + "='1'></" + name + ">"), "<" + name + " " + name + "=\"1\"></" + name + ">");
  EXPECT_EQ(Said("<" + name + "X " + name + "YZ='1'></" + name + std::string(100, 'W') + ">"),
            "<" + name + " " + name + "=\"1\"></" + name + ">");
}

TEST(SvgTags, CountsTheElementsThatAreOpen) {
  SvgTagReader reader;
  SvgTagToken token;
  std::string_view bytes = "<a><b><c/></b>";
  std::uint32_t deepest = 0;
  while (!bytes.empty()) {
    bytes.remove_prefix(reader.Next(bytes, token));
    deepest = std::max(deepest, reader.Depth());
  }
  EXPECT_EQ(deepest, 2u);
  EXPECT_EQ(reader.Depth(), 1u);
  EXPECT_EQ(reader.Finish(), SvgTagStatus::kTruncated);
}

TEST(SvgTags, ReportsWhereTagsGoWrong) {
  struct Case {
    std::string_view document;
    SvgTagStatus status;
    std::uint32_t offset;
    std::string_view said;  // The tokens returned before the error.
  };
  const Case cases[] = {
      {"<a>< b/></a>", SvgTagStatus::kMalformed, 4, "<a>"},
      {"<a><1/></a>", SvgTagStatus::kMalformed, 4, "<a>"},
      {"<a b=1/>", SvgTagStatus::kMalformed, 5, "<a b="},
      {"<a \"b\"/>", SvgTagStatus::kMalformed, 3, "<a"},
      {"<a/ >", SvgTagStatus::kMalformed, 3, "<a"},
      {"<a></></a>", SvgTagStatus::kMalformed, 5, "<a>"},
      {"<a></a b></a>", SvgTagStatus::kMalformed, 7, "<a>"},
      {"<a><!-x--></a>", SvgTagStatus::kMalformed, 6, "<a>"},
      {"<a><![CDATA x]]></a>", SvgTagStatus::kMalformed, 11, "<a>"},
      {"<a></a></a>", SvgTagStatus::kUnbalanced, 10, "<a></a>"},
      {"</a>", SvgTagStatus::kUnbalanced, 3, ""},
      {"<a><b></b>", SvgTagStatus::kTruncated, 10, "<a><b></b>"},
      {"<a", SvgTagStatus::kTruncated, 2, ""},
      {"<a b", SvgTagStatus::kTruncated, 4, "<a"},
      {"<a b='c", SvgTagStatus::kTruncated, 7, "<a b=\"c\""},
      {"<a><!-- b", SvgTagStatus::kTruncated, 9, "<a>"},
      {"<a>&am", SvgTagStatus::kTruncated, 6, "<a>"},
      {"<a><![CDATA[b]]", SvgTagStatus::kTruncated, 15, "<a>{b}"},
      {"<!DOCTYPE a [", SvgTagStatus::kTruncated, 13, ""},
      {"<!DOCTYPE a [<!-- b's ]>", SvgTagStatus::kTruncated, 24, ""},
      {"<!DOCTYPE a [<?b c' ]>", SvgTagStatus::kTruncated, 22, ""},
      {"<?xml", SvgTagStatus::kTruncated, 5, ""},
  };
  for (const Case& one : cases) {
    for (const std::size_t piece : {SIZE_MAX, std::size_t{1}, std::size_t{3}}) {
      const Reading reading = Read(one.document, piece);
      EXPECT_EQ(reading.status, one.status) << one.document;
      EXPECT_EQ(reading.errorOffset, one.offset) << one.document;
      EXPECT_EQ(reading.said, one.said) << one.document;
    }
  }
  // A document without tags is not an error.
  EXPECT_EQ(Read("").status, SvgTagStatus::kOk);
  EXPECT_EQ(Read(" \n ").status, SvgTagStatus::kOk);
  EXPECT_STREQ(bn::draw::SvgTagStatusName(SvgTagStatus::kUnbalanced), "unbalanced");
}

TEST(SvgTags, AfterAFailureConsumesEverythingAndReturnsNoTokens) {
  SvgTagReader reader;
  SvgTagToken token;
  std::string_view bytes = "<a><<";
  while (!bytes.empty()) {
    bytes.remove_prefix(reader.Next(bytes, token));
  }
  ASSERT_EQ(reader.Status(), SvgTagStatus::kMalformed);
  EXPECT_EQ(reader.Next("<b c='d'/>", token), 10u);
  EXPECT_EQ(token.kind, Kind::kNone);
  EXPECT_EQ(reader.Finish(), SvgTagStatus::kMalformed);
  EXPECT_EQ(reader.ErrorOffset(), 4u);
}

TEST(SvgTags, ReturnsAgainTheEndOfAPieceTheCallerGivesBack) {
  // The caller consumes at most five bytes of each piece of a value or of text,
  // and gives the rest back.
  const std::string value = "M0 0L10 10 20 20 30 30 40 40 50 50 60 60 70 70 80 80 90 90z";
  const std::string document = "<path d='" + value + "' e='" + value + "&amp;" + value + "'>" + value + "</path><";
  // The values of both attributes, joined.
  std::string both = value;
  both += value;
  both += '&';
  both += value;
  for (const std::size_t piece : {SIZE_MAX, std::size_t{4}, std::size_t{9}}) {
    SvgTagReader reader;
    std::string values;
    std::string text;
    for (std::size_t at = 0; at < document.size();) {
      std::string_view bytes = std::string_view(document).substr(at, piece);
      at += bytes.size();
      while (!bytes.empty()) {
        SvgTagToken token;
        std::size_t taken = reader.Next(bytes, token);
        if ((token.kind == Kind::kValue || token.kind == Kind::kText) && token.ofInput && token.text.size() > 5) {
          const std::size_t back = token.text.size() - 5;
          reader.GiveBack(back);
          taken -= back;
          token.text = token.text.substr(0, 5);
        }
        (token.kind == Kind::kValue ? values : text) += token.kind == Kind::kNone ? "" : std::string(token.text);
        if (token.kind != Kind::kValue && token.kind != Kind::kText) {
          text.clear();
        }
        if (token.kind == Kind::kClose) {
          EXPECT_EQ(values, both) << piece;
        }
        bytes.remove_prefix(taken);
      }
    }
    // GiveBack() also moves the offset back, so the error's offset is right.
    EXPECT_EQ(reader.Finish(), SvgTagStatus::kTruncated);
    EXPECT_EQ(reader.ErrorOffset(), document.size()) << piece;
  }
}

TEST(SvgTags, ReportsWhereTheLastTagItBeganStarts) {
  const std::string_view document =
      "<?xml version='1.0'?>\n<a x='1'>text &amp; <b y=\"2\" z='&lt;'/><!-- <c> --><![CDATA[<e>]]><d\n></d></a>";
  // The offset of the `<` of each start tag and each end tag.
  const std::vector<std::size_t> expected = {document.find("<a"), document.find("<b"), document.find("<d"),
                                             document.find("</d"), document.find("</a")};
  for (const std::size_t piece : {SIZE_MAX, std::size_t{1}, std::size_t{2}, std::size_t{7}}) {
    SvgTagReader reader;
    std::vector<std::size_t> places;
    std::size_t taken = 0;
    for (std::size_t at = 0; at < document.size();) {
      std::string_view bytes = document.substr(at, piece);
      at += bytes.size();
      while (!bytes.empty()) {
        SvgTagToken token;
        const std::size_t used = reader.Next(bytes, token);
        taken += used;
        ASSERT_EQ(reader.Offset(), taken) << piece;
        if (token.kind == Kind::kOpen || token.kind == Kind::kClose) {
          places.push_back(reader.TagOffset());
        }
        bytes.remove_prefix(used);
      }
    }
    EXPECT_EQ(reader.Finish(), SvgTagStatus::kOk);
    EXPECT_EQ(places, expected) << piece;
  }
}

TEST(SvgTags, EndsAPieceOfAValueFromTheInputAtTheLastByteConsumed) {
  // A caller that keeps the file's bytes can find a value in them, because the
  // value ends at Offset().
  const std::string_view document = "<a id='name' other=\"x&amp;yz\"/>";
  for (const std::size_t piece : {SIZE_MAX, std::size_t{1}, std::size_t{3}}) {
    SvgTagReader reader;
    std::string found;
    for (std::size_t at = 0; at < document.size();) {
      std::string_view bytes = document.substr(at, piece);
      at += bytes.size();
      while (!bytes.empty()) {
        SvgTagToken token;
        const std::size_t used = reader.Next(bytes, token);
        if (token.kind == Kind::kValue && token.ofInput) {
          const std::size_t from = reader.Offset() - token.text.size();
          ASSERT_EQ(document.substr(from, token.text.size()), token.text) << piece;
          found += token.text;
        }
        bytes.remove_prefix(used);
      }
    }
    EXPECT_EQ(found, "namexyz") << piece;
  }
}

TEST(SvgTags, ReturnsALongValueOrTextInPiecesNoLongerThanTheLimit) {
  const std::string value(3000, '1');
  const std::string text(2000, 't');
  const std::string document = "<a d='" + value + "'>" + text + "<![CDATA[" + text + "]]></a>";
  SvgTagReader reader;
  std::string values;
  std::string texts;
  std::string_view bytes = document;
  while (!bytes.empty()) {
    SvgTagToken token;
    const std::size_t used = reader.Next(bytes, token);
    if (token.ofInput) {
      ASSERT_LE(token.text.size(), SvgTagReader::kLongestPiece);
      (token.kind == Kind::kValue ? values : texts) += token.text;
    }
    bytes.remove_prefix(used);
  }
  EXPECT_EQ(reader.Finish(), SvgTagStatus::kOk);
  EXPECT_EQ(values, value);
  EXPECT_EQ(texts, text + text);
}

TEST(SvgTags, EndsInAStatusForAnyBytes) {
  // Three quarters of the documents consist of bytes that mean something to the
  // tag reader, so that they reach its states. The rest have random bytes.
  std::mt19937 random = Repeatable(31);
  const std::string_view meaningful = "<<<>>>//==\"\"''&&;;!!--[[]]??##xX09 \n\tabcCDATA";
  std::size_t failed = 0;
  for (int i = 0; i < 20000; ++i) {
    std::string document;
    const std::size_t length = random() % 60;
    for (std::size_t at = 0; at < length; ++at) {
      document += (i % 4 == 0) ? static_cast<char>(random() % 256) : meaningful[random() % meaningful.size()];
    }
    const std::size_t piece = (i % 3 == 0) ? SIZE_MAX : 1 + (random() % 5);
    const Reading reading = Read(document, piece);
    failed += reading.status == SvgTagStatus::kOk ? 0 : 1;
    // Every call consumes a byte or returns a token, so no input makes the
    // tag reader loop forever.
    ASSERT_LE(reading.calls, (2 * document.size()) + 2) << i;
    ASSERT_LE(reading.errorOffset, document.size()) << i;
    const Reading whole = Read(document);
    ASSERT_EQ(reading.said, whole.said) << i;
    ASSERT_EQ(reading.status, whole.status) << i;
    ASSERT_EQ(reading.errorOffset, whole.errorOffset) << i;
  }
  EXPECT_GT(failed, 10000u);
}

}  // namespace
