#include "books/library_index.h"

#include <algorithm>
#include <limits>
#include <new>

#include "core/endian.h"
#include "core/text.h"
#include "core/utf8.h"
#include "epub/book_path.h"
#include "epub/bundle.h"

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
constexpr std::size_t kAtCoverRules = 15;
constexpr std::size_t kAtName = 16;
constexpr std::size_t kAtTitle = kAtName + kLibraryNameBytes;
constexpr std::size_t kAtAuthor = kAtTitle + kLibraryTitleBytes;
constexpr std::size_t kAtEpubBytes = kAtAuthor + kLibraryAuthorBytes;
constexpr std::size_t kAtEpubModified = kAtEpubBytes + sizeof(std::uint32_t);
// The cover of a book that has never been opened, or zeros: the record that a
// bundle has of a picture, its number, how many pictures the book has, and the
// checksum of the EPUB's directory.
constexpr std::size_t kAtCover = kAtEpubModified + sizeof(std::uint32_t);
constexpr std::size_t kAtCoverNumber = kAtCover + epub::kBundleFileBytes;
constexpr std::size_t kAtPictures = kAtCoverNumber + sizeof(std::uint16_t);
constexpr std::size_t kAtDirectoryChecksum = kAtPictures + sizeof(std::uint16_t);
static_assert(kAtDirectoryChecksum + sizeof(std::uint32_t) <= core::kSlotAtChecksum);
static_assert(LibraryIndex::kMostRecords - 1 <= std::numeric_limits<std::uint16_t>::max());
static_assert(kLibraryNameBytes <= std::numeric_limits<std::uint8_t>::max());

constexpr std::uint8_t kMostPercent = 100;
constexpr std::uint8_t kNoPercent = 0xFF;

// How many books Add() has room for in a visit to the library, besides those
// that have a record: the numbers of their names take twice as many bytes.
constexpr std::size_t kMostAdded = 512;

// The number of the name in a record that is not whole.
constexpr std::uint16_t kNoTag = 0;

// A number for a book's name, the same in any case of ASCII letters, that is
// not kNoTag.
std::uint16_t TagOf(std::string_view name) noexcept {
  return static_cast<std::uint16_t>((epub::PathHash(name) % std::numeric_limits<std::uint16_t>::max()) + 1);
}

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
  EpubStamp openEpub{};
  Texts open{};
  std::array<char, kLibraryPartBytes> openPart{};
  std::size_t openPartBytes = 0;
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
  out[kAtCoverRules] = record.coverRules;
  Put(out, kAtName, name);
  Put(out, kAtTitle, title);
  Put(out, kAtAuthor, author);
  core::StoreLe32(out.subspan<kAtEpubBytes, 4>(), record.epub.bytes);
  core::StoreLe32(out.subspan<kAtEpubModified, 4>(), record.epub.modified);
  if (record.cover.Shown()) {
    epub::StoreBundleFile(record.cover.file, out.subspan<kAtCover, epub::kBundleFileBytes>());
    core::StoreLe16(out.subspan<kAtCoverNumber, 2>(), record.cover.number);
    core::StoreLe16(out.subspan<kAtPictures, 2>(), record.cover.pictures);
    core::StoreLe32(out.subspan<kAtDirectoryChecksum, 4>(), record.cover.directoryChecksum);
  }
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
  record.epub = {.bytes = core::LoadLe32(in.subspan<kAtEpubBytes, 4>()),
                 .modified = core::LoadLe32(in.subspan<kAtEpubModified, 4>())};
  record.cover = {.file = epub::LoadBundleFile(in.subspan<kAtCover, epub::kBundleFileBytes>()),
                  .number = core::LoadLe16(in.subspan<kAtCoverNumber, 2>()),
                  .pictures = core::LoadLe16(in.subspan<kAtPictures, 2>()),
                  .epubBytes = record.epub.bytes,
                  .directoryChecksum = core::LoadLe32(in.subspan<kAtDirectoryChecksum, 4>())};
  record.coverRules = in[kAtCoverRules];
  record.row = {.known = true,
                .isNew = read == 0,
                .cover = record.cover.Shown(),
                .title = core::TextOf(in.subspan(kAtTitle, title)),
                .author = core::TextOf(in.subspan(kAtAuthor, author)),
                .share = std::nullopt,
                .changed = false};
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
  texts.isNew = row.isNew;
  texts.cover = row.cover;
  texts.changed = row.changed;
}

