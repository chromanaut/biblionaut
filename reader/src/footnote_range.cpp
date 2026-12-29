#include "reader/footnote_range.h"

#include <algorithm>

#include "core/text.h"
#include "reader/footnote.h"

namespace bn::reader {
namespace {

using epub::SegmentStatus;

// Some publishers put a numbered anchor on the first paragraph of each
// endnote without marking a container. Require another note in the same
// chapter before treating unmarked paragraphs as part of that collection.
bool NamedNote(std::string_view id) noexcept {
  return id.starts_with("endnote") || id.starts_with("footnote") || id.starts_with("fn-") ||
         (id.starts_with("fn") && id.size() > 2 && core::IsAsciiDigit(id[2]));
}

}  // namespace

void FootnoteRange::Begin(std::uint32_t first, std::string_view id, const epub::SegmentReader& reader) noexcept {
  *this = {};
  first_ = first;
  end_ = first;
  named_ = NamedNote(id);
  if (first >= reader.IndexedBlocks()) {
    end_ = first + 1;
    stage_ = Stage::kAnchors;
  }
}

epub::SegmentStatus FootnoteRange::Step(epub::SegmentReader& reader) noexcept {
  switch (stage_) {
    case Stage::kBlock:
      if (const auto status = reader.BeginFindBlock(end_); status != SegmentStatus::kOk) {
        return status;
      }
      stage_ = Stage::kIndex;
      return SegmentStatus::kMore;
    case Stage::kIndex: {
      if (reader.Step()) {
        return SegmentStatus::kMore;
      }
      if (reader.Status() != SegmentStatus::kOk) {
        return reader.Status();
      }
      auto block = reader.Place();
      if (!block.found || block.atEnd) {
        return SegmentStatus::kDamaged;
      }
      // A marked note ends when its container ends. A long paragraph
      // that the importer split across blocks still belongs together.
      do {
        const bool note = (block.breaking & epub::kBreakNote) != 0;
        if (end_ == first_) {
          marked_ = note;
        } else if (note != marked_ || (!marked_ && (block.breaking & epub::kBreakCarriesOn) == 0)) {
          break;
        }
        ++end_;
        if (end_ == reader.IndexedBlocks()) {
          break;
        }
        if (!reader.PlaceInHand(end_, block)) {
          stage_ = Stage::kBlock;
          return SegmentStatus::kMore;
        }
      } while (true);
      if ((!marked_ && !named_) || (marked_ && end_ == first_ + 1)) {
        return SegmentStatus::kOk;
      }
      stage_ = Stage::kAnchors;
      return SegmentStatus::kMore;
    }
    case Stage::kAnchors:
      if (page_ == reader.AnchorPages()) {
        if (!marked_ && collection_) {
          end_ = reader.IndexedBlocks();
        } else if (!marked_ && named_) {
          unresolved_ = true;
        }
        return SegmentStatus::kOk;
      }
      if (const auto status = reader.BeginReadAnchors(page_++); status != SegmentStatus::kOk) {
        return status;
      }
      stage_ = Stage::kPage;
      return SegmentStatus::kMore;
    case Stage::kPage: {
      if (reader.Step()) {
        return SegmentStatus::kMore;
      }
      if (reader.Status() != SegmentStatus::kOk) {
        return reader.Status();
      }
      epub::SegmentAnchor anchor;
      while (reader.NextAnchor(anchor)) {
        if (anchor.into != 0 || anchor.block == first_ || Footnote::Backlink(anchor.name)) {
          continue;
        }
        if (anchor.block < first_) {
          collection_ = collection_ || NamedNote(anchor.name);
          continue;
        }
        // Adjacent marked notes share a flag. The next target also
        // separates a parent note from its collected child notes.
        if (marked_) {
          end_ = std::min(end_, anchor.block);
        } else if (collection_ || NamedNote(anchor.name)) {
          end_ = anchor.block;
        }
        return SegmentStatus::kOk;
      }
      stage_ = Stage::kAnchors;
      return SegmentStatus::kMore;
    }
  }
  return SegmentStatus::kDamaged;
}

}  // namespace bn::reader
