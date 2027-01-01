#include "epub/document_names.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/byte_source.h"
#include "epub/css.h"
#include "epub/xml.h"

namespace {

using bn::epub::CssStatus;
using bn::epub::DocumentNames;
using bn::epub::XmlStatus;

std::span<const std::uint8_t> Bytes(std::string_view text) {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): characters, read as the bytes they are.
  return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

// The names of one document. The memory is not zero at first, so a test fails if
// Clear() does not clear it.
struct Names {
  explicit Names(std::string_view document, std::size_t bytes = DocumentNames::kBytes) : memory(bytes, 0xEE) {
    names.Clear();
    std::vector<std::uint8_t> parserMemory(65536);
    bn::epub::XmlParser parser(parserMemory);
    bn::core::MemoryByteSource source(Bytes(document));
    status = parser.Parse(source, names);
  }

  // Returns whether `selector`, which must be a single selector, may match.
  bool MayMatch(const std::string& selector) const {
    class Asks final : public bn::epub::CssHandler {
     public:
      explicit Asks(const DocumentNames& names) : names_(names) {}
      void OnRuleBegin() noexcept override {}
      void OnSelector(const bn::epub::CssSelector& selector) noexcept override {
        ++asked;
        may = names_.MayMatch(selector);
      }
      void OnDeclaration(const bn::epub::CssDeclaration& /*declaration*/) noexcept override {}
      void OnRuleEnd() noexcept override {}
      void OnImport(std::string_view /*url*/) noexcept override {}
      void OnDropped(bn::epub::CssDropped /*dropped*/, std::string_view /*text*/) noexcept override {}
      int asked = 0;
      bool may = false;

     private:
      const DocumentNames& names_;
    };
    Asks asks(names);
    const std::string sheet = selector + " { float: left }";
    bn::core::MemoryByteSource source(Bytes(sheet));
    bn::epub::CssReader reader;
    EXPECT_EQ(reader.Read(source, asks), CssStatus::kOk);
    EXPECT_EQ(asks.asked, 1) << selector;
    return asks.may;
  }

  std::vector<std::uint8_t> memory;
  DocumentNames names{memory};
  XmlStatus status = XmlStatus::kOk;
};

TEST(DocumentNames, KnowsTheElementsIdsAndClassesThatTheDocumentHas) {
  const Names f("<html><body><DIV class='note  small\tnote' id='First'><p class=''>One</p></DIV></body></html>");
  ASSERT_EQ(f.status, XmlStatus::kOk);
  for (const char* selector : {"p", "div", "DIV", "html", ".note", ".small", "#First", "div.note.small#First", "*",
                               "body > div.note p", "div + p", "p::first-letter"}) {
    EXPECT_TRUE(f.MayMatch(selector)) << selector;
  }
  // An id and a class match byte for byte.
  for (const char* selector : {"span", ".Note", "#first", ".notes", ".not", "#note", ".First", ".p", "note"}) {
    EXPECT_FALSE(f.MayMatch(selector)) << selector;
  }
}

TEST(DocumentNames, NeedsEveryNameOfASelectorWhereverItStands) {
  const Names f("<div><p class='a'/><i id='x'/></div>");
  EXPECT_TRUE(f.MayMatch("div > p.a + i#x"));
  EXPECT_FALSE(f.MayMatch("span p.a"));
  EXPECT_FALSE(f.MayMatch("div.b > p"));
  EXPECT_FALSE(f.MayMatch("p.a.b"));
  EXPECT_FALSE(f.MayMatch("div > p.a + i#y"));
  // MayMatch() ignores attributes and the positions of the elements.
  EXPECT_TRUE(f.MayMatch("p[title='nothing']"));
  EXPECT_TRUE(f.MayMatch("i > div"));
}

TEST(DocumentNames, KnowsAnElementByItsNameWithItsPrefix) {
  // In the cascade too, a rule for `svg` does not apply to an `svg:svg`.
  const Names f("<o:x xmlns:o='urn:o'><y/></o:x>");
  ASSERT_EQ(f.status, XmlStatus::kOk);
  EXPECT_FALSE(f.MayMatch("x"));
  EXPECT_TRUE(f.MayMatch("y"));
}

TEST(DocumentNames, KnowsNothingOfTheDocumentBeforeOnceItIsCleared) {
  Names f("<p class='a'/>");
  ASSERT_TRUE(f.MayMatch("p.a"));
  f.names.Clear();
  EXPECT_FALSE(f.MayMatch("p"));
  EXPECT_FALSE(f.MayMatch(".a"));
  EXPECT_TRUE(f.MayMatch("*"));
}

TEST(DocumentNames, SaysThatEverythingMayMatchWithoutTheMemoryItNeeds) {
  const Names f("<p/>", DocumentNames::kBytes - 1);
  EXPECT_TRUE(f.MayMatch("p"));
  EXPECT_TRUE(f.MayMatch("span.b#c"));
}

TEST(DocumentNames, MissesNoNameAndTakesFewOthersForTheDocuments) {
  // A document of a thousand classes and a thousand ids.
  std::string document = "<html>";
  for (int i = 0; i < 1000; ++i) {
    document.append("<p class='c").append(std::to_string(i)).append("' id='i").append(std::to_string(i)).append("'/>");
  }
  const Names f(document + "</html>");
  ASSERT_EQ(f.status, XmlStatus::kOk);
  int mistaken = 0;
  for (int i = 0; i < 1000; ++i) {
    ASSERT_TRUE(f.MayMatch(".c" + std::to_string(i)));
    ASSERT_TRUE(f.MayMatch("#i" + std::to_string(i)));
    mistaken += f.MayMatch(".other" + std::to_string(i)) ? 1 : 0;
    mistaken += f.MayMatch("#other" + std::to_string(i)) ? 1 : 0;
    mistaken += f.MayMatch(".i" + std::to_string(i)) ? 1 : 0;
    mistaken += f.MayMatch("#c" + std::to_string(i)) ? 1 : 0;
  }
  // For a document of 2,000 names, the filter should mistake about one name in
  // 1,500.
  EXPECT_LE(mistaken, 12);
}

}  // namespace