BookRow LibraryIndex::RowOf(const Texts& texts) noexcept {
  BookRow row{.known = texts.known,
              .isNew = texts.isNew,
              .cover = texts.cover,
              .title = std::string_view(texts.title.data(), texts.titleBytes),
              .author = std::string_view(texts.author.data(), texts.authorBytes),
              .share = std::nullopt,
              .changed = texts.changed};
  if (texts.hasShare) {
    row.share = BookProgress::Share{.percent = texts.percent, .exact = texts.exact};
  }
  return row;
}

void LibraryIndex::SetOpen(const LibraryRecord& record, std::string_view part) noexcept {
  ForgetOpen();
  if (record.name.empty() || record.name.size() > kLibraryNameBytes || !TakeMemory()) {
    return;
  }
  std::ranges::copy(record.name, memory_->openName.begin());
  memory_->openNameBytes = record.name.size();
  memory_->openEpub = record.epub;
  Copy(record.row, memory_->open);
  const std::string_view cut = Cut(part, memory_->openPart.size());
  std::ranges::copy(cut, memory_->openPart.begin());
  memory_->openPartBytes = cut.size();
  memory_->open.known = true;
  memory_->open.isNew = false;
  unsaved_ = true;
}

std::string_view LibraryIndex::OpenPart() const noexcept {
  return memory_ ? std::string_view(memory_->openPart.data(), memory_->openPartBytes) : std::string_view();
}

void LibraryIndex::ForgetOpen() noexcept {
  if (memory_) {
    memory_->openNameBytes = 0;
    memory_->openPartBytes = 0;
  }
  unsaved_ = false;
  // The pass looks for the open book's record.
  ForgetPass();
}

bool LibraryIndex::TakeMemory() noexcept {
  if (!memory_) {
    memory_ = MakeIn<Memory>(workspace_ != nullptr && workspace_->Reserved() ? &workspace_->Check() : nullptr);
  }
  return memory_ != nullptr;
}

void LibraryIndex::ForgetPass() noexcept {
  file_.Close();
  passBegun_ = false;
  saveDue_ = false;
  tags_.reset();
  tagRoom_ = 0;
  order_ = nullptr;
}

bool LibraryIndex::BeginPass() noexcept {
  ForgetPass();
  at_ = 0;
  records_ = 0;
  openAt_.reset();
  openSame_ = false;
  openRead_ = 0;
  freeAt_.reset();
  oldestAt_ = 0;
  oldestRead_ = std::numeric_limits<std::uint32_t>::max();
  latestRead_ = 0;
  // Before the first visit to the library, the card has no index.
  const core::StorageStatus opened = file_.Open(storage_, kPath, core::OpenMode::kRead);
  if (opened != core::StorageStatus::kOk && opened != core::StorageStatus::kNotFound) {
    return false;
  }
  if (opened == core::StorageStatus::kOk) {
    records_ = std::min<std::size_t>(file_.Size() / core::kSlotBytes, kMostRecords);
  }
  tagRoom_ = std::min(records_ + kMostAdded, kMostRecords);
  tags_.reset(new (std::nothrow) std::uint16_t[tagRoom_]);
  passBegun_ = true;
  return true;
}

void LibraryIndex::BeginOrder(ReadingOrder& order) noexcept {
  ForgetPass();
  BeginRead({});
  if (reading_) {
    order.MakeRoom(records_);
    order_ = &order;
  }
}

