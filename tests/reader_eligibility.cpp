// Counts the visible characters of a restored page. It groups them by whether
// the trial measure (ReaderMeasure) accepts their paragraph, or by why the
// measure rejects it or the pager never offers it.
#include "reader_eligibility.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <expected>
#include <utility>

#include "core/block_file.h"
#include "core/utf8.h"
#include "epub/bundle.h"
#include "epub/segment.h"
#include "viewer_fixture.h"

namespace bn::test {
namespace {
using epub::ItemKind;
using epub::SegmentStatus;
using Reason = Restart::Reason;

std::string_view Label(Reason reason) {
  switch (reason) {
    case Reason::kEligible:
      return "eligible";
    case Reason::kEmpty:
      return "empty";
    case Reason::kFace:
      return "face";
    case Reason::kSize:
      return "size";
    case Reason::kStyle:
      return "face-style";
    case Reason::kSmallCapitals:
      return "small-caps";
    case Reason::kSpacing:
      return "spacing";
    case Reason::kOldstyleFigures:
      return "oldstyle-digits";
    case Reason::kCharacter:
      return "character";
  }
  return "unknown";
}

// A block's text, with one byte for each picture, so that the pager's byte
// offsets apply to it.
struct SourceBlock {
  std::string bytes;
  bool text = false;
  bool split = false;
  bool style = false;
  bool mixed = false;
  bool link = false;
  bool picture = false;
  bool continues = false;
  bool interveningPage = false;

  void Add(const epub::SegmentItem& item) {
    switch (item.kind) {
      case ItemKind::kText:
        mixed |= style;
        split |= text;
        text = true;
        bytes.append(item.text);
        break;
      case ItemKind::kStyle:
        style |= text;
        break;
      case ItemKind::kLinkStart:
      case ItemKind::kLinkEnd:
        link = true;
        break;
      case ItemKind::kPicture:
        picture = true;
        bytes.push_back('\0');
        break;
      case ItemKind::kEnd:
        continues = item.carriedOn;
        break;
    }
  }

  // Returns why the pager would not offer this block, or an empty string for a
  // plain paragraph.
  std::string_view Exclusion(const epub::SegmentBlock& head) const {
    if (head.kind != std::to_underlying(epub::SegmentBlockKind::kParagraph)) {
      return epub::SegmentBlockKindName(head.kind);
    }
    if (continues || (head.style.breaking & epub::kBreakCarriesOn) != 0) {
      return "continuation";
    }
    if ((head.style.breaking & epub::kBreakDropped) != 0) {
      return "drop-cap";
    }
    if (picture) {
      return "inline-picture";
    }
    if (link) {
      return "link";
    }
    if (mixed) {
      return "mixed-style";
    }
    if (style) {
      return "trailing-style";
    }
    if (split) {
      return "split-text";
    }
    if (interveningPage) {
      return "segment-page";
    }
    return {};
  }

