#include "settings/about.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "draw/font.h"
#include "font_image.h"
#include "settings/license_texts.h"
#include "settings/version.h"
#include "ui/menu.h"

namespace {

using bn::draw::FontImage;
using bn::draw::FontStatus;
using bn::reader::AboutDevice;
using bn::reader::AboutLicense;
using bn::reader::AboutTextAt;
using bn::reader::Acknowledgement;
using bn::reader::Acknowledgements;
using bn::test::EmptyFace;
using bn::test::FontImageBytes;
using bn::test::WithLines;

// An entry of THIRD_PARTY.md: its heading, license, and "Shipped in firmware"
// line.
struct Entry {
  std::string heading;
  std::string license;
  std::string shipped;
};

std::vector<Entry> ThirdParty() {
  constexpr std::string_view kHeading = "### ";
  constexpr std::string_view kLicense = "- **License**: ";
  constexpr std::string_view kShipped = "- **Shipped in firmware**: ";
  std::vector<Entry> entries;
  std::ifstream file(BN_TEST_THIRD_PARTY);
  for (std::string line; std::getline(file, line);) {
    if (line.starts_with(kHeading)) {
      entries.push_back({.heading = line.substr(kHeading.size()), .license = {}, .shipped = {}});
    } else if (line.starts_with(kLicense) && !entries.empty()) {
      entries.back().license = line.substr(kLicense.size());
    } else if (line.starts_with(kShipped) && !entries.empty()) {
      entries.back().shipped = line.substr(kShipped.size());
    }
  }
  return entries;
}

// Returns whether the entry is a licensed project that ships. Published
// methods, standards, and documents without a license do not count.
bool Licensed(const Entry& entry) {
  return entry.shipped.starts_with("Yes") && !entry.license.starts_with("A published") &&
         !entry.license.ends_with("states no license.");
}

TEST(About, CreditsEveryLicensedProjectThatShips) {
  const std::vector<Entry> entries = ThirdParty();
  ASSERT_GT(entries.size(), 30U);
  std::size_t licensed = 0;
  for (const Entry& entry : entries) {
    if (!Licensed(entry)) {
      continue;
    }
    ++licensed;
    EXPECT_TRUE(std::ranges::any_of(
        Acknowledgements(), [&entry](const Acknowledgement& work) { return entry.heading.contains(work.name); }))
        << entry.heading << " has no row in settings/src/about.cpp";
  }
  EXPECT_GT(licensed, 15U);
}

TEST(About, CreditsOnlyProjectsInThirdPartyAndWithTheSameLicense) {
  const std::vector<Entry> entries = ThirdParty();
  for (const Acknowledgement& work : Acknowledgements()) {
    if (work.name == "papyrix-reader") {
      continue;  // The SDK's X3 entry covers it.
    }
    const auto entry = std::ranges::find_if(
        entries, [&work](const Entry& one) { return Licensed(one) && one.heading.contains(work.name); });
    ASSERT_NE(entry, entries.end()) << work.name;
    if (work.license.empty()) {
      continue;
    }
    // Compare only the first word, such as MIT, because the row shortens the
    // name of the license. "Free" is for TeX's patterns, whose license has no
    // name.
    const std::string_view license = work.license.substr(0, work.license.find(' '));
    if (license != "Free") {
      EXPECT_TRUE(entry->license.contains(license)) << work.name << ": " << entry->license;
    }
  }
}

// A project is included if any of its entries ships as "linked" or as a
// "table".
TEST(About, IncludesExactlyTheProjectsWhoseCodeOrTablesShip) {
  const std::vector<Entry> entries = ThirdParty();
  std::size_t learnedFrom = 0;
  for (const Acknowledgement& work : Acknowledgements()) {
    if (work.name == "papyrix-reader") {
      EXPECT_FALSE(work.license.empty());  // The SDK's X3 tables include one of its tables.
      continue;
    }
    const bool included = std::ranges::any_of(entries, [&work](const Entry& entry) {
      return Licensed(entry) && entry.heading.contains(work.name) &&
             (entry.shipped.contains("linked") || entry.shipped.contains("table"));
    });
    EXPECT_EQ(!work.license.empty(), included) << work.name;
    learnedFrom += included ? 0 : 1;
  }
  EXPECT_GT(learnedFrom, 4U);
}

TEST(About, PutsEachGroupUnderItsOwnHeading) {
  // A list without the rows for the device, and a list with them.
  for (const AboutDevice& device :
       {AboutDevice{}, AboutDevice{.name = "Xteink X4", .serialNumber = "00:00:5E:00:53:01"}}) {
    const std::size_t credits = bn::reader::AboutCount(device) - Acknowledgements().size();
    std::vector<std::string> headings;
    for (std::size_t index = 0; index < bn::reader::AboutCount(device); ++index) {
      const std::string heading = bn::reader::AboutHeadingAt(device, index).text;
      EXPECT_EQ(bn::reader::AboutItemAt(device, index).heading, !heading.empty()) << index;
      if (!heading.empty()) {
        headings.push_back(heading + ": " + AboutTextAt(device, index).label);
      }
      // Only the rows under the first heading show a license.
      if (index >= credits) {
        const Acknowledgement& work = Acknowledgements()[index - credits];
        EXPECT_EQ(headings.size(), work.license.empty() ? 2U : 1U) << work.name;
        const std::string license = work.license.empty() ? "" : ". " + std::string(work.license);
        EXPECT_EQ(AboutTextAt(device, index).second, std::string(work.use) + license);
      }
    }
    EXPECT_EQ(headings, (std::vector<std::string>{"Included in Biblionaut: ESP-IDF", "With thanks to: CrossPoint"}));
  }
}

// Returns the names of the license texts of a credit.
std::vector<std::string> TextsOf(const Acknowledgement& work) {
  std::vector<std::string> names;
  std::string_view rest = work.texts;
  while (!rest.empty()) {
    const std::size_t space = std::min(rest.find(' '), rest.size());
    names.emplace_back(rest.substr(0, space));
    rest.remove_prefix(std::min(space + 1, rest.size()));
  }
  return names;
}

TEST(About, HasALicenseTextForTheRowOfEachIncludedProjectAndForNoOther) {
  for (const AboutDevice& device :
       {AboutDevice{}, AboutDevice{.name = "Xteink X4", .serialNumber = "00:00:5E:00:53:01"}}) {
    const std::size_t count = bn::reader::AboutCount(device);
    const std::size_t credits = count - Acknowledgements().size();
    std::size_t opened = 0;
    for (std::size_t index = 0; index < count; ++index) {
      const std::optional<std::size_t> credit = bn::reader::AboutLicenseAt(device, index);
      const bool included = index >= credits && !Acknowledgements()[index - credits].license.empty();
      ASSERT_EQ(credit.has_value(), included) << AboutTextAt(device, index).label;
      // The row itself is plain text, with nothing at its right.
      EXPECT_EQ(AboutTextAt(device, index).value, "") << index;
      if (credit) {
        EXPECT_EQ(*credit, index - credits);
        ++opened;
      }
    }
    EXPECT_GT(opened, 15U);
    EXPECT_FALSE(bn::reader::AboutLicenseAt(device, count).has_value());
  }
}

TEST(About, NamesForEachIncludedProjectTextsThatTheBuildHasAndUsesThemAll) {
  std::set<std::string> used;
  for (const Acknowledgement& work : Acknowledgements()) {
    const std::vector<std::string> names = TextsOf(work);
    EXPECT_EQ(names.empty(), work.license.empty()) << work.name;
    EXPECT_LE(names.size(), AboutLicense::kMostTexts) << work.name;
    for (const std::string& name : names) {
      EXPECT_GT(bn::reader::LicenseText::Named(name).Paragraphs(), 0U) << work.name << ": " << name;
      used.insert(name);
    }
    // Only a project with texts can have `after`.
    EXPECT_TRUE(work.after.empty() || !names.empty()) << work.name;
  }
  for (std::size_t index = 0; index < bn::reader::LicenseText::Count(); ++index) {
    const std::string name(bn::reader::LicenseText::NameAt(index));
    EXPECT_TRUE(used.contains(name)) << name << " is the license text of no row in settings/src/about.cpp";
  }
}

TEST(About, ShowsACreditsTextsInOrderWithAnEmptyLineBetweenTwoAndItsNoteLast) {
  for (const Acknowledgement& work : Acknowledgements()) {
    const AboutLicense license(work);
    EXPECT_EQ(license.Title(), work.name);
    std::vector<std::string> expected;
    for (const std::string& name : TextsOf(work)) {
      if (!expected.empty()) {
        expected.emplace_back();
      }
      const bn::reader::LicenseText text = bn::reader::LicenseText::Named(name);
      for (std::size_t index = 0; index < text.Paragraphs(); ++index) {
        expected.emplace_back(text.ParagraphAt(index));
      }
    }
    if (!work.after.empty()) {
      expected.emplace_back();
      expected.emplace_back(work.after);
    }
    ASSERT_EQ(license.Paragraphs(), expected.size()) << work.name;
    for (std::size_t index = 0; index < expected.size(); ++index) {
      ASSERT_EQ(license.ParagraphAt(index), expected[index]) << work.name << ", paragraph " << index;
    }
    EXPECT_EQ(license.ParagraphAt(expected.size()), "") << work.name;
  }
  // At least one credit has two texts, and picolibc's has `after`.
  const auto has = [](std::string_view name) {
    return std::ranges::find_if(Acknowledgements(), [name](const Acknowledgement& work) { return work.name == name; });
  };
  ASSERT_NE(has("RISC-V headers"), Acknowledgements().end());
  EXPECT_EQ(TextsOf(*has("RISC-V headers")).size(), 2U);
  ASSERT_NE(has("picolibc"), Acknowledgements().end());
  EXPECT_TRUE(has("picolibc")->after.contains("biblionaut-notices.txt"));
  EXPECT_EQ(AboutLicense().Paragraphs(), 0U);
  EXPECT_EQ(AboutLicense().ParagraphAt(0), "");
}

// Returns the rows above the credits, each with the text of all its lines.
std::vector<std::string> OwnRows(const AboutDevice& device) {
  std::vector<std::string> rows;
  for (std::size_t index = 0; index < bn::reader::AboutCount(device) - Acknowledgements().size(); ++index) {
    const bn::ui::MenuText text = AboutTextAt(device, index);
    std::string row = text.label + " / " + text.second;
    if (!text.third.empty()) {
      row += " / " + text.third;
    }
    rows.push_back(row);
  }
  return rows;
}

TEST(About, ShowsTheDeviceItsSerialNumberAndItsFontsAfterTheBuild) {
  // The smallest and the largest size are not the first.
  const std::vector<std::uint8_t> plain =
      FontImageBytes({EmptyFace(0, 0, 26), EmptyFace(0, 0, 38), EmptyFace(1, 0, 22)});
  FontImage fonts;
  ASSERT_EQ(fonts.Open(plain), FontStatus::kOk);
  const AboutDevice device{.name = "Eegoread A4 Lite", .serialNumber = "00:00:5E:00:53:01", .fonts = &fonts};
  EXPECT_EQ(OwnRows(device),
            (std::vector<std::string>{std::string("Version / ") + bn::reader::Release(),
                                      std::string("Commit / ") + bn::reader::Commit(), "Device / Eegoread A4 Lite",
                                      "Serial number / 00:00:5E:00:53:01", "Fonts / 22 to 38 pixels"}));

  // An image with one size and the checksum that bn-font writes.
  const std::vector<std::uint8_t> summed = WithLines(FontImageBytes({EmptyFace(0, 0, 30)}), {}, 0x0A2B3C4DU);
  ASSERT_EQ(fonts.Open(summed), FontStatus::kOk);
  EXPECT_EQ(OwnRows(device).back(), "Fonts / 30 pixels / ID 0A2B3C4D");
}

TEST(About, LeavesOutWhatTheDeviceDoesNotReport) {
  EXPECT_EQ(OwnRows({}).size(), 2U);
  EXPECT_EQ(OwnRows({.name = "Xteink X4", .serialNumber = {}}).back(), "Device / Xteink X4");
  EXPECT_EQ(OwnRows({.name = {}, .serialNumber = "00:00:5E:00:53:01"}).back(), "Serial number / 00:00:5E:00:53:01");
  const FontImage closed;
  EXPECT_EQ(OwnRows({.name = {}, .serialNumber = {}, .fonts = &closed}).size(), 2U);
}

TEST(About, FitsEveryLineOnEveryDevice) {
  // The number of characters that fit in a line on the A4, in Noto. No other
  // device has room for fewer.
  constexpr std::size_t kMostCharacters = 38;
  for (std::size_t index = 0; index < bn::reader::AboutCount({}); ++index) {
    const bn::ui::MenuText text = AboutTextAt({}, index);
    EXPECT_LE(text.label.size(), kMostCharacters) << text.label;
    EXPECT_LE(text.second.size(), kMostCharacters) << text.second;
    EXPECT_LE(text.third.size(), kMostCharacters) << text.third;
  }
}

TEST(About, DeclaresExactlyTheLinesThatEachRowHas) {
  const std::vector<std::uint8_t> image = WithLines(FontImageBytes({EmptyFace(0, 0, 30)}), {}, 1U);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(image), FontStatus::kOk);
  for (const AboutDevice& device :
       {AboutDevice{}, AboutDevice{.name = "Xteink X4", .serialNumber = "00:00:5E:00:53:01", .fonts = &fonts}}) {
    const std::size_t count = bn::reader::AboutCount(device);
    for (std::size_t index = 0; index < count; ++index) {
      const bn::ui::MenuItem item = bn::reader::AboutItemAt(device, index);
      const bn::ui::MenuText text = AboutTextAt(device, index);
      EXPECT_EQ(item.kind, bn::ui::MenuItem::Kind::kText);
      EXPECT_FALSE(text.label.empty()) << index;
      EXPECT_TRUE(text.labelBold) << text.label;
      EXPECT_EQ(item.second, !text.second.empty()) << text.label;
      EXPECT_EQ(item.third, !text.third.empty()) << text.label;
      // Every credit has three lines.
      EXPECT_TRUE(item.third || index < count - Acknowledgements().size()) << text.label;
    }
    // A row past the end is empty.
    EXPECT_TRUE(AboutTextAt(device, count).label.empty());
  }
}

TEST(Version, IsTheReleaseAndTheCommit) {
  const std::string version = bn::reader::Version();
  const std::string commit = bn::reader::Commit();
  const std::string hash = commit.substr(0, commit.find(','));
  EXPECT_FALSE(hash.empty());
  EXPECT_EQ(version, bn::reader::Release() + ("+" + hash) + (hash == commit ? "" : ".changed"));
  // A crash report keeps at most 39 characters (core/crash.h).
  EXPECT_LT(version.size(), 40U);
}

}  // namespace