void LibraryIndex::BeginRead(std::span<const ListedBook> books) noexcept {
  reading_ = false;
  rowsKnown_ = false;
  books_ = {};
  if (!TakeMemory()) {
    return;
  }
  books_ = books.first(std::min(books.size(), kMostRows));
  openShown_ = false;
  const std::string_view open = memory_->OpenName();
  EpubStamp& openEpub = memory_->openEpub;
  for (std::size_t i = 0; i < books_.size(); ++i) {
    const ListedBook& book = books_[i];
    const bool isOpen = !open.empty() && core::SameButForCase(book.name, open);
    memory_->texts[i] = isOpen ? memory_->open : Texts{};
    openShown_ = openShown_ || isOpen;
    nameTags_[i] = TagOf(book.name);
    if (isOpen && book.epub.bytes == openEpub.bytes) {
      openEpub.modified = book.epub.modified;
    }
  }
  // Without the numbers, nothing says which of the records that the pass has
  // read are these books'.
  if ((!passBegun_ || !tags_) && !BeginPass()) {
    EndRead(false);
    return;
  }
  lookAt_ = 0;
  lookEnd_ = books_.empty() ? 0 : at_;
  reading_ = true;
}

std::optional<std::size_t> LibraryIndex::NextLookup() noexcept {
  const std::size_t end = std::min(lookEnd_, lookAt_ + kTagsPerStep);
  for (; !rowsKnown_ && lookAt_ < end; ++lookAt_) {
    for (std::size_t i = 0; i < books_.size(); ++i) {
      if (tags_[lookAt_] == nameTags_[i] && !memory_->texts[i].known) {
        return lookAt_++;
      }
    }
  }
  return std::nullopt;
}

bool LibraryIndex::ReadRecords(std::size_t at, std::size_t count) noexcept {
  if (!file_.IsOpen() && file_.Open(storage_, kPath, core::OpenMode::kRead) != core::StorageStatus::kOk) {
    return false;
  }
  return file_.ReadAt(static_cast<std::uint32_t>(at * core::kSlotBytes),
                      std::span(memory_->page).first(count * core::kSlotBytes));
}

bool LibraryIndex::ReadStep() noexcept {
  if (!reading_) {
    return false;
  }
  std::size_t from = at_;
  std::size_t count = std::min(kRecordsPerStep, records_ - at_);
  if (const std::optional<std::size_t> lookup = NextLookup()) {
    from = *lookup;
    count = 1;
  } else if (!rowsKnown_ && lookAt_ < lookEnd_) {
    return true;  // Resume the lookup before continuing the pass over the card.
  } else {
    at_ += count;
  }
  if (count != 0 && !ReadRecords(from, count)) {
    EndRead(false);
    return false;
  }
  for (std::size_t i = 0; i < count; ++i) {
    Look(from + i, core::ConstSlot(std::span(memory_->page).subspan(i * core::kSlotBytes, core::kSlotBytes)));
  }
  if (!rowsKnown_ && RowsFound()) {
    SettleRows(false);
  }
  if ((rowsKnown_ || lookAt_ == lookEnd_) && at_ == records_) {
    EndRead(true);
    return false;
  }
  return true;
}

void LibraryIndex::Look(std::size_t at, core::ConstSlot slot) noexcept {
  LibraryRecord record;
  std::uint32_t read = 0;
  const bool whole = LoadLibraryRecord(slot, record, read);
  if (tags_) {
    tags_[at] = whole ? TagOf(record.name) : kNoTag;
  }
  if (!whole) {
    if (!freeAt_) {
      freeAt_ = at;
    }
    return;
  }
  if (order_ != nullptr) {
    order_->Add(record.name, record.epub.bytes, read);
  }
  latestRead_ = std::max(latestRead_, read);
  if (read < oldestRead_) {
    oldestRead_ = read;
    oldestAt_ = at;
  }
  // No record has an empty name, so none is the open book's where there is none.
  const bool open = core::SameButForCase(record.name, memory_->OpenName());
  if (open && !openAt_) {
    LookAtOpen(at, record, read);
  }
  // Where two records name one book, the first is the one that Save() keeps up
  // to date.
  for (std::size_t i = 0; !rowsKnown_ && i < books_.size(); ++i) {
    if (!core::SameButForCase(books_[i].name, record.name)) {
      continue;
    }
    if (open) {
      memory_->texts[i] = memory_->open;
    } else if (!memory_->texts[i].known) {
      LookForRow(books_[i], at, record, read, memory_->texts[i]);
    }
  }
}

