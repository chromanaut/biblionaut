#include "settings/license_texts.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace {

using bn::reader::LicenseText;

// The lines of a kept text (third_party/licenses/about).
std::vector<std::string> KeptLines(const std::filesystem::path& file) {
  std::vector<std::string> lines;
  std::ifstream in(file, std::ios::binary);
  for (std::string line; std::getline(in, line);) {
    if (line.ends_with('\r')) {
      line.pop_back();  // A checkout on Windows may add them.
    }
    lines.push_back(line);
  }
  return lines;
}

TEST(LicenseText, HoldsEveryKeptTextParagraphForParagraph) {
  std::vector<std::string> names;
  for (const auto& entry : std::filesystem::directory_iterator(BN_TEST_LICENSE_TEXTS)) {
    ASSERT_EQ(entry.path().extension(), ".txt") << entry.path();
    const std::string name = entry.path().stem().string();
    names.push_back(name);
    const std::vector<std::string> kept = KeptLines(entry.path());
    const LicenseText text = LicenseText::Named(name);
    ASSERT_EQ(text.Paragraphs(), kept.size()) << name;
    for (std::size_t index = 0; index < kept.size(); ++index) {
      ASSERT_EQ(text.ParagraphAt(index), kept[index]) << name << ", line " << index + 1;
    }
    EXPECT_EQ(text.ParagraphAt(kept.size()), "") << name;
  }
  // And no other, in alphabetical order.
  std::ranges::sort(names);
  ASSERT_EQ(LicenseText::Count(), names.size());
  for (std::size_t index = 0; index < names.size(); ++index) {
    EXPECT_EQ(LicenseText::NameAt(index), names[index]);
  }
  EXPECT_EQ(LicenseText::NameAt(names.size()), "");
  EXPECT_GT(names.size(), 15U);
}

TEST(LicenseText, KeepsTextsInTheFormThatADeviceShows) {
  for (std::size_t at = 0; at < LicenseText::Count(); ++at) {
    const std::string_view name = LicenseText::NameAt(at);
    const LicenseText text = LicenseText::Named(name);
    ASSERT_GT(text.Paragraphs(), 0U) << name;
    // A text begins and ends with words, and has one empty line between two parts.
    EXPECT_FALSE(text.ParagraphAt(0).empty()) << name;
    EXPECT_FALSE(text.ParagraphAt(text.Paragraphs() - 1).empty()) << name;
    for (std::size_t index = 0; index < text.Paragraphs(); ++index) {
      const std::string_view paragraph = text.ParagraphAt(index);
      EXPECT_FALSE(paragraph.empty() && text.ParagraphAt(index + 1).empty()) << name << ", line " << index + 1;
      // One space between two words, none around the paragraph, and no tab or
      // other control character.
      EXPECT_FALSE(paragraph.starts_with(' ') || paragraph.ends_with(' ')) << name << ": " << paragraph;
      EXPECT_EQ(paragraph.find("  "), std::string_view::npos) << name << ": " << paragraph;
      EXPECT_TRUE(std::ranges::none_of(paragraph, [](char byte) { return byte >= 0 && byte < ' '; }))
          << name << ": " << paragraph;
    }
  }
}

TEST(LicenseText, SharesTheParagraphsThatTwoTextsHaveAlike) {
  // Both are the MIT License, under different copyright lines.
  const LicenseText expat = LicenseText::Named("expat");
  const LicenseText freeink = LicenseText::Named("freeink");
  std::set<const char*> shared;
  for (std::size_t index = 0; index < expat.Paragraphs(); ++index) {
    shared.insert(expat.ParagraphAt(index).data());
  }
  std::size_t alike = 0;
  for (std::size_t index = 0; index < freeink.Paragraphs(); ++index) {
    const std::string_view paragraph = freeink.ParagraphAt(index);
    alike += !paragraph.empty() && shared.contains(paragraph.data()) ? 1U : 0U;
  }
  EXPECT_GE(alike, 3U);
}

TEST(LicenseText, HasNoParagraphsUnderANameThatTheBuildLacks) {
  EXPECT_EQ(LicenseText::Named("no-such-text").Paragraphs(), 0U);
  EXPECT_EQ(LicenseText::Named("").Paragraphs(), 0U);
  EXPECT_EQ(LicenseText::Named("apache").Paragraphs(), 0U);
  EXPECT_EQ(LicenseText().Paragraphs(), 0U);
  EXPECT_EQ(LicenseText().ParagraphAt(0), "");
  EXPECT_GT(LicenseText::Named("apache-2.0").Paragraphs(), 50U);
}

}  // namespace
