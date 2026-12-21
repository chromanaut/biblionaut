#include "epub/xml_repair.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using bn::epub::XmlRepairer;

// What the repairer writes for a document, and how many mistakes it repaired.
struct Written {
  std::string text;
  std::uint32_t repairs = 0;
};

// The document that the repairer writes for `text`, read `piece` bytes at a
// time and written `out` bytes at a time.
Written Repair(std::string_view text, std::size_t piece = XmlRepairer::kInputBytes, std::size_t out = 1024) {
  std::vector<std::uint8_t> memory(XmlRepairer::kMemoryBytes);
  XmlRepairer repairer;
  repairer.Begin(memory);
  Written written;
  std::vector<std::uint8_t> buffer(out);
  std::size_t at = 0;
  for (int calls = 0; calls < 1000000 && !repairer.Finished(); ++calls) {
    const std::span<std::uint8_t> room = repairer.Room();
    if (!room.empty()) {
      const std::size_t count = std::min({room.size(), piece, text.size() - at});
      std::copy_n(text.data() + at, count, room.data());
      at += count;
      repairer.Received(count);
    }
    const std::size_t made = repairer.Write(buffer);
    EXPECT_LE(made, buffer.size());
    written.text.append(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(made));
  }
  EXPECT_TRUE(repairer.Finished()) << text;
  written.repairs = repairer.Repairs();
  return written;
}

std::string Repaired(std::string_view text) { return Repair(text).text; }

// A document of XHTML with `body` as its body's content.
std::string Page(std::string_view body) { return "<html><body>" + std::string(body) + "</body></html>"; }

TEST(XmlRepairer, PassesADocumentThatIsXmlByteForByte) {
  const std::vector<std::string> documents = {
      "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.1//EN\" "
      "\"http://www.w3.org/TR/xhtml11/DTD/xhtml11.dtd\">\n<html xmlns=\"http://www.w3.org/1999/xhtml\"><head>"
      "<title>A &amp; B</title><link rel=\"stylesheet\" href=\"a.css\"/></head><body><p class='x' "
      "id=\"y\">One&nbsp;&#160;&#x2014;two<br/>three<br></br>four<img src=\"a.png\" alt=\"&lt;a&gt;\">\n</img>"
      "</p><!-- a comment - with a dash --><![CDATA[ <not> & tags ]]><?pi data?></body></html>\n<!-- after -->\n",
      "<!DOCTYPE html><html><body><p>caf\xC3\xA9 \xE2\x80\x94 \xF0\x9F\x98\x80</p></body></html>",
      "<!DOCTYPE doc [<!ENTITY me \"mine\"><!-- ] > --><!ATTLIST p a CDATA \"]\">]><doc><p>&me;</p></doc>",
      "<?xml version='1.0' encoding='ISO-8859-1'?><p>caf\xE9 \x93q\x94</p>",
      "\xEF\xBB\xBF<p a='1' b=\"2\" c = '3'/>",
      "<P><Br/>x</P>",
      "<html><body><meta name=\"a\" content=\"b\">  </meta><col span=\"2\"></col><!----></body></html>",
  };
  for (const std::string& document : documents) {
    const Written written = Repair(document);
    EXPECT_EQ(written.text, document);
    EXPECT_EQ(written.repairs, 0U) << document;
  }
}

TEST(XmlRepairer, PassesLongTokensAndReferencesBetweenBracketsByteForByte) {
  const std::string space(2 * XmlRepairer::kInputBytes, ' ');
  const std::string zeros(2 * XmlRepairer::kInputBytes, '0');
  const std::string name(2 * XmlRepairer::kInputBytes, 'n');
  const std::vector<std::string> documents = {
      Page("<p>before<br>\n </br" + space + ">after</p>"),
      "<?xml version='1." + zeros + "' encoding='ISO-8859-1'?><p>caf\xE9</p>",
      "<?xml version='1.0'" + space + "encoding" + space + "=" + space + "'ISO-8859-1'?><p>caf\xE9</p>",
      "<p a='&#x" + zeros + "41;'>&#" + zeros + "65;</p>",
      "<!DOCTYPE p [<!ENTITY " + name + " 'x'>]><p>&" + name + ";</p>",
      "<p>]]&amp;> ]&#93;]> ]]&gt;></p>",
  };
  for (const std::string& document : documents) {
    for (const std::size_t piece : {std::size_t{1}, XmlRepairer::kInputBytes}) {
      const Written written = Repair(document, piece, piece);
      EXPECT_EQ(written.text, document);
      EXPECT_EQ(written.repairs, 0U);
    }
  }
}

