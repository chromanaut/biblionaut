#include "layout/page_digest.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <vector>

#include "core/checksum.h"

namespace {

using bn::layout::ChapterLine;
using bn::layout::ChapterPage;
using bn::layout::PageDigest;

ChapterLine ALine() {
  ChapterLine line;
  line.block = 0x01020304;
  line.begin = 0x05060708;
  line.end = 0x0B0C;
  line.width = 1760;
  line.top = 0x0D0E0F10;
  line.height = 0x1112;
  line.gap = 0x1314;
  line.spaces = 0x1516;
  line.flags = bn::layout::kLineHyphen | bn::layout::kLineStarts;
  line.beside = 0x17;
  return line;
}

ChapterPage APage() {
  ChapterPage page;
  page.found = true;
  page.filledDown = false;
  page.cutShort = true;
  page.first = {.block = 0x21222324, .into = 0x25262728};
  page.next = {.block = 0x292A2B2C, .into = 0x2D2E2F30};
  page.height = 760;
  page.lines = 1;
  return page;
}

TEST(PageDigest, AddsEachPageAndItsLinesAsItsHeaderDescribes) {
  PageDigest digest;
  const std::array<ChapterLine, 1> lines = {ALine()};
  digest.Add(0x31323334, APage(), lines);

  const std::array<std::uint8_t, 29> page = {0x34, 0x33, 0x32, 0x31, 0x24, 0x23, 0x22, 0x21, 0x28, 0x27,
                                             0x26, 0x25, 0x2C, 0x2B, 0x2A, 0x29, 0x30, 0x2F, 0x2E, 0x2D,
                                             0xF8, 0x02, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x02};
  const std::array<std::uint8_t, 28> line = {0x04, 0x03, 0x02, 0x01, 0x08, 0x07, 0x06, 0x05, 0x0C, 0x0B,
                                             0x00, 0x00, 0xE0, 0x06, 0x00, 0x00, 0x10, 0x0F, 0x0E, 0x0D,
                                             0x12, 0x11, 0x14, 0x13, 0x16, 0x15, 0x06, 0x17};
  EXPECT_EQ(digest.Checksum(), bn::core::Crc32(line, bn::core::Crc32(page)));
  EXPECT_EQ(digest.Pages(), 1U);
  EXPECT_EQ(digest.Lines(), 1U);
}

TEST(PageDigest, DistinguishesPagesThatDifferInAnyWay) {
  const auto checksumOf = [](std::uint32_t chapter, const ChapterPage& page, const std::vector<ChapterLine>& lines) {
    PageDigest digest;
    digest.Add(chapter, page, lines);
    return digest.Checksum();
  };
  const std::vector<ChapterLine> lines = {ALine(), ALine()};
  const std::uint32_t plain = checksumOf(1, APage(), lines);
  EXPECT_NE(checksumOf(2, APage(), lines), plain);
  ChapterPage page = APage();
  page.filledDown = true;
  EXPECT_NE(checksumOf(1, page, lines), plain);
  page = APage();
  page.cutShort = false;
  EXPECT_NE(checksumOf(1, page, lines), plain);
  page = APage();
  page.first.block += 1;
  EXPECT_NE(checksumOf(1, page, lines), plain);
  page = APage();
  page.first.into += 1;
  EXPECT_NE(checksumOf(1, page, lines), plain);
  page = APage();
  page.next.block += 1;
  EXPECT_NE(checksumOf(1, page, lines), plain);
  page = APage();
  page.next.into += 1;
  EXPECT_NE(checksumOf(1, page, lines), plain);
  page = APage();
  page.height += 1;
  EXPECT_NE(checksumOf(1, page, lines), plain);
  std::vector<ChapterLine> changed = lines;
  changed[0].block += 1;
  EXPECT_NE(checksumOf(1, APage(), changed), plain);
  changed = lines;
  changed[0].begin += 1;
  EXPECT_NE(checksumOf(1, APage(), changed), plain);
  changed = lines;
  changed[0].end += 1;
  EXPECT_NE(checksumOf(1, APage(), changed), plain);
  changed = lines;
  changed[0].width += 1;
  EXPECT_NE(checksumOf(1, APage(), changed), plain);
  changed = lines;
  changed[1].height += 1;
  EXPECT_NE(checksumOf(1, APage(), changed), plain);
  changed = lines;
  changed[1].gap += 1;
  EXPECT_NE(checksumOf(1, APage(), changed), plain);
  changed = lines;
  changed[1].spaces += 1;
  EXPECT_NE(checksumOf(1, APage(), changed), plain);
  changed = lines;
  changed[1].top += 1;
  EXPECT_NE(checksumOf(1, APage(), changed), plain);
  changed = lines;
  changed[0].flags = bn::layout::kLineHyphen;
  EXPECT_NE(checksumOf(1, APage(), changed), plain);
  changed = lines;
  changed[1].beside = 0;
  EXPECT_NE(checksumOf(1, APage(), changed), plain);
  // A line in a row of a table laid out side by side, which has a room, also
  // differs by where its cell begins and how wide it is.
  changed = lines;
  changed[1].room = 300;
  const std::uint32_t inRow = checksumOf(1, APage(), changed);
  EXPECT_NE(inRow, plain);
  changed[1].left = 20;
  EXPECT_NE(checksumOf(1, APage(), changed), inRow);
  changed[1].left = 0;
  changed[1].room = 301;
  EXPECT_NE(checksumOf(1, APage(), changed), inRow);
  // So does an indented line, by how far in it is.
  changed = lines;
  changed[1].indent = 40;
  const std::uint32_t indented = checksumOf(1, APage(), changed);
  EXPECT_NE(indented, plain);
  changed[1].indent = 41;
  EXPECT_NE(checksumOf(1, APage(), changed), indented);
  changed = lines;
  changed.pop_back();
  EXPECT_NE(checksumOf(1, APage(), changed), plain);

  // And by their order.
  PageDigest forwards;
  forwards.Add(1, APage(), lines);
  forwards.Add(1, page, changed);
  PageDigest backwards;
  backwards.Add(1, page, changed);
  backwards.Add(1, APage(), lines);
  EXPECT_NE(forwards.Checksum(), backwards.Checksum());
  EXPECT_EQ(forwards.Pages(), 2U);
  EXPECT_EQ(forwards.Lines(), 3U);
}

}  // namespace
