#include "draw/svg_declarations.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <iterator>
#include <random>
#include <string>
#include <string_view>

#include "draw/svg_sheet.h"

namespace {

using bn::draw::SvgDeclaration;
using bn::draw::SvgDeclarationReader;
using bn::draw::SvgSheetReader;
using bn::draw::SvgSheetToken;

constexpr std::size_t kLongestName = SvgDeclarationReader::kLongestName;
constexpr std::size_t kLongestValue = SvgDeclarationReader::kLongestValue;

std::string Written(std::string_view name, std::string_view value) {
  return "{" + std::string(name) + "=" + std::string(value) + "}";
}

// Returns the declarations in the text of a `style` attribute.
std::string Read(std::string_view text) {
  std::string said;
  SvgDeclarationReader reader;
  SvgDeclarationReader::Room room;
  SvgDeclaration read;
  const auto say = [&] { said += read.tooLong ? "{too long}" : Written(read.name, read.value); };
  for (const char c : text) {
    if (reader.Take(c, room, read)) {
      say();
    }
  }
  if (reader.Finish(room, read)) {
    say();
  }
  return said;
}

TEST(SvgDeclarations, EndAtASemicolonOrAtTheEndOfTheText) {
  EXPECT_EQ(Read("fill:red;stroke:blue"), "{fill=red}{stroke=blue}");
  EXPECT_EQ(Read(" FILL : Red  !important ;;\n\tstroke-width\t:\t1 2 ; "), "{fill=Red  !important}{stroke-width=1 2}");
  EXPECT_EQ(Read("fill:"), "{fill=}");
  EXPECT_EQ(Read(""), "");
}

TEST(SvgDeclarations, LeaveOutWhatIsNotADeclaration) {
  EXPECT_EQ(Read("fill;stroke:red"), "{stroke=red}");
  EXPECT_EQ(Read("fill stroke:red;opacity:1"), "{opacity=1}");
  EXPECT_EQ(Read(":red;opacity:1;fill"), "{opacity=1}");
}

TEST(SvgDeclarations, LeaveOutOneWithABlockAndGoOnAfterTheBlock) {
  EXPECT_EQ(Read("fill:{a:b;{c}'}'}stroke:red"), "{stroke=red}");
  EXPECT_EQ(Read("g{fill:red}stroke:red;fill:x{"), "{stroke=red}");
  // An open parenthesis does not hide the block.
  EXPECT_EQ(Read("fill:rgb(1{}stroke:red"), "{stroke=red}");
}

TEST(SvgDeclarations, KeepSemicolonsAndBracesInStringsAndSemicolonsInParentheses) {
  EXPECT_EQ(Read(R"(a:"x;}\";{";b:url(c;d);e:'/*';f:g)"), R"({a="x;}\";{"}{b=url(c;d)}{e='/*'}{f=g})");
}

TEST(SvgDeclarations, CountTheParenthesesThatAreOpen) {
  EXPECT_EQ(Read("fill:a);stroke:red"), "{fill=a)}{stroke=red}");
  EXPECT_EQ(Read("fill:a(b(c;d);e);stroke:red"), "{fill=a(b(c;d);e)}{stroke=red}");
  // The value has more open parentheses than the reader can count.
  EXPECT_EQ(Read("fill:" + std::string(256, '(') + ";stroke:red"), "{too long}");
}

TEST(SvgDeclarations, TakeAQuoteBeforeTheColonAsPartOfTheName) { EXPECT_EQ(Read(R"(a"b:c;d:e)"), R"({a"b=c}{d=e})"); }

TEST(SvgDeclarations, BeginAfreshAfterTheEndOfTheText) {
  for (const std::string_view unfinished : {"fill:'red", "fill:{", "fill:red/* and", "fill", "fill:url(", "fill:/"}) {
    SvgDeclarationReader reader;
    SvgDeclarationReader::Room room;
    SvgDeclaration read;
    for (const char c : unfinished) {
      EXPECT_FALSE(reader.Take(c, room, read)) << unfinished;
    }
    static_cast<void>(reader.Finish(room, read));
    EXPECT_TRUE(reader.AtTopLevel()) << unfinished;
    for (const char c : std::string_view("stroke:red")) {
      EXPECT_FALSE(reader.Take(c, room, read)) << unfinished;
    }
    ASSERT_TRUE(reader.Take(';', room, read)) << unfinished;
    EXPECT_EQ(Written(read.name, read.value), "{stroke=red}") << unfinished;
  }
}

TEST(SvgDeclarations, SeparateTheWordsOnTheTwoSidesOfAComment) {
  EXPECT_EQ(Read("display:inline/* ; */flex;/**/fill/**/:/**/red/**/;stroke:a/b//c/"),
            "{display=inline flex}{fill=red}{stroke=a/b//c/}");
  EXPECT_EQ(Read("stroke/***/:/* **/blue"), "{stroke=blue}");
  EXPECT_EQ(Read("fi/**/ll:red;fill:blue/* the end"), "{fill=blue}");
}

TEST(SvgDeclarations, ReportOneThatIsTooLongAndReadTheRest) {
  const std::string name(kLongestName, 'n');
  const std::string value(kLongestValue, 'v');
  EXPECT_EQ(Read(name + ":" + value), Written(name, value));
  EXPECT_EQ(Read(name + "n:1;fill:red"), "{too long}{fill=red}");
  EXPECT_EQ(Read("fill:" + value + "v;fill:red"), "{too long}{fill=red}");
  // A comment after a value does not count toward the value's length.
  EXPECT_EQ(Read("fill:" + value + "/**/;"), Written("fill", value));
}

// Returns the declarations in `text` up to the `}` that would end a rule.
// Without that `}`, the last declaration is not complete.
std::string ReadUpToABrace(std::string_view text) {
  std::string said;
  SvgDeclarationReader reader;
  SvgDeclarationReader::Room room;
  SvgDeclaration read;
  for (const char c : text) {
    const bool last = c == '}' && reader.AtTopLevel();
    if (last ? reader.Finish(room, read) : reader.Take(c, room, read)) {
      said += Written(read.name, read.value);
    }
    if (last) {
      break;
    }
  }
  return said;
}

// Returns the declarations of a style sheet's rule, with `text` after its `{`.
std::string ReadInARule(std::string_view text) {
  const std::string sheet = ".a{" + std::string(text);
  std::string said;
  SvgSheetReader reader;
  for (std::string_view rest = sheet;;) {
    SvgSheetToken token;
    rest.remove_prefix(reader.Next(rest, token));
    if (token.kind == SvgSheetToken::Kind::kDeclaration) {
      said += Written(token.property, token.value);
    } else if (token.kind != SvgSheetToken::Kind::kSelector) {
      return said;
    }
  }
}

TEST(SvgDeclarations, MeanTheSameInAStyleAttributeAndInARule) {
  constexpr std::string_view kParts[] = {"fill", ":",  ";",  " ",     "red",       "'",    "\"", "\\",
                                         "/*",   "*/", "(",  ")",     "{",         "}",    "{}", "/",
                                         "'}'",  "*",  "\n", "fill:", "x:a/**/b;", "y: c;"};
  std::mt19937 random(11);  // NOLINT(bugprone-random-generator-seed): the same texts on every run.
  std::size_t withDeclarations = 0;
  for (int round = 0; round < 5000; ++round) {
    std::string text;
    const std::size_t parts = random() % 30;
    for (std::size_t part = 0; part < parts; ++part) {
      text += kParts[random() % std::size(kParts)];
    }
    const std::string inARule = ReadInARule(text);
    EXPECT_EQ(ReadUpToABrace(text), inARule) << text;
    withDeclarations += inARule.empty() ? 0 : 1;
  }
  EXPECT_GT(withDeclarations, 1000U);
}

}  // namespace
