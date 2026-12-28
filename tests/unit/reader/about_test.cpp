#include "reader/about.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include "reader/version.h"
#include "ui/menu.h"

namespace {

using bn::reader::Acknowledgement;
using bn::reader::Acknowledgements;

// An entry of THIRD_PARTY.md: its heading, license and "Shipped in firmware" line.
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

// Whether the entry is a licensed project that ships. Published methods and
// standards do not count, and neither do documents without a license.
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
        << entry.heading << " has no row in reader/src/about.cpp";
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
    // Compare the first word, such as MIT: the row shortens the license's name.
    // The license of TeX's patterns has no name.
    const std::string_view license = work.license.substr(0, work.license.find(' '));
    if (license != "Free") {
      EXPECT_TRUE(entry->license.contains(license)) << work.name << ": " << entry->license;
    }
  }
}

// A project is included if any of its entries ships as "linked" or as a "table".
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
  std::vector<std::string> headings;
  for (std::size_t index = 0; index < bn::reader::AboutCount(); ++index) {
    const std::string heading = bn::reader::AboutHeadingAt(index).text;
    EXPECT_EQ(bn::reader::AboutItemAt(index).heading, !heading.empty()) << index;
    if (!heading.empty()) {
      headings.push_back(heading + ": " + bn::reader::AboutTextAt(index).label);
    }
    // Only the rows under the first heading show a license.
    if (index >= 2) {
      const Acknowledgement& work = Acknowledgements()[index - 2];
      EXPECT_EQ(headings.size(), work.license.empty() ? 2U : 1U) << work.name;
      const std::string license = work.license.empty() ? "" : ". " + std::string(work.license);
      EXPECT_EQ(bn::reader::AboutTextAt(index).second, std::string(work.use) + license);
    }
  }
  EXPECT_EQ(headings, (std::vector<std::string>{"Included in Biblionaut: ESP-IDF", "Learned from: CrossPoint"}));
}

TEST(About, FitsEveryLineOnEveryDevice) {
  // The A4 fits the fewest characters: this many, in Noto.
  constexpr std::size_t kMostCharacters = 38;
  for (std::size_t index = 0; index < bn::reader::AboutCount(); ++index) {
    const bn::ui::MenuText text = bn::reader::AboutTextAt(index);
    EXPECT_LE(text.label.size(), kMostCharacters) << text.label;
    EXPECT_LE(text.second.size(), kMostCharacters) << text.second;
    EXPECT_LE(text.third.size(), kMostCharacters) << text.third;
  }
}

TEST(About, ShowsTheBuildAndThenThreeLinesForEachProject) {
  const std::size_t works = Acknowledgements().size();
  ASSERT_EQ(bn::reader::AboutCount(), works + 2);
  EXPECT_EQ(bn::reader::AboutTextAt(0).second, bn::reader::Release());
  EXPECT_EQ(bn::reader::AboutTextAt(1).second, bn::reader::Commit());
  for (std::size_t index = 0; index < bn::reader::AboutCount(); ++index) {
    const bn::ui::MenuItem item = bn::reader::AboutItemAt(index);
    const bn::ui::MenuText text = bn::reader::AboutTextAt(index);
    EXPECT_EQ(item.kind, bn::ui::MenuItem::Kind::kText);
    EXPECT_FALSE(text.label.empty()) << index;
    EXPECT_TRUE(text.labelBold) << text.label;
    EXPECT_EQ(item.second, !text.second.empty()) << text.label;
    EXPECT_EQ(item.third, !text.third.empty()) << text.label;
    EXPECT_EQ(item.third, index >= 2) << text.label;
  }
  // A row past the end is empty.
  EXPECT_TRUE(bn::reader::AboutTextAt(works + 2).label.empty());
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