void LibraryIndex::LookAtOpen(std::size_t at, const LibraryRecord& record, std::uint32_t read) noexcept {
  openAt_ = at;
  openRead_ = read;
  Texts& texts = memory_->open;
  // How much was read of an EPUB of another size says nothing about this one.
  if (!texts.hasShare && record.row.share && record.epub.bytes == memory_->openEpub.bytes) {
    texts.hasShare = true;
    texts.percent = record.row.share->percent;
    texts.exact = record.row.share->exact;
  }
  const BookRow now = RowOf(texts);
  openSame_ = record.epub == memory_->openEpub && now.title == record.row.title && now.author == record.row.author &&
              now.share == record.row.share;
}

void LibraryIndex::LookForRow(const ListedBook& book, std::size_t at, const LibraryRecord& record, std::uint32_t read,
                              Texts& texts) noexcept {
  const bool sameSize = record.epub.bytes == book.epub.bytes;
  if (sameSize) {
    Copy(record.row, texts);
  } else {
    Copy({.known = true, .isNew = true}, texts);
  }
  texts.changed = record.epub != book.epub || (!record.row.cover && record.coverRules != epub::kCoverRules);
  texts.at = static_cast<std::uint16_t>(at);
  texts.read = sameSize ? read : 0;
}

bool LibraryIndex::RowsFound() const noexcept {
  // The open book's record can still give its row a percentage.
  return (!openShown_ || openAt_ || memory_->open.hasShare) &&
         std::ranges::all_of(std::span(memory_->texts).first(books_.size()), &Texts::known);
}

void LibraryIndex::SettleRows(bool whole) noexcept {
  for (std::size_t i = 0; i < books_.size(); ++i) {
    memory_->rows[i] = RowOf(memory_->texts[i]);
    memory_->rows[i].isNew = memory_->rows[i].isNew || (whole && !memory_->rows[i].known);
  }
  rowsKnown_ = true;
}

void LibraryIndex::EndRead(bool whole) noexcept {
  file_.Close();
  reading_ = false;
  order_ = nullptr;
  SettleRows(whole);
  if (!whole) {
    ForgetPass();
    return;
  }
  // A second visit without a page turned has nothing new to write.
  if (openAt_ && openSame_ && openRead_ != 0 && openRead_ == latestRead_) {
    unsaved_ = false;
  }
  saveDue_ = unsaved_;
}

std::span<const BookRow> LibraryIndex::Rows() const noexcept {
  return rowsKnown_ ? std::span<const BookRow>(memory_->rows).first(books_.size()) : std::span<const BookRow>();
}

core::StorageStatus LibraryIndex::Write(std::size_t at, const LibraryRecord& record, std::uint32_t read) noexcept {
  core::StorageStatus status = file_.Open(storage_, kPath, core::OpenMode::kUpdate);
  if (status == core::StorageStatus::kNotFound) {
    static_cast<void>(core::MakeDirectories(storage_, kReaderFolder));
    status = file_.Open(storage_, kPath, core::OpenMode::kCreate);
  }
  if (status == core::StorageStatus::kOk) {
    const core::Slot slot = std::span(memory_->page).first<core::kSlotBytes>();
    StoreLibraryRecord(record, read, slot);
    if (!file_.Seek(static_cast<std::uint32_t>(at * core::kSlotBytes)) || !file_.Write(slot) || !file_.Sync()) {
      status = file_.LastStatus() == core::StorageStatus::kOk ? core::StorageStatus::kFailed : file_.LastStatus();
    }
    file_.Close();
  }
  if (status != core::StorageStatus::kOk) {
    // Nothing says what the file holds now.
    ForgetPass();
    return status;
  }
  if (freeAt_ == at) {
    freeAt_.reset();
  }
  if (at == records_) {
    ++records_;
    ++at_;
  }
  if (at < tagRoom_ && tags_) {
    tags_[at] = TagOf(record.name);
  } else {
    ForgetPass();
  }
  return status;
}

