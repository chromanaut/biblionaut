#include "epub/xml_batch.h"

#include <algorithm>
#include <cstring>
#include <limits>

namespace bn::epub {

namespace {

// The alignment of a Record, and so of each event.
constexpr std::size_t kAlignment = 4;

constexpr std::size_t Aligned(std::size_t bytes) noexcept { return (bytes + kAlignment - 1) & ~(kAlignment - 1); }

}  // namespace

void XmlBatch::Begin(std::span<std::uint8_t> memory) noexcept {
  static_assert(alignof(Record) == kAlignment && sizeof(Record) == 12);
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the address, to find where records may begin.
  const std::size_t past = reinterpret_cast<std::uintptr_t>(memory.data()) % kAlignment;
  const std::size_t skipped = std::min(past == 0 ? 0 : kAlignment - past, memory.size());
  // A record stores the length of an event in 16 bits.
  constexpr std::size_t kMost = std::numeric_limits<std::uint16_t>::max() / kAlignment * kAlignment;
  memory_ = memory.subspan(skipped, std::min(memory.size() - skipped, kMost));
  used_ = 0;
  taken_ = 0;
  afterStart_ = false;
  started_ = {};
}

bool XmlBatch::Add(Kind kind, std::uint32_t byteOffset, std::string_view text, const char* const* pairs) noexcept {
  Record record{.byteOffset = byteOffset, .kind = kind, .sameName = kind == Kind::kEnd && afterStart_};
  std::size_t strings = 0;  // The names and the values: two strings for each attribute.
  std::size_t bytes = sizeof(Record) + (record.sameName ? 0 : text.size());
  if (pairs != nullptr) {
    for (; pairs[strings] != nullptr; ++strings) {
      bytes += sizeof(std::uint16_t) + std::strlen(pairs[strings]) + 1;
    }
  }
  bytes = Aligned(bytes);
  if (bytes > Room()) {
    return false;
  }
  record.bytes = static_cast<std::uint16_t>(bytes);
  record.textBytes = static_cast<std::uint16_t>(record.sameName ? 0 : text.size());
  record.attributes = static_cast<std::uint16_t>(strings / 2);

  std::uint8_t* const event = memory_.data() + used_;
  std::memcpy(event, &record, sizeof(Record));
  std::uint8_t* const starts = event + sizeof(Record);
  std::uint8_t* const first = starts + (strings * sizeof(std::uint16_t));
  std::uint8_t* to = first;
  for (std::size_t i = 0; i < strings; ++i) {
    const auto start = static_cast<std::uint16_t>(to - first);
    std::memcpy(starts + (i * sizeof start), &start, sizeof start);
    const std::size_t length = std::strlen(pairs[i]) + 1;
    std::memcpy(to, pairs[i], length);
    to += length;
  }
  if (record.textBytes != 0) {
    std::memcpy(to, text.data(), text.size());
  }
  used_ += bytes;
  afterStart_ = kind == Kind::kStart;
  return true;
}

XmlBatch::Event XmlBatch::Take() noexcept {
  const std::uint8_t* const at = memory_.data() + taken_;
  Record record;
  std::memcpy(&record, at, sizeof(Record));
  const std::size_t strings = std::size_t{2} * record.attributes;
  // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast): the event as Add() wrote it.
  Event event{.kind = record.kind,
              .byteOffset = record.byteOffset,
              .text = {},
              .strings = reinterpret_cast<const char*>(at + sizeof(Record) + (strings * sizeof(std::uint16_t))),
              .starts = reinterpret_cast<const std::uint16_t*>(at + sizeof(Record)),
              .attributes = record.attributes};
  // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)
  const char* text = event.strings;
  if (strings != 0) {
    text += event.starts[strings - 1];
    text += std::strlen(text) + 1;  // The text follows the last value.
  }
  event.text = record.sameName ? started_ : std::string_view(text, record.textBytes);
  started_ = record.kind == Kind::kStart ? event.text : std::string_view();
  taken_ += record.bytes;
  if (Empty()) {
    // The event's bytes stay valid until the next Add() overwrites them.
    taken_ = 0;
    used_ = 0;
    afterStart_ = false;
  }
  return event;
}

}  // namespace bn::epub
