#include "reader/reading_stats.h"

#include <algorithm>

#include "epub/book_path.h"

namespace bn::reader {

void ReadingStats::OpenBook(std::string_view name, const epub::BundleBook& book) noexcept {
  const auto hash = epub::PathHash(name);
  auto found = std::ranges::find_if(books_, [&](const Book& saved) {
    return saved.name == hash && saved.bytes == book.epubBytes && saved.directory == book.epubDirectoryChecksum;
  });
  if (found == books_.end()) {
    found = books_.end() - 1;
    *found = {.name = hash, .bytes = book.epubBytes, .directory = book.epubDirectoryChecksum, .totals = {}};
  }
  std::rotate(books_.begin(), found, found + 1);
  open_ = true;
}

bool ReadingStats::CheckpointDue() const noexcept {
  // A forced save from the library can include a visit that has yet to end.
  const auto& book = books_.front();
  return open_ && book.totals.timeUs >= book.attemptedUs && book.totals.timeUs - book.attemptedUs >= kCheckpointUs;
}

void ReadingStats::CloseBook(std::uint64_t now) noexcept {
  EndPage(now);
  open_ = false;
}

std::uint64_t ReadingStats::Visit::Elapsed(std::uint64_t now) const noexcept {
  // A press queued during refresh can predate the page it turns.
  return elapsedUs + (since && now > *since ? now - *since : 0);
}

void ReadingStats::Visit::AddTo(Totals& totals, std::uint64_t now, bool forward) const noexcept {
  const auto elapsed = Elapsed(now);
  if (elapsed < kMinimumUs) {
    return;
  }
  ++totals.pages;
  totals.timeUs += std::min(elapsed, kMaximumUs);
  totals.characters += characters;
  if (forward && elapsed <= kMaximumUs && characters != 0) {
    totals.paceTimeUs += elapsed;
    totals.paceCharacters += characters;
  }
}

void ReadingStats::Pause(std::uint64_t now) noexcept {
  if (visit_ && visit_->since) {
    visit_->elapsedUs = visit_->Elapsed(now);
    visit_->since.reset();
  }
}

void ReadingStats::Resume(std::uint64_t now) noexcept {
  if (visit_ && !visit_->since) {
    visit_->since = now;
  }
}

void ReadingStats::BeginPage(std::uint64_t now, std::uint32_t characters) noexcept {
  visit_ = Visit{.characters = characters, .since = now};
}

void ReadingStats::EndPage(std::uint64_t now, bool forward) noexcept {
  if (visit_) {
    visit_->AddTo(session_, now, forward);
    visit_->AddTo(books_.front().totals, now, forward);
    visit_.reset();
  }
}

ReadingStats::Snapshot ReadingStats::Read(std::uint64_t now) const noexcept {
  Snapshot result{.session = session_, .book = open_ ? books_.front().totals : Totals{}};
  if (visit_) {
    visit_->AddTo(result.session, now, false);
    visit_->AddTo(result.book, now, false);
  }
  return result;
}

}  // namespace bn::reader
