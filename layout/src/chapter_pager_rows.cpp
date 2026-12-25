#include <algorithm>
#include <cstdint>
#include <span>

#include "epub/segment.h"
#include "layout/chapter_pager.h"
#include "layout/table_columns.h"

// The chapter pager's rows of tables, laid out side by side, or in order where
// they cannot be (layout/chapter_pager.h, docs/chapter-pager.md).

namespace bn::layout {

namespace {

using epub::SegmentBlock;
using epub::SegmentStatus;

constexpr bool Has(std::uint16_t bits, std::uint16_t bit) noexcept {
  return (std::uint32_t{bits} & std::uint32_t{bit}) != 0;
}

}  // namespace

ChapterPager::InTable ChapterPager::PlaceInTable(const SegmentBlock& head) noexcept {
  if (!Has(head.style.has, epub::kBlockTable) || head.style.tableDepth == 0) {
    return InTable::kNo;
  }
  return head.style.tableDepth == 1 ? InTable::kOuter : InTable::kDeeper;
}

bool ChapterPager::StartsOf(const SegmentBlock& head, std::uint32_t block, std::uint32_t& row,
                            std::uint32_t& table) noexcept {
  // A cell's row and table begin no further back than the chapter does, and
  // the table begins no later than the row. Neither begins so far back that
  // the record cannot record how far.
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

// How many columns a cell reaches to: its column and those it spans.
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
    return false;  // In no cell, or in one whose row is not known: laid out as any other block.
  }
  const Row* kept = RowAt(row);
  if (kept != nullptr && !kept->sideBySide) {
    // A caption can follow its plate. Use the row's decision even when
    // entering at the caption, without reading the picture a second time.
    if (kept->startsWithWidePicture && block_ == row + 1) {
      keptWithBefore_ = true;
    }
    return false;
  }
  // How many columns: as many as when the pager last laid out the row; or as
  // many as the block records for its table's first row; or, in the first
  // row, as many as the pager found its cells to reach before; or one, where
  // the chapter has no page of the table's columns, until a cell that spans
  // several shows otherwise (RowHead()); or as many as the pager finds now.
  std::uint16_t columns = kept != nullptr ? kept->columns : head_.style.tableColumns;
  if (columns == 0 && row == table) {
    columns = FirstRowColumns(table);
  }
  columnAssumed_ = columns == 0 && row == table && !reader_.MayHaveColumns(table);
  if (columnAssumed_) {
    columns = 1;
  }
  if (columns == 0 && row != table) {
    return false;  // A table whose first row has no cell of its own.
  }
  // Where the pager reached the row by its first block and knows the row's
  // columns, it lays out the row from the held head.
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
  // The pager copies the kept location of the block that led to the row,
  // and what the block before passes to it, in case it must lay out the row
  // in order: laying out the row may push them out of what the pager
  // remembers.
  const Kept* place = cursor_.PlaceOf(block_);
  hasFromPlace_ = place != nullptr;
  fromPlace_ = place != nullptr ? *place : Kept{};
  const Remembered* before = block_ != 0 ? cursor_.Recall(block_ - 1) : nullptr;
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
    // The table's first row: the pager reads its heads to find how far its
    // cells reach.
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
    // The row ended with the block before. A row that ended before the block
    // that led to it is impossible, and the pager lays it out in order.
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
    // A block has a line at least, so the row has more lines than there are
    // records for. The pager still begins it side by side, and lays it out in
    // order once the records run out: a picture that is wider than its cell
    // keeps the next block with it (EnterRow()).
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
  // Lay out the block as any other block, now that the row is known,
  // starting from where the pager was before.
  if (hasFromPlace_) {
    cursor_.Keep(fromPlace_.block, fromPlace_.offset, fromPlace_.charactersBefore);
  }
  if (hasFromBefore_) {
    cursor_.Remember(fromBefore_.block, fromBefore_.keepWithNext, fromBefore_.spaceAfter);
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
  // The pager keeps the entry even where the table has none, so that it does
  // not read the columns page again.
  TableColumns kept{.first = rowTable_};
  const std::span<const epub::SegmentColumn> said = reader_.Columns();
  std::copy(said.begin(), said.end(), kept.columns.begin());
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
    return;  // The row will be laid out in order, which lays out this line again.
  }
  line.left = cellLeft_;
  line.room = cellRoom_;
  // Down its cell: the space between a block of the cell and the block
  // before it, and no space above the cell's first block.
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
  // The row's first record is no further than the end of the records.
  if (rowLines_ < lines_.size() - rowRecord_) {
    lines_[rowRecord_ + rowLines_] = line;
  }
  ++rowLines_;
  if (RowTooHigh()) {
    // The row's height and its lines only grow as the pager lays out more of
    // it, so the row is laid out in order whatever the rest of it holds. The
    // pager stops the block here rather than laying out the rest of the row
    // side by side, and BlockOver() lays out the row in order.
    rowGoesInOrder_ = true;
    stop_ = true;
  }
}

bool ChapterPager::RowTooHigh() const noexcept { return rowHeight_ > pageHeight_ || rowLines_ > lines_.size(); }

void ChapterPager::RowBlockOver() noexcept {
  if (block_ + 1 < reader_.Blocks()) {
    StartBlock(block_ + 1);  // A block of the row, or the block after the row, as its head will show.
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
  // The pager read the head of the block after the row to find where the
  // row ends. Where it remembers what the row's last block passes to that
  // block, it begins the block from the held head without reading it again.
  const std::uint32_t next = row_.last + 1;
  const Remembered* before = cursor_.Recall(row_.last);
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
    // Higher than the page, or more lines than a page has records for: the
    // pager lays out the row in order, from the block that led to it.
    // RowLine() finds this first, at the line that makes the row too high.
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
      // The pager offers the whole row at once, as it offers a line. It offers
      // a row that cannot be stored because the records ran out as one that
      // cannot fit.
      if (!over_ && OfferDown(line, !stored)) {
        for (std::uint32_t at = 0; at < rowLines_; ++at) {
          lines_[count_ + at].top += top_.Top();
        }
        count_ += rowLines_;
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
        // The chooser counted the row as one line, but the row has a record
        // for each line of each cell. The pager drops lines from the top of
        // the page, one line (as pages are chosen) at a time, until there is
        // room for the row, and lays out the row again. The row has no more
        // lines than there are records, or the pager would lay it out in order.
        MakeRoom(rowLines_);
        block_ = row_.first;
        StartRow(row_.first, row_.columns, false);
        return;
      } else {
        PlaceUp(rowLines_, line);
      }
      if (asked_.block >= row_.first && asked_.block <= row_.last && (asked_.block != row_.first || asked_.into != 0)) {
        // The row holds the requested place, and is all on this page.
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
      // The chooser counts the blocks passed to it. The pager passes the
      // row's blocks after its first, from the block that led to the row,
      // with no line, and then the row's first block with the row's line. If
      // the row is the first block passed, the pager passes it as the first.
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
    seeking_ = false;  // The row holds the place the chapter is entered at.
  }
  holding_.Add(PageLineOf(line, 0));
  EndAboutFindBlock();
}

}  // namespace bn::layout
