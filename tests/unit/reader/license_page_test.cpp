#include "reader/license_page.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <optional>

#include "reader/about.h"
#include "ui/menu.h"

namespace {

using bn::reader::AboutDevice;
using bn::reader::Acknowledgements;
using bn::reader::LicensePage;

constexpr std::uint16_t kFirst = 0x40;

TEST(LicensePage, HasAListForEachCreditFromItsFirstNumber) {
  const LicensePage page(kFirst);
  const auto end = static_cast<std::uint16_t>(kFirst + Acknowledgements().size());
  const auto last = static_cast<std::uint16_t>(end - 1);
  EXPECT_FALSE(page.Has(0));
  EXPECT_FALSE(page.Has(kFirst - 1));
  EXPECT_TRUE(page.Has(kFirst));
  EXPECT_TRUE(page.Has(last));
  EXPECT_FALSE(page.Has(end));
  EXPECT_FALSE(page.Has(UINT16_MAX));
}

TEST(LicensePage, MakesTheRowOfEachIncludedProjectOpenItsListAndLeavesTheOthersAsTheyAre) {
  const LicensePage page(kFirst);
  for (const AboutDevice& device :
       {AboutDevice{}, AboutDevice{.name = "Xteink X4", .serialNumber = "00:00:5E:00:53:01"}}) {
    const std::size_t count = bn::reader::AboutCount(device);
    std::size_t opened = 0;
    for (std::size_t index = 0; index <= count; ++index) {
      const std::optional<std::size_t> credit = bn::reader::AboutLicenseAt(device, index);
      const bn::ui::MenuItem plain = bn::reader::AboutItemAt(device, index);
      const bn::ui::MenuItem item = page.AboutItemAt(device, index);
      const bn::ui::MenuText plainText = bn::reader::AboutTextAt(device, index);
      const bn::ui::MenuText text = page.AboutTextAt(device, index);
      // Its lines, its heading and its words are the plain row's.
      EXPECT_EQ(item.second, plain.second) << index;
      EXPECT_EQ(item.third, plain.third) << index;
      EXPECT_EQ(item.heading, plain.heading) << index;
      EXPECT_EQ(text.label, plainText.label) << index;
      EXPECT_EQ(text.second, plainText.second) << index;
      EXPECT_EQ(text.third, plainText.third) << index;
      EXPECT_EQ(text.labelBold, plainText.labelBold) << index;
      if (credit) {
        EXPECT_EQ(item.kind, bn::ui::MenuItem::Kind::kList) << text.label;
        EXPECT_EQ(item.list, kFirst + *credit) << text.label;
        EXPECT_TRUE(page.Has(item.list)) << text.label;
        EXPECT_EQ(text.value, bn::ui::MenuText::kOpens) << text.label;
        EXPECT_EQ(LicensePage::AboutVerb(device, index), "License") << text.label;
        ++opened;
      } else {
        EXPECT_EQ(item.kind, bn::ui::MenuItem::Kind::kText) << text.label;
        EXPECT_EQ(text.value, "") << text.label;
        EXPECT_EQ(LicensePage::AboutVerb(device, index), "") << text.label;
      }
    }
    EXPECT_GT(opened, 15U);
  }
}

TEST(LicensePage, ShowsTheTextOfTheListThatAPressEnteredUntilTheMenuShowsAnother) {
  LicensePage page(kFirst);
  EXPECT_EQ(page.Title(), "");
  EXPECT_EQ(page.Lines(), 0U);
  EXPECT_EQ(page.LineAt(0), "");
  // The first credit's list, and then a press that leaves the menu on it.
  page.Follow(kFirst, true);
  EXPECT_EQ(page.Title(), Acknowledgements()[0].name);
  page.Follow(kFirst, false);
  EXPECT_EQ(page.Title(), Acknowledgements()[0].name);
  // No lines until a screen has it break the text for a page.
  EXPECT_EQ(page.Lines(), 0U);
  EXPECT_FALSE(page.Cut());
  page.Follow(std::uint16_t{kFirst + 1}, true);
  EXPECT_EQ(page.Title(), Acknowledgements()[1].name);
  // Any other list, or no menu, closes the text.
  page.Follow(std::uint16_t{3}, true);
  EXPECT_EQ(page.Title(), "");
  page.Follow(kFirst, true);
  page.Follow(std::nullopt, false);
  EXPECT_EQ(page.Title(), "");
  // A list of its own that no press entered shows nothing.
  page.Follow(kFirst, false);
  EXPECT_EQ(page.Title(), "");
}

}  // namespace