  std::size_t Count(std::size_t begin, std::size_t end) const {
    const auto range = std::string_view(bytes).substr(begin, end - begin);
    return static_cast<std::size_t>(
        std::ranges::count_if(range, [](char c) { return c != '\0' && !core::ContinuesCharacter(c); }));
  }
};
}  // namespace

void Restart::Record(Reason reason, std::string_view text) {
  const auto [it, inserted] = offered.emplace(text, reason);
  EXPECT_EQ(it->second, reason);
  if (inserted && reason == Reason::kEligible) {
    if (!eligibleText.empty()) {
      eligibleText.push_back(' ');
    }
    eligibleText.append(text);
  }
}

void EligibilityReport::Add(viewer::Fixture& viewer, const Restart& restart) {
  const auto lines = viewer.viewer->Lines();
  std::map<std::string_view, std::size_t> page;
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> buffer{}, scratch{};
  core::BlockFile file(buffer);
  ASSERT_EQ(file.Open(viewer.storage, viewer::Fixture::BundleOf("sample"), core::OpenMode::kRead),
            core::StorageStatus::kOk);
  std::expected<epub::BundleChapter, epub::BundleStatus> chapter;
  {
    epub::Bundle bundle(scratch);
    ASSERT_EQ(bundle.Open(file), epub::BundleStatus::kOk);
    chapter = bundle.ReadChapter(viewer.viewer->Chapter());
    ASSERT_TRUE(chapter.has_value());
  }
  epub::SegmentReader reader(scratch);
  ASSERT_EQ(reader.Open(file, *chapter), SegmentStatus::kOk);
  if (!lines.empty()) {
    const auto [first, last] = std::ranges::minmax_element(lines, {}, &layout::ChapterLine::block);
    std::uint32_t index = 0;
    if (first->block < reader.IndexedBlocks()) {
      index = first->block;
      ASSERT_EQ(reader.FindBlock(index), SegmentStatus::kOk);
      ASSERT_EQ(reader.Seek(reader.Place()), SegmentStatus::kOk);
    } else {
      ASSERT_EQ(reader.SeekStart(), SegmentStatus::kOk);
    }
    for (; index <= last->block; ++index) {
      epub::SegmentBlock head;
      SegmentStatus status = SegmentStatus::kMore;
      while (status == SegmentStatus::kMore) {
        status = reader.ReadBlock(head);
      }
      ASSERT_EQ(status, SegmentStatus::kOk);
      ASSERT_EQ(head.index, index);
      SourceBlock block;
      epub::SegmentItem item;
      do {
        do {
          status = reader.NextItem(item);
          block.interveningPage |= block.text && status == SegmentStatus::kMore;
        } while (status == SegmentStatus::kMore);
        ASSERT_EQ(status, SegmentStatus::kOk);
        block.Add(item);
      } while (item.kind != ItemKind::kEnd);
      auto reason = block.Exclusion(head);
      if (reason.empty()) {
        // The pager offers only plain paragraphs, and never the cells of a
        // table row that it lays out side by side.
        if (const auto found = restart.offered.find(block.bytes); found != restart.offered.end()) {
          reason = Label(found->second);
        } else {
          reason = head.style.tableDepth != 0 ? "table-row" : "other";
        }
      }
      for (const auto& line : lines) {
        if (line.block != index || line.begin == line.end) {
          continue;
        }
        ASSERT_LT(line.begin, line.end);
        ASSERT_LE(line.end, block.bytes.size());
        const auto count = block.Count(line.begin, line.end);
        if (count != 0) {
          page[reason] += count;
        }
      }
    }
  }
  for (const auto& [reason, count] : page) {
    totals_[reason].characters += count;
  }
  if (restart.eligibleText.empty()) {
    const auto top = std::ranges::max_element(page, {}, &decltype(page)::value_type::second);
    auto& counts = totals_[top == page.end() ? "no-text" : top->first];
    if (restart.offered.empty()) {
      ++counts.noOffers;
    } else {
      ++counts.excluded;
    }
  }
}

void EligibilityReport::Print() const {
  std::size_t total = 0;
  for (const auto& [reason, counts] : totals_) {
    total += counts.characters;
    std::printf("visible %-18.*s characters=%zu none=%zu excluded=%zu\n", static_cast<int>(reason.size()),
                reason.data(), counts.characters, counts.noOffers, counts.excluded);
  }
  std::printf("visible total=%zu\n", total);
}

TEST(ReaderEligibility, CountsOnlyTheVisiblePartOfSplitText) {
  SourceBlock block;
  epub::SegmentBlock head;
  head.kind = std::to_underlying(epub::SegmentBlockKind::kParagraph);
  epub::SegmentItem item;
  item.kind = ItemKind::kStyle;
  block.Add(item);
  item.kind = ItemKind::kText;
  item.text = "xé";
  block.Add(item);
  block.Add(item);
  EXPECT_EQ(block.Exclusion(head), "split-text");
  EXPECT_EQ(block.Count(1, 4), 2U);
  item.kind = ItemKind::kStyle;
  block.Add(item);
  EXPECT_EQ(block.Exclusion(head), "trailing-style");
  item.kind = ItemKind::kText;
  block.Add(item);
  EXPECT_EQ(block.Exclusion(head), "mixed-style");
  item.kind = ItemKind::kPicture;
  block.Add(item);
  EXPECT_EQ(block.Count(0, block.bytes.size()), 6U);
}

TEST(ReaderEligibility, KeepsOneCopyOfEachOfferedParagraph) {
  Restart restart;
  restart.Record(Reason::kEligible, "ff");
  restart.Record(Reason::kEligible, "ff");
  restart.Record(Reason::kSize, "skip");
  restart.Record(Reason::kEligible, "l");
  EXPECT_EQ(restart.eligibleText, "ff l");
  EXPECT_EQ(restart.offered.size(), 3U);
}
}  // namespace bn::test
