#include "reader/book_progress.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>

#include "epub/bundle.h"

namespace bn::reader {

namespace {

// Whether the importer imported a chapter with text, whose characters and
// bytes set the rate at which the bytes of a chapter not imported count.
bool HasText(epub::ChapterState state) noexcept {
  return state == epub::ChapterState::kWhole || state == epub::ChapterState::kCutShort;
}

}  // namespace

std::optional<std::uint8_t> BookProgress::PercentOf(std::uint64_t part, std::uint64_t whole) noexcept {
  if (whole == 0) {
    return std::nullopt;
  }
  const std::uint64_t capped = std::min(part, whole);
  // A book's characters fit in 48 bits, 65,535 chapters of at most 32 bits
  // each, so a hundred times them fits in 64. For any larger count, a
  // divisor a little larger than a hundredth keeps the result from rising
  // above the share, and only the whole is 100.
  if (whole > UINT64_MAX / 100) {
    return static_cast<std::uint8_t>(capped == whole ? 100U : capped / ((whole / 100) + 1));
  }
  return static_cast<std::uint8_t>((capped * 100) / whole);
}

void BookProgress::Begin(epub::Bundle& bundle, std::size_t chapter) noexcept {
  if (!bundle.IsOpen() || chapter >= bundle.Book().documents) {
    Forget();
    return;
  }
  if (Serves(bundle, chapter)) {
    return;
  }
  if (state_ == State::kDone && bundle_ == &bundle && sequence_ == bundle.Sequence() &&
      package_ == bundle.Book().packageChecksum) {
    // The bundle is as it was: only the chapters between the two count
    // differently.
    wholeBook_ = false;
    back_ = chapter < chapter_;
    from_ = std::min(chapter, chapter_);
    to_ = std::max(chapter, chapter_);
    chapter_ = chapter;
    BeginRuns();
    return;
  }
  bundle_ = &bundle;
  sequence_ = bundle.Sequence();
  package_ = bundle.Book().packageChecksum;
  exact_ = bundle.Totals().notImported == 0;
  characters_ = bundle.Totals().characters;
  chapter_ = chapter;
  wholeBook_ = true;
  back_ = false;
  textCharacters_ = 0;
  textBytes_ = 0;
  restBytes_ = 0;
  beforeCharacters_ = 0;
  beforeBytes_ = 0;
  // An exact share needs only the chapters before; an estimate needs the
  // rate and the bytes of the whole book.
  const std::size_t documents = bundle.Book().documents;
  from_ = 0;
  to_ = exact_ ? chapter : documents;
  BeginRuns();
}

bool BookProgress::Step() noexcept {
  switch (state_) {
    case State::kChapters:
      ChaptersStep();
      break;
    case State::kSpine:
      SpineStep();
      break;
    case State::kNone:
    case State::kDone:
    case State::kFailed:
      break;
  }
  return state_ == State::kChapters || state_ == State::kSpine;
}

void BookProgress::Imported(const epub::Bundle& bundle, std::size_t chapter, const epub::BundleChapter& record,
                            std::uint32_t bytes) noexcept {
  if (state_ == State::kDone && bundle_ == &bundle && bundle.Sequence() == sequence_ + 1U &&
      !epub::IsImported(record.state)) {
    // Only the start of the chapter: it still counts by its document's bytes.
    sequence_ = bundle.Sequence();
    return;
  }
  if (state_ != State::kDone || exact_ || bundle_ != &bundle || package_ != bundle.Book().packageChecksum ||
      bundle.Sequence() != sequence_ + 1U || chapter >= bundle.Book().documents || !epub::IsImported(record.state) ||
      bytes > restBytes_ || (chapter < chapter_ && bytes > beforeBytes_) ||
      characters_ + record.characters != bundle.Totals().characters) {
    Forget();
    return;
  }
  sequence_ = bundle.Sequence();
  characters_ = bundle.Totals().characters;
  exact_ = bundle.Totals().notImported == 0;
  restBytes_ -= bytes;
  if (HasText(record.state)) {
    textCharacters_ += record.characters;
    textBytes_ += bytes;
  }
  if (chapter < chapter_) {
    beforeBytes_ -= bytes;
    beforeCharacters_ += record.characters;
  }
}

void BookProgress::Forget() noexcept {
  state_ = State::kNone;
  bundle_ = nullptr;
}

bool BookProgress::Serves(const epub::Bundle& bundle, std::size_t chapter) const noexcept {
  return (state_ == State::kChapters || state_ == State::kSpine || state_ == State::kDone) && bundle_ == &bundle &&
         sequence_ == bundle.Sequence() && package_ == bundle.Book().packageChecksum && chapter_ == chapter;
}

std::optional<BookProgress::Share> BookProgress::ShareAt(std::uint32_t through, std::uint64_t* left) const noexcept {
  if (state_ != State::kDone || !bundle_->IsOpen() || !Serves(*bundle_, chapter_)) {
    return std::nullopt;
  }
  const auto share = [this, left](std::uint64_t part, std::uint64_t whole, unsigned shift) -> std::optional<Share> {
    const auto percent = PercentOf(part, whole);
    if (!percent) {
      return std::nullopt;
    }
    if (left != nullptr) {
      const auto rest = whole - std::min(part, whole);
      *left = rest > (UINT64_MAX >> shift) ? UINT64_MAX : rest << shift;
    }
    return Share{.percent = *percent, .exact = exact_};
  };
  if (exact_) {
    return share(beforeCharacters_ + through, characters_, 0);
  }
  // Each byte of a document not imported counts for as many characters as a
  // byte of the documents imported with text has, in whole numbers, which
  // the device works out without the code for floating point. Each count is
  // shifted right by as many bits as keep the largest within 32, so that a
  // product of two fits in 64 bits and so do the sums: a book's counts need
  // no shift, and only counts far larger than any book's lose their lowest
  // bits.
  const std::uint64_t largest = std::max(
      {characters_, textCharacters_, textBytes_, restBytes_, beforeCharacters_, beforeBytes_, std::uint64_t{through}});
  unsigned shift = 0;
  while ((largest >> shift) > UINT32_MAX) {
    ++shift;
  }
  const auto down = [shift](std::uint64_t count) { return count >> shift; };
  // Where no chapter imported with text has any bytes, a byte counts as a
  // character.
  const bool rated = down(textBytes_) != 0;
  const std::uint64_t perBytes = rated ? down(textBytes_) : 1;
  const std::uint64_t characters = rated ? down(textCharacters_) : 1;
  const std::uint64_t whole = down(characters_) + ((down(restBytes_) * characters) / perBytes);
  const std::uint64_t part = down(beforeCharacters_) + ((down(beforeBytes_) * characters) / perBytes) + down(through);
  return share(part, whole, shift);
}

void BookProgress::BeginRuns() noexcept {
  runFrom_ = from_;
  runCount_ = 0;
  NextRun();
}

void BookProgress::NextRun() noexcept {
  runFrom_ += runCount_;
  if (runFrom_ >= to_) {
    runCount_ = 0;
    state_ = State::kDone;
    return;
  }
  runCount_ = std::min(kRunChapters, to_ - runFrom_);
  runAt_ = 0;
  bytesNeeded_ = false;
  state_ = State::kChapters;
}

void BookProgress::ChaptersStep() noexcept {
  const std::size_t end = std::min(runAt_ + kRecordsPerStep, runCount_);
  for (std::size_t i = runAt_; i < end; ++i) {
    const std::size_t index = runFrom_ + i;
    const std::expected<epub::BundleChapter, epub::BundleStatus> record = bundle_->ReadChapter(index);
    if (!record) {
      state_ = State::kFailed;
      return;
    }
    ++recordsRead_;
    states_[i] = record->state;
    // Moving from one chapter to another, every chapter read is before the
    // later of the two. A chapter that is only started counts by its bytes.
    if ((!wholeBook_ || index < chapter_) && epub::IsImported(record->state)) {
      Count(beforeCharacters_, record->characters);
    }
    if (wholeBook_ && HasText(record->state)) {
      textCharacters_ += record->characters;
    }
    bytesNeeded_ = bytesNeeded_ || NeedsBytes(i);
  }
  runAt_ = end;
  if (runAt_ < runCount_) {
    return;
  }
  if (bytesNeeded_) {
    runAt_ = 0;
    state_ = State::kSpine;
    return;
  }
  NextRun();
}

void BookProgress::SpineStep() noexcept {
  std::size_t read = 0;
  for (; runAt_ < runCount_ && read < kRecordsPerStep; ++runAt_) {
    const std::size_t i = runAt_;
    if (!NeedsBytes(i)) {
      continue;
    }
    ++read;
    const std::size_t index = runFrom_ + i;
    const std::expected<epub::BundleFile, epub::BundleStatus> file = bundle_->ReadSpine(index);
    if (!file) {
      state_ = State::kFailed;
      return;
    }
    ++recordsRead_;
    const std::uint64_t bytes = file->entry.size;
    if (epub::IsImported(states_[i])) {
      textBytes_ += bytes;
      continue;
    }
    if (wholeBook_) {
      restBytes_ += bytes;
    }
    if (!wholeBook_ || index < chapter_) {
      Count(beforeBytes_, bytes);
    }
  }
  if (runAt_ >= runCount_) {
    NextRun();
  }
}

bool BookProgress::NeedsBytes(std::size_t index) const noexcept {
  if (exact_) {
    return false;
  }
  const epub::ChapterState state = states_[index];
  return !epub::IsImported(state) || (wholeBook_ && HasText(state));
}

void BookProgress::Count(std::uint64_t& sum, std::uint64_t amount) const noexcept {
  sum = back_ ? sum - std::min(sum, amount) : sum + amount;
}

}  // namespace bn::reader