TEST(XmlRepairer, ClosesTheElementsInsideOneThatAnEndTagClosesOutOfTurn) {
  // A tag closed out of turn closes the elements inside its element first.
  EXPECT_EQ(Repaired(Page("<p><b>x<i>y</b>z</i></p>")), Page("<p><b>x<i>y</i></b>z</p>"));
  EXPECT_EQ(Repaired(Page("<ul><li>a<li>b</ul>")), Page("<ul><li>a<li>b</li></li></ul>"));
  // An end tag that closes nothing open is dropped.
  EXPECT_EQ(Repaired(Page("<p>x</span></p>")), Page("<p>x</p>"));
  // A name in other cases closes the element, written as the element was.
  EXPECT_EQ(Repaired(Page("<P>x</p>")), Page("<P>x</P>"));
  EXPECT_EQ(Repaired(Page("<div><P>x</div>")), Page("<div><P>x</P></div>"));
  // The nearest element written as the end tag is closes before one in other
  // cases.
  EXPECT_EQ(Repaired(Page("<b><B>x</b>")), Page("<b><B>x</B></b>"));
  EXPECT_EQ(Repair(Page("<p><b>x<i>y</b>z</i></p>")).repairs, 2U);
}

TEST(XmlRepairer, ClosesTheElementsThatAreOpenAtTheDocumentsEnd) {
  EXPECT_EQ(Repaired("<html><body><p>a<b>b"), "<html><body><p>a<b>b</b></p></body></html>");
  EXPECT_EQ(Repaired("<html><body><p>a\n"), "<html><body><p>a\n</p></body></html>");
  EXPECT_EQ(Repair("<html><body><p>a").repairs, 3U);
  // Something unfinished at the end is written as text first.
  EXPECT_EQ(Repaired("<html><p>a<"), "<html><p>a&lt;</p></html>");
  EXPECT_EQ(Repaired("<html><p>a&b"), "<html><p>a&amp;b</p></html>");
  EXPECT_EQ(Repaired("<html><p>a</p"), "<html><p>a&lt;/p</p></html>");
  EXPECT_EQ(Repaired("<html><p>a<br>"), "<html><p>a<br/></p></html>");
  // Inside a tag, nothing is closed.
  EXPECT_EQ(Repaired("<html><p a=\"x"), "<html><p a=\"x");
}

TEST(XmlRepairer, MakesAnEmptyElementOfHtmlEmptyWhereNoEndTagFollowsIt) {
  EXPECT_EQ(Repaired(Page("<p>a<br>b</p>")), Page("<p>a<br/>b</p>"));
  EXPECT_EQ(Repaired(Page("<p>a<BR>b<hr\n>c</p>")), Page("<p>a<BR/>b<hr\n/>c</p>"));
  EXPECT_EQ(Repaired(Page("<img src=\"a.png\" alt=\"\"><p>x</p>")), Page("<img src=\"a.png\" alt=\"\"/><p>x</p>"));
  // White space after it stays where it was, and an end tag of its own after
  // nothing but white space leaves it as it was.
  EXPECT_EQ(Repaired(Page("<br>\n  <p>x</p>")), Page("<br/>\n  <p>x</p>"));
  EXPECT_EQ(Repaired(Page("<br>\n  </br>")), Page("<br>\n  </br>"));
  // An end tag after the repairer has closed the element is dropped, however
  // much white space it has before its ">".
  const std::string gap(100, ' ');
  EXPECT_EQ(Repaired(Page("<br>" + gap + "</br" + gap + ">after")), Page("<br/>" + gap + "after"));
  // Its content comes after it, and its end tag is dropped then.
  EXPECT_EQ(Repaired(Page("<br>text</br>")), Page("<br/>text"));
  // Before another end tag, a comment, or the end.
  EXPECT_EQ(Repaired(Page("<p>a<br></p>")), Page("<p>a<br/></p>"));
  EXPECT_EQ(Repaired(Page("<br><!-- c -->")), Page("<br/><!-- c -->"));
  EXPECT_EQ(Repaired("<html><head><meta charset=utf-8><link rel=stylesheet href=a.css></head></html>"),
            "<html><head><meta charset=\"utf-8\"/><link rel=\"stylesheet\" href=\"a.css\"/></head></html>");
  // An element that HTML does not define as empty is left open.
  EXPECT_EQ(Repaired(Page("<p>a<span>b</p>")), Page("<p>a<span>b</span></p>"));
}

