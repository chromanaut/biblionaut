#include "epub/xml_batch.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "epub/xml.h"

namespace {

using bn::epub::XmlAttributes;
using bn::epub::XmlBatch;
using Kind = XmlBatch::Kind;

// Returns an event as text, such as "(name a=b c=d", ")name", "-text", or
// "&name", with its byte offset in front.
std::string Written(const XmlBatch::Event& event) {
  constexpr std::string_view kMarks = "()-&";
  std::string out = std::to_string(event.byteOffset) + kMarks.at(static_cast<std::size_t>(event.kind));
  out += event.text;
  const XmlAttributes attributes(event);
  for (std::size_t i = 0; i < attributes.Count(); ++i) {
    out += " " + std::string(attributes.Name(i)) + "=" + std::string(attributes.Value(i));
  }
  return out;
}

std::vector<std::string> TakeAll(XmlBatch& batch) {
  std::vector<std::string> out;
  while (!batch.Empty()) {
    out.push_back(Written(batch.Take()));
  }
  return out;
}

TEST(XmlBatch, ReturnsEventsInOrderWithTheirTextAttributesAndPositions) {
  alignas(4) std::array<std::uint8_t, 512> memory{};
  XmlBatch batch;
  batch.Begin(memory);
  EXPECT_TRUE(batch.Empty());
  const std::array<const char*, 7> pairs = {"class", "one two", "id", "", "alt", "caf\xC3\xA9", nullptr};
  const std::array<const char*, 1> none = {nullptr};
  EXPECT_TRUE(batch.Add(Kind::kStart, 0, "p", pairs.data()));
  EXPECT_TRUE(batch.Add(Kind::kText, 40, "Some text", nullptr));
  EXPECT_TRUE(batch.Add(Kind::kEntity, 49, "nbsp", nullptr));
  EXPECT_TRUE(batch.Add(Kind::kStart, 55, "br", none.data()));
  EXPECT_TRUE(batch.Add(Kind::kEnd, 60, "br", nullptr));
  EXPECT_TRUE(batch.Add(Kind::kEnd, 60, "p", nullptr));
  EXPECT_FALSE(batch.Empty());
  EXPECT_EQ(TakeAll(batch), (std::vector<std::string>{"0(p class=one two id= alt=caf\xC3\xA9", "40-Some text",
                                                      "49&nbsp", "55(br", "60)br", "60)p"}));
}

TEST(XmlBatch, FindsAnAttributeOfAnEventByItsName) {
  alignas(4) std::array<std::uint8_t, 128> memory{};
  XmlBatch batch;
  batch.Begin(memory);
  const std::array<const char*, 5> pairs = {"class", "c", "id", "place", nullptr};
  ASSERT_TRUE(batch.Add(Kind::kStart, 0, "p", pairs.data()));
  const XmlAttributes attributes(batch.Take());
  std::string_view value = "unchanged";
  EXPECT_FALSE(attributes.Find("i", value));
  EXPECT_EQ(value, "unchanged");
  EXPECT_TRUE(attributes.Find("id", value));
  EXPECT_EQ(value, "place");
  EXPECT_EQ(attributes.Name(2), "");
  EXPECT_EQ(attributes.Value(2), "");
}

TEST(XmlBatch, KeepsNothingOfAnEventThatHasNoRoomAndHasAllItsRoomAgainOnceItIsEmpty) {
  alignas(4) std::array<std::uint8_t, 64> memory{};
  XmlBatch batch;
  batch.Begin(memory);
  EXPECT_EQ(batch.Room(), 64U);
  const std::string longest(52, 'x');  // The text and its record fill the memory.
  EXPECT_FALSE(batch.Add(Kind::kText, 1, longest + "x", nullptr));
  EXPECT_TRUE(batch.Empty());
  for (int round = 0; round < 3; ++round) {
    EXPECT_TRUE(batch.Add(Kind::kText, 2, longest, nullptr));
    EXPECT_EQ(batch.Room(), 0U);
    EXPECT_FALSE(batch.Add(Kind::kText, 3, "", nullptr));
    EXPECT_EQ(TakeAll(batch), std::vector<std::string>{"2-" + longest});
    EXPECT_EQ(batch.Room(), 64U);
  }
  // The next event begins at a multiple of four bytes.
  EXPECT_TRUE(batch.Add(Kind::kText, 4, "x", nullptr));
  EXPECT_EQ(batch.Room(), 48U);
  // Begin() empties the batch.
  batch.Begin(memory);
  EXPECT_TRUE(batch.Empty());
  EXPECT_EQ(batch.Room(), 64U);
  batch.Begin({});
  EXPECT_FALSE(batch.Add(Kind::kText, 0, "", nullptr));
}

TEST(XmlBatch, NamesAnElementsEndAfterItsStartHoweverItsEventsAreTaken) {
  // The end tag that follows its own start tag does not store the name again.
  alignas(4) std::array<std::uint8_t, 256> memory{};
  XmlBatch batch;
  batch.Begin(memory);
  const std::string name(40, 'n');
  ASSERT_TRUE(batch.Add(Kind::kStart, 0, name, nullptr));
  const std::size_t room = batch.Room();
  ASSERT_TRUE(batch.Add(Kind::kEnd, 1, name, nullptr));
  EXPECT_EQ(room - batch.Room(), 12U);
  EXPECT_EQ(TakeAll(batch), (std::vector<std::string>{"0(" + name, "1)" + name}));

  // The batch returned the start tag before it stored the end tag, so the end
  // tag has its own name.
  ASSERT_TRUE(batch.Add(Kind::kStart, 2, "first", nullptr));
  EXPECT_EQ(Written(batch.Take()), "2(first");
  ASSERT_TRUE(batch.Add(Kind::kEnd, 3, "first", nullptr));
  ASSERT_TRUE(batch.Add(Kind::kEnd, 4, "outer", nullptr));
  EXPECT_EQ(TakeAll(batch), (std::vector<std::string>{"3)first", "4)outer"}));
}

TEST(XmlBatch, KeepsEventsInMemoryThatBeginsAnywhere) {
  std::array<std::uint8_t, 260> memory{};
  const std::array<const char*, 3> pairs = {"a", "b", nullptr};
  for (std::size_t skip = 0; skip < 4; ++skip) {
    XmlBatch batch;
    batch.Begin(std::span<std::uint8_t>(memory).subspan(skip, 256));
    EXPECT_GE(batch.Room(), 252U) << skip;
    EXPECT_TRUE(batch.Add(Kind::kText, 5, "xyz", nullptr)) << skip;
    EXPECT_TRUE(batch.Add(Kind::kStart, 8, "p", pairs.data())) << skip;
    EXPECT_EQ(TakeAll(batch), (std::vector<std::string>{"5-xyz", "8(p a=b"})) << skip;
  }
  // Memory too small to contain a multiple of four.
  XmlBatch batch;
  batch.Begin(std::span<std::uint8_t>(memory).subspan(1, 1));
  EXPECT_FALSE(batch.Add(Kind::kText, 0, "", nullptr));
}

}  // namespace
