#include <algorithm>
#include <cstdint>
#include <span>

#include "core/flags.h"
#include "epub/segment.h"
#include "layout/chapter_pager.h"
#include "layout/table_columns.h"

// The part of the chapter pager that lays out table rows
// (docs/chapter-pager.md, Tables).

namespace bn::layout {

namespace {

using core::Has;
using epub::SegmentBlock;
using epub::SegmentStatus;

}  // namespace

ChapterPager::InTable ChapterPager::PlaceInTable(const SegmentBlock& head) noexcept {
  if (!Has(head.style.has, epub::kBlockTable) || head.style.tableDepth == 0) {
    return InTable::kNo;
  }
  return head.style.tableDepth == 1 ? InTable::kOuter : InTable::kDeeper;
}

bool ChapterPager::StartsOf(const SegmentBlock& head, std::uint32_t block, std::uint32_t& row,
                            std::uint32_t& table) noexcept {
  // A count of 65535 can also mean more, because the importer's count stops
  // there. The last two conditions reject values that no valid chapter has.
  const epub::BlockStyle& style = head.style;
  if (PlaceInTable(head) == InTable::kNo || !Has(style.has, epub::kBlockTableStart) || style.rowStart == 65535 ||
      style.tableStart == 65535 || style.rowStart > style.tableStart || style.tableStart > block) {
    return false;
  }
  row = block - style.rowStart;
  table = block - style.tableStart;
  return true;
}

bool ChapterPager::InRowInHand(const SegmentBlock& head, std::uint32_t block) const noexcept {
  std::uint32_t row = 0;
  std::uint32_t table = 0;
  return StartsOf(head, block, row, table) && row == row_.first;
}

const ChapterPager::Row* ChapterPager::RowAt(std::uint32_t first) const noexcept {
  for (const Row& row : rows_) {
    if (row.known && row.first == first) {
      return &row;
    }
  }
  return nullptr;
}

void ChapterPager::RememberRow(const Row& row) noexcept {
  for (Row& kept : rows_) {
    if (kept.known && kept.first == row.first) {
      kept = row;
      return;
    }
  }
  rows_[rowNext_] = row;
  rowNext_ = (rowNext_ + 1) % rows_.size();
}

namespace {

// Returns the number of columns from the row's first column to the cell's last.
std::uint16_t Reach(const epub::BlockStyle& style) noexcept {
  const std::uint32_t span = style.columnSpan == 0 ? 1U : style.columnSpan;
  return static_cast<std::uint16_t>(std::min<std::uint32_t>(std::uint32_t{style.column} + span, 65535U));
}

}  // namespace

bool ChapterPager::EnterRow() noexcept {
  if (inRow_) {
    return false;  // A block of the row being laid out side by side.
  }
  std::uint32_t row = 0;
  std::uint32_t table = 0;
  if (!StartsOf(head_, block_, row, table)) {
    return false;  // The pager lays out the block like a block outside a table.
  }
  const Row* kept = RowAt(row);
  if (kept != nullptr && !kept->sideBySide) {
    // This block may be the caption of the wide picture that begins the row.
    // The pager may have reached the block without reading the picture.
    if (kept->startsWithWidePicture && block_ == row + 1) {
      keptWithBefore_ = true;
    }
    return false;
  }
  // The blocks of a table's first row do not record the number of columns. If
  // the pager does not remember the number either, StartRow() counts the
  // columns. But if the chapter shows that the table may have only one column,
  // the pager assumes one (docs/chapter-pager.md, Finding a row).
  std::uint16_t columns = kept != nullptr ? kept->columns : head_.style.tableColumns;
  if (columns == 0 && row == table) {
    columns = FirstRowColumns(table);
  }
  columnAssumed_ = columns == 0 && row == table && !reader_.MayHaveColumns(table);
  if (columnAssumed_) {
    columns = 1;
  }
  if (columns == 0 && row != table) {
    return false;  // The table's first row has no columns.
  }
  const bool inHand = row == block_ && columns != 0;
  rowTable_ = table;
  StartRow(row, columns, inHand);
  return !inHand || RowHead();
}

void ChapterPager::StartRow(std::uint32_t first, std::uint16_t columns, bool inHand) noexcept {
  rowsFound_ += RowAt(first) != nullptr ? 0U : 1U;
  rowFrom_ = block_;
  rowSeeking_ = seeking_;
  rowGivenFirst_ = (job_ == Job::kUpFind || job_ == Job::kAboutFind) && block_ == firstGiven_;
  // If the row must be laid out in order, the pager returns to this block. By
  // then, `known_` may have replaced what it keeps about the block, so the pager
  // copies it.
  const Kept* place = known_.PlaceOf(block_);
  hasFromPlace_ = place != nullptr;
  fromPlace_ = place != nullptr ? *place : Kept{};
  const Remembered* before = block_ != 0 ? known_.Recall(block_ - 1) : nullptr;
  hasFromBefore_ = before != nullptr;
  fromBefore_ = before != nullptr ? *before : Remembered{};
  inRow_ = true;
  rowRecord_ = count_;
  LayOutRow(first, columns, inHand);
}

void ChapterPager::LayOutRow(std::uint32_t first, std::uint16_t columns, bool inHand) noexcept {
  row_ = Row{.known = true, .sideBySide = true, .first = first, .last = first, .columns = columns};
  rowLines_ = 0;
  rowHeight_ = 0;
  rowGap_ = 0;
  rowFlags_ = 0;
  rowGoesInOrder_ = false;
  cellHeight_ = 0;
  if (columns == 0) {
    rowScanning_ = true;
    rowAt_ = first;
    GoTo(first, Feed::kRowHead);
    return;
  }
  rowScanning_ = false;
  if (!inHand) {
    StartBlock(first);
  }
}

bool ChapterPager::RowHead() noexcept {
  if (block_ != row_.first && !InRowInHand(head_, block_)) {
    // The row ended with the previous block. In a valid chapter, the row
    // includes the block that led to it.
    row_.last = block_ - 1;
    if (row_.last < rowFrom_) {
      RowInOrder();
    } else {
      headAfterRow_ = true;
      RowOver();
      headAfterRow_ = false;
    }
    return true;
  }
  if (PlaceInTable(head_) == InTable::kDeeper) {
    RowInOrder();  // A table inside a cell.
    return true;
  }
  if (columnAssumed_ && Reach(head_.style) > row_.columns) {
    CountColumns();
    return true;
  }
  return false;
}

void ChapterPager::CountColumns() noexcept {
  columnAssumed_ = false;
  LayOutRow(row_.first, 0, false);
}

void ChapterPager::PassRowBlock() noexcept {
  row_.last = rowAt_;
  if (rowAt_ + 1 >= reader_.Blocks()) {
    RowScanned(true);
    return;
  }
  if (rowAt_ - row_.first >= lines_.size()) {
    // Every block has at least one line, so the row has more lines than there
    // are records, and the pager will lay it out in order. It still begins the
    // row side by side, to find out whether the row begins with a picture wider
    // than its cell (Row::startsWithWidePicture).
    RowScanned(false);
    return;
  }
  cursor_.PassRestOf(rowAt_);
  ++rowAt_;
  then_ = Feed::kRowHead;
  feed_ = Feed::kGoing;
}

void ChapterPager::StepRowHead() noexcept {
  ++step_.readerCalls;
  SegmentBlock head;
  const SegmentStatus status = reader_.ReadBlock(head);
  if (status == SegmentStatus::kMore) {
    return;
  }
  if (status != SegmentStatus::kOk) {
    FailRead(status);
    return;
  }
  cursor_.HeadRead(head);
  if (!InRowInHand(head, rowAt_)) {
    row_.last = rowAt_ - 1;
    RowScanned(true);
    return;
  }
  if (PlaceInTable(head) != InTable::kOuter) {
    RowInOrder();  // A table inside a cell.
    return;
  }
  row_.columns = std::max(row_.columns, Reach(head.style));
  PassRowBlock();
}

std::uint16_t ChapterPager::FirstRowColumns(std::uint32_t table) const noexcept {
  for (const FirstRow& kept : firstRows_) {
    if (kept.first == table) {
      return kept.columns;
    }
  }
  return 0;
}

void ChapterPager::RowScanned(bool whole) noexcept {
  if (row_.columns != 0) {
    firstRows_[firstRowNext_] = FirstRow{.first = row_.first, .columns = row_.columns};
    firstRowNext_ = (firstRowNext_ + 1) % firstRows_.size();
  }
  if (row_.columns == 0 || (whole && row_.last < rowFrom_)) {
    RowInOrder();
    return;
  }
  rowScanning_ = false;
  StartBlock(row_.first);
}

void ChapterPager::RowInOrder() noexcept {
  inRow_ = false;
  rowScanning_ = false;
  Row row = row_;
  row.sideBySide = false;
  RememberRow(row);
  ++rowsInOrder_;
  seeking_ = rowSeeking_;
  // EnterRow() then finds the remembered row, and the pager lays out its blocks
  // in order.
  if (hasFromPlace_) {
    known_.Keep(fromPlace_.block, fromPlace_.offset, fromPlace_.charactersBefore);
  }
  if (hasFromBefore_) {
    known_.Remember(fromBefore_.block, fromBefore_.keepWithNext, fromBefore_.spaceAfter);
  }
  StartBlock(rowFrom_);
}

const ChapterPager::TableColumns* ChapterPager::ColumnsOf(std::uint32_t table) const noexcept {
  for (const TableColumns& kept : tables_) {
    if (kept.first == table) {
      return &kept;
    }
  }
  return nullptr;
}

void ChapterPager::StepColumns() noexcept {
  ++step_.readerCalls;
  if (reader_.Step()) {
    return;
  }
  if (reader_.Status() != SegmentStatus::kOk) {
    FailRead(reader_.Status());
    return;
  }
  // The pager also remembers that a table has no columns page, so that it does
  // not look for the page again.
  TableColumns kept{.first = rowTable_};
  const std::span<const epub::SegmentColumn> said = reader_.Columns();
  std::ranges::copy(said, kept.columns.begin());
  kept.count = static_cast<std::uint8_t>(said.size());
  tables_[tableNext_] = kept;
  tableNext_ = (tableNext_ + 1) % tables_.size();
  feed_ = Feed::kHeadInHand;
}

bool ChapterPager::MeasureCell() noexcept {
  const epub::BlockStyle& style = head_.style;
  if (block_ == row_.first) {
    const TableColumns* known = ColumnsOf(rowTable_);
    const std::span<const epub::SegmentColumn> needs =
        known == nullptr ? std::span<const epub::SegmentColumn>{}
                         : std::span<const epub::SegmentColumn>(known->columns).first(known->count);
    if (!ShareColumns(row_.columns, measures_, needs, rowColumns_)) {
      return false;
    }
    rowColumns_.fromRight = style.direction != 0;
  }
  const CellLines lines = PlaceCell(rowColumns_, style, measures_);
  cellFirst_ = block_ == row_.first || lines.column != cellColumn_;
  if (cellFirst_) {
    cellColumn_ = lines.column;
    cellHeight_ = 0;
  }
  cellLeft_ = lines.left;
  cellRoom_ = lines.restWidth;
  cellNarrows_ = lines.restWidth < measures_.restWidth;
  measures_.restWidth = lines.restWidth;
  measures_.firstWidth = lines.firstWidth;
  return true;
}

void ChapterPager::RowLine(ChapterLine line) noexcept {
  if (rowGoesInOrder_) {
    return;  // The pager will lay out the row again in order.
  }
  line.left = cellLeft_;
  line.room = cellRoom_;
  // There is no space above the first block of a cell.
  const std::uint32_t above = line.Is(kLineFirst) && !cellFirst_ ? line.gap : 0U;
  line.top = cellHeight_ + above;
  if (rowLines_ == 0) {
    rowGap_ = line.gap;
    rowFlags_ =
        static_cast<std::uint8_t>(std::uint32_t{line.flags} & (std::uint32_t{kLineKept} | std::uint32_t{kLineStarts}));
  } else {
    line.flags = static_cast<std::uint8_t>(
        (std::uint32_t{line.flags} & ~(std::uint32_t{kLineKept} | std::uint32_t{kLineStarts})) |
        std::uint32_t{kLineSameRow});
  }
  cellHeight_ = line.top + line.height;
  rowHeight_ = std::max(rowHeight_, cellHeight_);
  // `rowRecord_` is at most the number of records, so the difference does not
  // wrap around.
  if (rowLines_ < lines_.size() - rowRecord_) {
    lines_[rowRecord_ + rowLines_] = line;
  }
  ++rowLines_;
  if (RowTooHigh()) {
    // The rest of the row can only add height and lines, so the pager stops
    // here, and BlockOver() lays out the row in order.
    rowGoesInOrder_ = true;
    stop_ = true;
  }
}

bool ChapterPager::RowTooHigh() const noexcept { return rowHeight_ > pageHeight_ || rowLines_ > lines_.size(); }

void ChapterPager::RowBlockOver() noexcept {
  if (block_ + 1 < reader_.Blocks()) {
    StartBlock(block_ + 1);  // The head of the next block shows whether that block is in the row.
    return;
  }
  row_.last = block_;
  RowOver();
}

ChapterLine ChapterPager::RowAsLine() const noexcept {
  ChapterLine line;
  line.block = row_.first;
  line.height = static_cast<std::uint16_t>(std::clamp<std::uint32_t>(rowHeight_, 1, 65535));
  line.gap = rowGap_;
  line.flags = rowFlags_;
  return line;
}

void ChapterPager::GoOnAfterRow() noexcept {
  // The pager found the row's end by reading the head of the next block. It need
  // not read that head again if it also remembers how the row's last block
  // affects the next block (KnownBlocks::Remembered).
  const std::uint32_t next = row_.last + 1;
  const Remembered* before = known_.Recall(row_.last);
  if (!headAfterRow_ || head_.index != next || before == nullptr) {
    StartBlock(next);
    return;
  }
  headAfterRow_ = false;
  const bool keptWithBefore = before->keepWithNext;
  const std::uint16_t spaceAbove = before->spaceAfter;
  ResetBlock(next);
  keptWithBefore_ = keptWithBefore;
  spaceAbove_ = spaceAbove;
  feed_ = Feed::kHeadInHand;
}

void ChapterPager::RowOver() noexcept {
  if (RowTooHigh()) {
    // RowLine() normally detects such a row first.
    RowInOrder();
    return;
  }
  inRow_ = false;
  RememberRow(row_);
  ++rowsSideBySide_;
  const ChapterLine line = RowAsLine();
  const bool stored = std::uint64_t{rowRecord_} + rowLines_ <= lines_.size();
  switch (job_) {
    case Job::kNone:
      return;
    case Job::kLines:
      for (std::uint32_t at = 0; at < rowLines_; ++at) {
        if (lines_[at].block == rowFrom_) {
          sink_->OnChapterLine(lines_[at]);
        }
      }
      Done();
      return;
    case Job::kDown: {
      seeking_ = false;
      if (!over_ && OfferDown(line, !stored)) {
        for (std::uint32_t at = 0; at < rowLines_; ++at) {
          lines_[count_ + at].top += top_.Top();
        }
        count_ += rowLines_;
      } else {
        lostBelow_ = true;
      }
      block_ = row_.last;
      if (over_ || block_ + 1 >= reader_.Blocks()) {
        FinishDown();
      } else {
        GoOnAfterRow();
      }
      return;
    }
    case Job::kUpFill: {
      if (toPass_ != 0) {
        --toPass_;
      } else if (!stored) {
        // The chooser counted the row as one line, but the row has a record for
        // each line of each cell. MakeRoom() frees enough records, because a
        // row with more lines than there are records is laid out in order. The
        // pager then lays out the row again, because it did not store all its
        // lines.
        MakeRoom(rowLines_);
        block_ = row_.first;
        StartRow(row_.first, row_.columns, false);
        return;
      } else {
        PlaceUp(rowLines_, line);
      }
      if (asked_.block >= row_.first && asked_.block <= row_.last && (asked_.block != row_.first || asked_.into != 0)) {
        // The requested place is inside the row, and the page holds the whole
        // row.
        pastAsked_ = true;
        afterRow_ = {.block = row_.last + 1, .into = 0};
      }
      block_ = row_.last;
      if (UpFillEndsAt(block_)) {
        FinishUpFill();
      } else {
        GoOnAfterRow();
      }
      return;
    }
    case Job::kUpFind:
    case Job::kAboutFind:
      // The chooser identifies a block by the number of blocks passed before
      // it. So the pager passes every block from the one that led to the row
      // (`rowFrom_`) up to the row's first block. Only the first block has a
      // line, which represents the whole row. If the block that led to the row
      // was the first block passed, the row's first block replaces it.
      if (rowGivenFirst_) {
        firstGiven_ = row_.first;
        toGive_ = 0;
      } else {
        toGive_ = rowFrom_ - row_.first;
      }
      if (toGive_ == 0) {
        GiveRow();
      } else {
        feed_ = Feed::kRowGive;
      }
      return;
  }
}

void ChapterPager::StepRowGive() noexcept {
  const bool found = job_ == Job::kUpFind ? bottom_.EndBlock() : holding_.EndBlock();
  if (found) {
    if (job_ == Job::kUpFind) {
      FinishUpFind();
    } else {
      FinishAboutFind();
    }
    return;
  }
  if (job_ == Job::kUpFind) {
    bottom_.BeginBlock();
  } else {
    holding_.BeginBlock();
  }
  --toGive_;
  if (toGive_ == 0) {
    GiveRow();
  }
}

void ChapterPager::GiveRow() noexcept {
  const ChapterLine line = RowAsLine();
  block_ = row_.first;
  if (job_ == Job::kUpFind) {
    bottom_.Add(PageLineOf(line, 0));
    EndUpFindBlock();
    return;
  }
  if (rowSeeking_) {
    seeking_ = false;  // The row holds the requested place.
  }
  holding_.Add(PageLineOf(line, 0));
  EndAboutFindBlock();
}

}  // namespace bn::layout