TEST(XmlRepairer, WritesAnHtmlNameAsANumberWhereTheDocumentNamesNoDtd) {
  EXPECT_EQ(Repaired("<!DOCTYPE html><p>a&nbsp;b&mdash;c&hellip;</p>"),
            "<!DOCTYPE html><p>a&#160;b&#8212;c&#8230;</p>");
  EXPECT_EQ(Repaired("<p a=\"x&eacute;\">&copy;</p>"), "<p a=\"x&#233;\">&#169;</p>");
  // A name that HTML does not define is written as text.
  EXPECT_EQ(Repaired("<p>&foo;</p>"), "<p>&amp;foo;</p>");
  // The five that every document has pass.
  EXPECT_EQ(Repaired("<p>&amp;&lt;&gt;&quot;&apos;</p>"), "<p>&amp;&lt;&gt;&quot;&apos;</p>");
  // A document that names a DTD, or declares entities of its own, keeps them.
  const std::string external = "<!DOCTYPE html SYSTEM \"x.dtd\"><p>&nbsp;&foo;</p>";
  EXPECT_EQ(Repaired(external), external);
  const std::string declared = "<!DOCTYPE p [<!ENTITY foo \"f\">]><p>&foo;&nbsp;</p>";
  EXPECT_EQ(Repaired(declared), declared);
}

TEST(XmlRepairer, ChecksTheCharacterEvenAfterPassingLeadingZeros) {
  const std::string zeros(200, '0');
  const Written result = Repair("<p>&#" + zeros + "0; &#x" + zeros + "D800; &#" + zeros + "65</p>", 1, 1);
  EXPECT_EQ(result.repairs, 3U);
  EXPECT_NE(result.text.find("65533;"), std::string::npos);
  EXPECT_NE(result.text.find("FFFD;"), std::string::npos);
  EXPECT_TRUE(result.text.ends_with("&#" + zeros + "65;</p>"));
  // A number with more digits than any character has is U+FFFD, with its ";"
  // or without.
  const std::string nines(50, '9');
  const std::string effs(50, 'F');
  EXPECT_EQ(Repaired("<p>a &#" + nines + " b &#" + nines + "; c &#x" + effs + "</p>"),
            "<p>a &#xFFFD; b &#xFFFD; c &#xFFFD;</p>");
}

TEST(XmlRepairer, WritesAnAmpersandOrALessThanThatBeginsNothing) {
  EXPECT_EQ(Repaired("<p>AT&T &amp; a&b=c & d&</p>"), "<p>AT&amp;T &amp; a&amp;b=c &amp; d&amp;</p>");
  EXPECT_EQ(Repaired("<a href=\"x?a=1&b=2\">l</a>"), "<a href=\"x?a=1&amp;b=2\">l</a>");
  EXPECT_EQ(Repaired("<p>a < b, 3<4, x<=y</p>"), "<p>a &lt; b, 3&lt;4, x&lt;=y</p>");
  EXPECT_EQ(Repaired("<p a=\"x<y\">]]> ]> ]]]></p>"), "<p a=\"x&lt;y\">]]&gt; ]> ]]]&gt;</p>");
  EXPECT_EQ(Repaired("<p>a</ b</p>"), "<p>a&lt;/ b</p>");
  // A reference to a character that XML forbids, and a number with an X.
  EXPECT_EQ(Repaired("<p>&#0;&#X41;&#150;&#xD800;&#1114112;&#xFFFE;&#;</p>"),
            "<p>&#xFFFD;&#x41;&#150;&#xFFFD;&#xFFFD;&#xFFFD;&amp;#;</p>");
}