core::StorageStatus LibraryIndex::Save() noexcept {
  if (!saveDue_) {
    return core::StorageStatus::kOk;
  }
  saveDue_ = false;
  const std::size_t at = openAt_ ? *openAt_ : freeAt_ ? *freeAt_ : (records_ < kMostRecords ? records_ : oldestAt_);
  const std::uint32_t read = latestRead_ == std::numeric_limits<std::uint32_t>::max() ? latestRead_ : latestRead_ + 1;
  const core::StorageStatus status =
      Write(at, {.name = memory_->OpenName(), .epub = memory_->openEpub, .row = RowOf(memory_->open)}, read);
  unsaved_ = status != core::StorageStatus::kOk;
  if (!unsaved_) {
    openAt_ = at;
    openSame_ = true;
    openRead_ = read;
    latestRead_ = read;
  }
  return status;
}

bool LibraryIndex::CanAdd() const noexcept {
  return memory_ && tags_ && PassDone() && (freeAt_ || records_ < tagRoom_);
}

bool LibraryIndex::MayHold(std::string_view name) const noexcept {
  if (!tags_) {
    return true;
  }
  const std::span<const std::uint16_t> read(tags_.get(), at_);
  return std::ranges::find(read, TagOf(name)) != read.end();
}

core::StorageStatus LibraryIndex::Add(const LibraryRecord& record) noexcept {
  BookRow row = record.row;
  row.known = true;
  row.isNew = true;
  row.share.reset();
  row.changed = false;
  row.cover = false;  // Until the card has it.
  std::optional<std::size_t> replaced;
  std::optional<std::size_t> shown;
  std::uint32_t read = 0;
  for (std::size_t i = 0; rowsKnown_ && i < books_.size(); ++i) {
    Texts& texts = memory_->texts[i];
    if (!core::SameButForCase(books_[i].name, record.name) || (texts.known && !texts.changed)) {
      continue;
    }
    if (texts.changed) {
      const BookRow before = RowOf(texts);
      row.isNew = before.isNew;
      row.share = before.share;
      read = texts.read;
      // In a full file, the open book may have taken the record's place since.
      if (openAt_ != texts.at) {
        replaced = texts.at;
      }
    }
    Copy(row, texts);
    memory_->rows[i] = RowOf(texts);
    shown = i;
  }
  if (record.name.empty() || record.name.size() > kLibraryNameBytes) {
    return core::StorageStatus::kBadPath;
  }
  if (!replaced && !CanAdd()) {
    return core::StorageStatus::kNoSpace;
  }
  const std::size_t at = replaced ? *replaced : (freeAt_ ? *freeAt_ : records_);
  const core::StorageStatus status =
      Write(at, {.name = record.name, .epub = record.epub, .row = row, .cover = record.cover}, read);
  if (shown && status == core::StorageStatus::kOk) {
    Texts& texts = memory_->texts[*shown];
    texts.at = static_cast<std::uint16_t>(at);
    texts.cover = record.cover.Shown();
    memory_->rows[*shown].cover = texts.cover;
  }
  return status;
}

std::optional<EpubCover> LibraryIndex::ReadCover(std::size_t row) noexcept {
  if (reading_ || !rowsKnown_ || row >= books_.size() || !memory_->texts[row].cover) {
    return std::nullopt;
  }
  const bool read = ReadRecords(memory_->texts[row].at, 1);
  file_.Close();
  LibraryRecord record;
  std::uint32_t number = 0;
  if (!read || !LoadLibraryRecord(std::span(memory_->page).first<core::kSlotBytes>(), record, number) ||
      !core::SameButForCase(record.name, books_[row].name) || record.epub != books_[row].epub ||
      !record.cover.Shown()) {
    return std::nullopt;
  }
  return record.cover;
}

void LibraryIndex::Release() noexcept {
  ForgetPass();
  reading_ = false;
  rowsKnown_ = false;
  unsaved_ = false;
  books_ = {};
  memory_.reset();
}

}  // namespace bn::reader
