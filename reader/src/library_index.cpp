#include "reader/library_index.h"

#include <algorithm>
#include <limits>

#include "core/text.h"
#include "core/utf8.h"

namespace bn::reader {
namespace {

constexpr core::SlotKind kKind = {.magic = {'B', 'N', 'L', 'B'}, .version = kLibraryFormat};

// Where a slot holds each part of a record. The slot's sequence number says how
// recently the book was read.
constexpr std::size_t kAtPercent = 6;
constexpr std::size_t kAtExact = 7;
constexpr std::size_t kAtNameBytes = 12;
constexpr std::size_t kAtTitleBytes = 13;
constexpr std::size_t kAtAuthorBytes = 14;
constexpr std::size_t kAtName = 16;
constexpr std::size_t kAtTitle = kAtName + kLibraryNameBytes;
constexpr std::size_t kAtAuthor = kAtTitle + kLibraryTitleBytes;
static_assert(kAtAuthor + kLibraryAuthorBytes <= core::kSlotAtChecksum);
static_assert(kLibraryNameBytes <= std::numeric_limits<std::uint8_t>::max());

constexpr std::uint8_t kMostPercent = 100;
constexpr std::uint8_t kNoPercent = 0xFF;

// As much of `text` as `most` bytes hold, cut at a character.
std::string_view Cut(std::string_view text, std::size_t most) noexcept {
  return text.size() <= most ? text : core::Part(text, 0, core::WholeCharacterBytes(text, most));
}

void Put(core::Slot out, std::size_t at, std::string_view text) noexcept {
  std::ranges::copy(core::BytesOf(text), out.begin() + static_cast<std::ptrdiff_t>(at));
}

}  // namespace

struct LibraryIndex::Memory {
  std::string_view OpenName() const noexcept { return {openName.data(), openNameBytes}; }