TEST(XmlRepairer, QuotesAnAttributesValueAndGivesOneThatHasNoneAnEmptyValue) {
  EXPECT_EQ(Repaired("<td align=center valign = top>x</td>"), "<td align=\"center\" valign = \"top\">x</td>");
  EXPECT_EQ(Repaired("<td nowrap>x</td>"), "<td nowrap=\"\">x</td>");
  EXPECT_EQ(Repaired("<td nowrap class='a'>x</td>"), "<td nowrap =\"\" class='a'>x</td>");
  EXPECT_EQ(Repaired("<td a='1'b=\"2\">x</td>"), "<td a='1' b=\"2\">x</td>");
  EXPECT_EQ(Repaired("<td a=x\"y&z>x</td>"), "<td a=\"x&quot;y&amp;z\">x</td>");
  EXPECT_EQ(Repaired("<td a=>x</td>"), "<td a=\"\">x</td>");
  // Only the last slash in "/>" ends an unquoted value.
  EXPECT_EQ(Repair("<img src=images/cover.png/>", 1, 1).text, "<img src=\"images/cover.png\"/>");
  EXPECT_EQ(Repaired("<a href=https://example.org/ id=x/>"), "<a href=\"https://example.org/\" id=\"x\"/>");
  EXPECT_EQ(Repaired("<a href=dir/"), "<a href=\"dir/");
  // A "/" that does not end the tag is dropped.
  EXPECT_EQ(Repaired("<td / a='1'>x</td>"), "<td  a='1'>x</td>");
}

TEST(XmlRepairer, PutsASpaceBetweenTwoDashesInAComment) {
  EXPECT_EQ(Repaired("<p><!-- a -- b --->x</p>"), "<p><!-- a - - b - -->x</p>");
}

TEST(XmlRepairer, DropsWhatFollowsTheRootElementButCommentsAndWhiteSpace) {
  EXPECT_EQ(Repaired("<html><body/></html>\n<!-- c --><?pi?>\ntrailing<p>x</p>"),
            "<html><body/></html>\n<!-- c --><?pi?>\n");
  EXPECT_EQ(Repaired("<html></html><html><p>x</p></html>"), "<html></html>");
  EXPECT_EQ(Repaired("<html></html></html>"), "<html></html>");
  EXPECT_EQ(Repaired("<p/>a"), "<p/>");
}

TEST(XmlRepairer, DropsControlCharactersAndReplacesWhatIsNotUtf8) {
  EXPECT_EQ(Repaired("<p a=\"\x01x\">a\x0C\x1B b\tc</p>"), "<p a=\"x\">a b\tc</p>");
  // A byte that begins nothing, a character cut short, a form longer than
  // needed, a surrogate, a code past U+10FFFF, and U+FFFF.
  const std::string replacement = "\xEF\xBF\xBD";
  std::string twelve;
  for (int count = 0; count < 10; ++count) {
    twelve += replacement;
  }
  const Written written = Repair("<p>\x80\xC3(\xC0\xAF\xED\xA0\x80\xF4\x90\x80\x80\xEF\xBF\xBF</p>");
  EXPECT_EQ(written.text, "<p>" + replacement + replacement + "(" + twelve + "</p>");
  EXPECT_EQ(written.repairs, 12U);
  EXPECT_EQ(Repaired("<p>a\xE2\x80"), "<p>a" + replacement + "</p>");
  // Forms longer than needed among other text, each byte of which is replaced.
  EXPECT_EQ(Repaired("<p>a\xE0\x80\xAF b\xF0\x80\x80\xAF</p>"), "<p>a" + replacement + replacement + replacement +
                                                                    " b" + replacement + replacement + replacement +
                                                                    replacement + "</p>");
  // In ISO-8859-1 every byte from 0x80 up is a character.
  const std::string latin = "<?xml version=\"1.0\" encoding=\"iso-8859-1\"?><p>\xC3(\xFF</p>";
  EXPECT_EQ(Repaired(latin), latin);
}

TEST(XmlRepairer, ClosesACommentACdataSectionOrAnInstructionLeftOpenAtTheEnd) {
  EXPECT_EQ(Repaired("<p><!-- a"), "<p><!-- a--></p>");
  EXPECT_EQ(Repaired("<p><!-- a -"), "<p><!-- a - --></p>");
  EXPECT_EQ(Repaired("<p><![CDATA[x]"), "<p><![CDATA[x]]]></p>");
  EXPECT_EQ(Repaired("<p><?pi x"), "<p><?pi x?></p>");
}

