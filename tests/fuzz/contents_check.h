#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <ranges>
#include <span>
#include <string_view>
#include <vector>

#include "epub/book_bundle.h"
#include "epub/bundle.h"
#include "epub/contents_index.h"
#include "fuzz_support.h"

// The checks of epub::ContentsIndex (epub/contents_index.h) that the `bundle`
// and `book_bundle` targets share.

namespace bn::fuzz {

// CheckContents() skips a table larger than this, to keep an input fast.
constexpr std::size_t kMostContentsBytes = 32768;

// Builds an index of the table of contents in `bundle`, which must be open.
// Compares the index with the entries that this function itself reads from
// `table`, the bytes of that table. The bytes may be damaged. `document` is the
// document whose nearest entry the index must find.
inline void CheckContents(epub::Bundle& bundle, std::span<const std::uint8_t> table, std::size_t document) {
  if (table.size() > kMostContentsBytes) {
    return;
  }
  // Collects the complete entries in the table, at most as many as the bundle's
  // header says.
  const std::size_t said = bundle.Book().contents;
  const auto get16 = [&table](std::size_t at) {
    return static_cast<std::uint16_t>(std::uint32_t{table[at]} | (std::uint32_t{table[at + 1]} << 8U));
  };
  std::vector<epub::ContentsEntry> wanted;
  for (std::size_t at = 0; wanted.size() < said && at + 6 <= table.size();) {
    epub::ContentsEntry entry;
    entry.depth = table[at];
    entry.idBytes = table[at + 1];
    entry.document = get16(at + 2);
    entry.labelBytes = get16(at + 4);
    entry.idAt = static_cast<std::uint32_t>(at + 6);
    entry.labelAt = entry.idAt + entry.idBytes;
    at = std::size_t{entry.labelAt} + entry.labelBytes;
    if (at > table.size()) {
      break;
    }
    wanted.push_back(entry);
  }

  epub::ContentsIndex index;
  index.Begin(bundle, document);
  std::size_t steps = 1;
  while (index.Step()) {
    BN_FUZZ_CHECK(index.Count() == 0, "the index has entries before it is complete");
    ++steps;
  }
  // Every step except the last must read exactly kEntriesPerStep entries.
  BN_FUZZ_CHECK(steps == (wanted.size() / epub::ContentsIndex::kEntriesPerStep) + 1,
                "the index did not take as many steps as its entries need");
  BN_FUZZ_CHECK(index.Count() == wanted.size(), "the index does not have the entries that the table holds");
  BN_FUZZ_CHECK(index.Status() == (wanted.size() == said ? epub::BundleStatus::kOk : epub::BundleStatus::kDamaged),
                "the index does not say whether it has all of the entries");

  // The nearest entry is the document's own first entry. If the document has
  // none, it is the last entry of the latest earlier document that has one.
  std::size_t nearest = 0;
  std::size_t latest = epub::kBundleNoChapter;
  for (const epub::ContentsEntry& entry : wanted) {
    if (entry.document <= document && entry.document != epub::kBundleNoChapter &&
        (latest == epub::kBundleNoChapter || entry.document > latest)) {
      latest = entry.document;
    }
  }
  if (latest != epub::kBundleNoChapter) {
    const auto into = [latest](const epub::ContentsEntry& entry) { return entry.document == latest; };
    nearest =
        latest == document
            ? static_cast<std::size_t>(std::ranges::find_if(wanted, into) - wanted.begin())
            : wanted.size() - 1 -
                  static_cast<std::size_t>(std::ranges::find_if(std::views::reverse(wanted), into) - wanted.rbegin());
  }
  BN_FUZZ_CHECK(index.Nearest() == nearest, "the index found another entry for the document");

  // Reads entries in order, backward, and far apart. The buffer for the label
  // and the ID is short, so that the index must truncate some of them.
  const auto check = [&](std::size_t which) {
    const std::expected<epub::ContentsEntry, epub::BundleStatus> entry = index.Read(which);
    BN_FUZZ_CHECK(entry.has_value() && *entry == wanted[which], "an entry is not what the table holds");
    if (!entry) {
      return;
    }
    std::array<char, 20> room{};
    const auto same = [&table](const std::expected<std::string_view, epub::BundleStatus>& text, std::size_t at,
                               std::size_t bytes) {
      const std::span<const std::uint8_t> held = table.subspan(at, std::min<std::size_t>(bytes, 20));
      return text.has_value() && text->size() == held.size() &&
             std::ranges::equal(*text, held,
                                [](char read, std::uint8_t byte) { return static_cast<std::uint8_t>(read) == byte; });
    };
    BN_FUZZ_CHECK(same(index.ReadLabel(*entry, room), entry->labelAt, entry->labelBytes),
                  "a label is not what the table holds");
    BN_FUZZ_CHECK(same(index.ReadId(*entry, room), entry->idAt, entry->idBytes), "an id is not what the table holds");
  };
  const std::size_t few = std::min<std::size_t>(wanted.size(), 20);
  for (std::size_t i = 0; i < few; ++i) {
    check(i);
  }
  for (std::size_t i = 0; i < few; ++i) {
    check(wanted.size() - 1 - i);
    check((i * 7919) % wanted.size());
  }
  BN_FUZZ_CHECK(index.Read(wanted.size()) == std::unexpected(epub::BundleStatus::kMisused),
                "an entry past the last was read");
}

}  // namespace bn::fuzz