  std::array<std::uint8_t, kRecordsPerStep * core::kSlotBytes> page{};
  std::array<Texts, kMostRows> texts{};
  std::array<BookRow, kMostRows> rows{};
  // The open book: its name, empty where there is none, and what is known of it.
  std::array<char, kLibraryNameBytes> openName{};
  std::size_t openNameBytes = 0;
  Texts open{};
};

std::size_t LibraryIndex::MemoryBytes() noexcept { return sizeof(Memory) + alignof(Memory) - 1; }

LibraryIndex::LibraryIndex(core::Storage& storage, ReaderWorkspace* workspace) noexcept
    : storage_(storage), workspace_(workspace) {}

LibraryIndex::~LibraryIndex() = default;

void StoreLibraryRecord(const LibraryRecord& record, std::uint32_t read, core::Slot out) noexcept {
  const std::string_view name = Cut(record.name, kLibraryNameBytes);
  const std::string_view title = Cut(record.row.title, kLibraryTitleBytes);
  const std::string_view author = Cut(record.row.author, kLibraryAuthorBytes);
  std::ranges::fill(out, std::uint8_t{0});
  out[kAtPercent] = record.row.share ? record.row.share->percent : kNoPercent;
  out[kAtExact] = record.row.share && record.row.share->exact ? 1 : 0;
  out[kAtNameBytes] = static_cast<std::uint8_t>(name.size());
  out[kAtTitleBytes] = static_cast<std::uint8_t>(title.size());
  out[kAtAuthorBytes] = static_cast<std::uint8_t>(author.size());
  Put(out, kAtName, name);
  Put(out, kAtTitle, title);
  Put(out, kAtAuthor, author);
  core::SealSlot(kKind, read, out);
}

bool LoadLibraryRecord(core::ConstSlot in, LibraryRecord& record, std::uint32_t& read) noexcept {
  if (!core::SlotIsWhole(kKind, in, read)) {
    return false;
  }
  const std::size_t name = in[kAtNameBytes];
  const std::size_t title = in[kAtTitleBytes];
  const std::size_t author = in[kAtAuthorBytes];
  const std::uint8_t percent = in[kAtPercent];
  if (name == 0 || name > kLibraryNameBytes || title > kLibraryTitleBytes || author > kLibraryAuthorBytes ||
      (percent > kMostPercent && percent != kNoPercent)) {
    return false;
  }
  record.name = core::TextOf(in.subspan(kAtName, name));
  record.row = {.known = true,
                .title = core::TextOf(in.subspan(kAtTitle, title)),
                .author = core::TextOf(in.subspan(kAtAuthor, author)),
                .share = std::nullopt};
  if (percent != kNoPercent) {
    record.row.share = BookProgress::Share{.percent = percent, .exact = in[kAtExact] != 0};
  }
  return true;
}

void LibraryIndex::Copy(const BookRow& row, Texts& texts) noexcept {
  const std::string_view title = Cut(row.title, texts.title.size());
  const std::string_view author = Cut(row.author, texts.author.size());
  std::ranges::copy(title, texts.title.begin());
  std::ranges::copy(author, texts.author.begin());
  texts.titleBytes = static_cast<std::uint8_t>(title.size());
  texts.authorBytes = static_cast<std::uint8_t>(author.size());
  texts.percent = row.share ? row.share->percent : 0;
  texts.hasShare = row.share.has_value();
  texts.exact = row.share && row.share->exact;
  texts.known = row.known;
}

BookRow LibraryIndex::RowOf(const Texts& texts) noexcept {
  BookRow row{.known = texts.known,
              .title = std::string_view(texts.title.data(), texts.titleBytes),
              .author = std::string_view(texts.author.data(), texts.authorBytes),
              .share = std::nullopt};
  if (texts.hasShare) {
    row.share = BookProgress::Share{.percent = texts.percent, .exact = texts.exact};
  }
  return row;
}

void LibraryIndex::SetOpen(const LibraryRecord& record) noexcept {
  ForgetOpen();
  if (record.name.empty() || record.name.size() > kLibraryNameBytes || !TakeMemory()) {
    return;
  }
  std::ranges::copy(record.name, memory_->openName.begin());
  memory_->openNameBytes = record.name.size();
  Copy(record.row, memory_->open);
  memory_->open.known = true;
  unsaved_ = true;
}

void LibraryIndex::ForgetOpen() noexcept {
  if (memory_) {
    memory_->openNameBytes = 0;
  }
  unsaved_ = false;
  saveDue_ = false;
}

bool LibraryIndex::TakeMemory() noexcept {
  if (!memory_) {
    memory_ = MakeIn<Memory>(workspace_ != nullptr && workspace_->Reserved() ? &workspace_->Check() : nullptr);
  }
  return memory_ != nullptr;
}

void LibraryIndex::BeginRead(std::span<const std::string> names) noexcept {
  file_.Close();
  reading_ = false;
  saveDue_ = false;
  names_ = {};
  if (!TakeMemory()) {
    return;
  }
  names_ = names.first(std::min(names.size(), kMostRows));
  const std::string_view open = memory_->OpenName();
  for (std::size_t i = 0; i < names_.size(); ++i) {
    const bool isOpen = !open.empty() && core::SameButForCase(names_[i], open);
    memory_->texts[i] = isOpen ? memory_->open : Texts{};
  }
  at_ = 0;
  records_ = 0;
  openAt_.reset();
  openSame_ = false;
  openRead_ = 0;
  freeAt_.reset();
  oldestAt_ = 0;
  oldestRead_ = std::numeric_limits<std::uint32_t>::max();
  latestRead_ = 0;
  const core::StorageStatus opened = file_.Open(storage_, kPath, core::OpenMode::kRead);
  if (opened != core::StorageStatus::kOk) {
    // Before the first book is left, the card has no index.
    EndRead(opened == core::StorageStatus::kNotFound);
    return;
  }
  records_ = std::min<std::size_t>(file_.Size() / core::kSlotBytes, kMostRecords);
  reading_ = true;
}

bool LibraryIndex::ReadStep() noexcept {
  if (!reading_) {
    return false;
  }
  const std::size_t count = std::min(kRecordsPerStep, records_ - at_);
  const std::span<std::uint8_t> page = std::span(memory_->page).first(count * core::kSlotBytes);
  if (count != 0 && !file_.ReadAt(static_cast<std::uint32_t>(at_ * core::kSlotBytes), page)) {
    EndRead(false);
    return false;
  }
  for (std::size_t i = 0; i < count; ++i) {
    Look(at_ + i, core::ConstSlot(page.subspan(i * core::kSlotBytes, core::kSlotBytes)));
  }
  at_ += count;
  if (at_ == records_) {
    EndRead(true);
    return false;
  }
  return true;
}

void LibraryIndex::Look(std::size_t at, core::ConstSlot slot) noexcept {
  LibraryRecord record;
  std::uint32_t read = 0;
  if (!LoadLibraryRecord(slot, record, read)) {
    if (!freeAt_) {
      freeAt_ = at;
    }
    return;
  }
  latestRead_ = std::max(latestRead_, read);
  if (read < oldestRead_) {
    oldestRead_ = read;
    oldestAt_ = at;
  }
  // No record has an empty name, so none is the open book's where there is none.
  Texts& openTexts = memory_->open;
  const bool open = core::SameButForCase(record.name, memory_->OpenName());
  if (open && !openAt_) {
    openAt_ = at;
    openRead_ = read;
    if (!openTexts.hasShare && record.row.share) {
      openTexts.hasShare = true;
      openTexts.percent = record.row.share->percent;
      openTexts.exact = record.row.share->exact;
    }
    const BookRow now = RowOf(openTexts);
    openSame_ = now.title == record.row.title && now.author == record.row.author && now.share == record.row.share;
  }
  // Where two records name one book, the first is the one that Save() keeps up
  // to date.
  for (std::size_t i = 0; i < names_.size(); ++i) {
    if (!core::SameButForCase(names_[i], record.name)) {
      continue;
    }
    if (open) {
      memory_->texts[i] = openTexts;
    } else if (!memory_->texts[i].known) {
      Copy(record.row, memory_->texts[i]);
    }
  }
}

void LibraryIndex::EndRead(bool whole) noexcept {
  file_.Close();
  reading_ = false;
  for (std::size_t i = 0; i < names_.size(); ++i) {
    memory_->rows[i] = RowOf(memory_->texts[i]);
    memory_->rows[i].isNew = whole && !memory_->rows[i].known;
  }
  // A second visit without a page turned has nothing new to write.
  if (whole && openAt_ && openSame_ && openRead_ == latestRead_) {
    unsaved_ = false;
  }
  saveDue_ = whole && unsaved_;
}

std::span<const BookRow> LibraryIndex::Rows() const noexcept {
  return memory_ && !reading_ ? std::span<const BookRow>(memory_->rows).first(names_.size())
                              : std::span<const BookRow>();
}

core::StorageStatus LibraryIndex::Save() noexcept {
  if (!saveDue_) {
    return core::StorageStatus::kOk;
  }
  saveDue_ = false;
  core::StorageStatus status = file_.Open(storage_, kPath, core::OpenMode::kUpdate);
  if (status == core::StorageStatus::kNotFound) {
    static_cast<void>(core::MakeDirectories(storage_, kReaderFolder));
    status = file_.Open(storage_, kPath, core::OpenMode::kCreate);
  }
  if (status != core::StorageStatus::kOk) {
    return status;
  }
  const std::size_t at = openAt_ ? *openAt_ : freeAt_ ? *freeAt_ : (records_ < kMostRecords ? records_ : oldestAt_);
  const std::uint32_t read = latestRead_ == std::numeric_limits<std::uint32_t>::max() ? latestRead_ : latestRead_ + 1;
  const core::Slot slot = std::span(memory_->page).first<core::kSlotBytes>();
  StoreLibraryRecord({.name = memory_->OpenName(), .row = RowOf(memory_->open)}, read, slot);
  if (!file_.Seek(static_cast<std::uint32_t>(at * core::kSlotBytes)) || !file_.Write(slot) || !file_.Sync()) {
    status = file_.LastStatus() == core::StorageStatus::kOk ? core::StorageStatus::kFailed : file_.LastStatus();
  }
  file_.Close();
  unsaved_ = status != core::StorageStatus::kOk;
  return status;
}

void LibraryIndex::Release() noexcept {
  file_.Close();
  reading_ = false;
  unsaved_ = false;
  saveDue_ = false;
  names_ = {};
  memory_.reset();
}

}  // namespace bn::reader