TEST(XmlRepairer, PassesADocumentInUtf16AndOneOfOneByteUnchanged) {
  const std::string little("\xFF\xFE<\0p\0>\0&\0<\0/\0x\0>\0", 18);
  EXPECT_EQ(Repaired(little), little);
  const std::string big("\0<\0p\0>\0&", 8);
  EXPECT_EQ(Repaired(big), big);
  EXPECT_EQ(Repaired("<"), "<");
  EXPECT_EQ(Repaired("x"), "x");
  EXPECT_EQ(Repaired(""), "");
}

TEST(XmlRepairer, ClosesNoElementWhoseNameItDidNotKeep) {
  // The repairer keeps the names of the 64 outermost elements: an end tag
  // inside those passes as it is, and closes the innermost.
  std::string deep = "<html>";
  std::string closed;
  for (std::size_t level = 1; level < XmlRepairer::kMostOpen; ++level) {
    deep += "<d>";
    closed += "</d>";
  }
  closed += "</html>";
  EXPECT_EQ(Repaired(deep + "<b>x</i>"), deep + "<b>x</i>" + closed);
  // Deeper still, it closes nothing at the end.
  EXPECT_EQ(Repaired(deep + "<d><b>x</i>"), deep + "<d><b>x</i>");
  // Nor an element whose name is longer than it keeps.
  const std::string longName(XmlRepairer::kMostName + 1, 'n');
  EXPECT_EQ(Repaired("<html><" + longName + ">x</i>"), "<html><" + longName + ">x</i></html>");
}

// Returns one of `sides` numbers from 0, as a size: the type that the dice
// return has the width of a size on one computer and not on another.
std::size_t Roll(std::mt19937& dice, std::size_t sides) { return dice() % sides; }

// A document with mistakes of every kind, and with markup that has none.
std::string Broken(std::mt19937& dice) {
  const std::vector<std::string> pieces = {
      "<p>",
      "</p>",
      "<b>",
      "</b>",
      "<i>",
      "</i>",
      "<br>",
      "<br/>",
      "</br>",
      "text ",
      "AT&T ",
      "&nbsp;",
      "&amp;",
      "a < b ",
      "]]>",
      "&#0;",
      "\x0C",
      "\xC3(",
      "\xE2\x80",
      "<!-- a -- b -->",
      "<td align=center nowrap>",
      "</td>",
      "<img src=a.png>",
      "<![CDATA[x]]>",
      "<?pi?>",
      "\n",
      "caf\xC3\xA9 ",
  };
  std::string document = "<html><body>";
  const std::size_t count = 10 + Roll(dice, 60);
  for (std::size_t piece = 0; piece < count; ++piece) {
    document += pieces[Roll(dice, pieces.size())];
  }
  if (Roll(dice, 2) == 0) {
    document += "</body></html>";
  }
  return document;
}

TEST(XmlRepairer, HoldsAnEndTagThatFitsWhatItHoldsAndPassesALongerOne) {
  // An end tag that closes nothing open is dropped where the repairer can hold
  // all of it, "</", its name and ">", to compare.
  const std::string fits(XmlRepairer::kHoldBytes - 3, 'a');
  EXPECT_EQ(Repaired("<div><p>x</" + fits + ">y</p></div>"), "<div><p>xy</p></div>");
  // One a byte longer passes as it is, and closes the innermost element.
  const std::string longer(XmlRepairer::kHoldBytes - 2, 'a');
  EXPECT_EQ(Repaired("<div><p>x</" + longer + ">y</p></div>"), "<div><p>x</" + longer + ">y</div>");
}

TEST(XmlRepairer, WritesTheSameWhateverPiecesItReadsAndWritesTheDocumentIn) {
  std::mt19937 dice(20261220);  // NOLINT(bugprone-random-generator-seed)
  for (int round = 0; round < 200; ++round) {
    const std::string document = Broken(dice);
    const Written whole = Repair(document);
    for (const std::size_t piece : {std::size_t{1}, std::size_t{2}, std::size_t{3}, std::size_t{7}, std::size_t{64}}) {
      for (const std::size_t out : {std::size_t{1}, std::size_t{5}, std::size_t{100}}) {
        const Written parts = Repair(document, piece, out);
        EXPECT_EQ(parts.text, whole.text) << "piece " << piece << ", out " << out << ": " << document;
        EXPECT_EQ(parts.repairs, whole.repairs);
      }
    }
  }
}

}  // namespace
