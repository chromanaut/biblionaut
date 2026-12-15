#include "unicode/case.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>

namespace bn::unicode {
namespace {

// The data that case.cmake extracted from Unicode's data, as it wrote it:
// the characters with a simple uppercase or lowercase mapping, in order;
// the characters whose titlecase mapping is not their uppercase mapping;
// and the mappings to more than one character, by kind and then by
// character. The program holds only the tables that the code below packs
// from them.
struct RawMapping {
  std::uint32_t character;
  std::uint32_t mapped;
};
struct RawLong {
  std::uint32_t kind;  // A Case, as a number.
  std::uint32_t character;
  std::uint32_t first;
  std::uint32_t second;
  std::uint32_t third;  // 0 where the character maps to two.
};
constexpr auto kRawUpper = std::to_array<RawMapping>({
#include "case_upper.inc"
});
constexpr auto kRawLower = std::to_array<RawMapping>({
#include "case_lower.inc"
});
constexpr auto kRawTitle = std::to_array<RawMapping>({
#include "case_title.inc"
});
constexpr auto kRawLong = std::to_array<RawLong>({
#include "case_long.inc"
});

// A plane of 65,536 characters, within which every mapping stays.
constexpr std::uint32_t kPlaneMask = 0xFFFF;

// The difference between a character and what it maps to, modulo the
// plane's size: added to the character's place in its plane, it gives the
// place of the character it maps to.
constexpr std::uint16_t DeltaOf(const RawMapping& m) { return static_cast<std::uint16_t>(m.mapped - m.character); }

// The runs of a mapping: characters one after another, or every other one,
// that each map to the character the same distance away. Each run's head
// packs its first character (from bit 8), its length less one (seven bits
// from bit 1), and whether it takes every other character (bit 0). Its
// delta is at the same index of `deltas`.
constexpr std::uint32_t kFirstShift = 8;
constexpr std::uint32_t kLengthShift = 1;
constexpr std::uint32_t kMostRun = 128;

template <std::size_t N>
struct Runs {
  std::array<std::uint32_t, N> heads{};
  std::array<std::uint16_t, N> deltas{};
  std::size_t count = 0;
};

// The runs of a mapping, in an array as large as the mapping, of which the
// first `count` are used.
template <std::size_t N>
constexpr Runs<N> MakeRuns(const std::array<RawMapping, N>& raw) {
  Runs<N> runs;
  std::uint32_t first = 0;
  std::uint32_t length = 0;
  std::uint32_t stride = 1;
  std::uint16_t delta = 0;
  const auto end = [&] {
    runs.heads[runs.count] = (first << kFirstShift) | ((length - 1) << kLengthShift) | (stride == 2 ? 1U : 0U);
    runs.deltas[runs.count] = delta;
    ++runs.count;
  };
  for (const RawMapping& m : raw) {
    if (length > 0 && length < kMostRun && DeltaOf(m) == delta) {
      const std::uint32_t last = first + ((length - 1) * stride);
      if (length == 1 && (m.character == last + 1 || m.character == last + 2)) {
        stride = m.character - last;
        ++length;
        continue;
      }
      if (length > 1 && m.character == last + stride) {
        ++length;
        continue;
      }
    }
    if (length > 0) {
      end();
    }
    first = m.character;
    length = 1;
    stride = 1;
    delta = DeltaOf(m);
  }
  if (length > 0) {
    end();
  }
  return runs;
}

// The runs of a mapping, in arrays of their own size.
template <std::size_t N>
struct RunTable {
  std::array<std::uint32_t, N> heads{};
  std::array<std::uint16_t, N> deltas{};
};

template <const auto& Raw>
constexpr auto Packed() {
  constexpr auto kAll = MakeRuns(Raw);
  RunTable<kAll.count> table;
  std::copy_n(kAll.heads.begin(), kAll.count, table.heads.begin());
  std::copy_n(kAll.deltas.begin(), kAll.count, table.deltas.begin());
  return table;
}

constexpr auto kUpper = Packed<kRawUpper>();
constexpr auto kLower = Packed<kRawLower>();
constexpr auto kTitle = Packed<kRawTitle>();

// The mappings to more than one character: in the order of kRawLong, each
// as the character and the characters it maps to, with a 0 after the
// second where there are two. kLongFrom[kind] is the index at which a
// kind's mappings begin, and kLongFrom[kind + 1] where they end.
struct LongMapping {
  std::uint16_t character;
  std::array<std::uint16_t, 3> mapped;
};

constexpr auto kLong = [] {
  std::array<LongMapping, kRawLong.size()> mappings{};
  for (std::size_t i = 0; i < kRawLong.size(); ++i) {
    const RawLong& m = kRawLong[i];
    mappings[i] = {.character = static_cast<std::uint16_t>(m.character),
                   .mapped = {static_cast<std::uint16_t>(m.first), static_cast<std::uint16_t>(m.second),
                              static_cast<std::uint16_t>(m.third)}};
  }
  return mappings;
}();

constexpr std::size_t kKinds = 3;

constexpr auto kLongFrom = [] {
  std::array<std::uint8_t, kKinds + 1> from{};
  for (std::size_t kind = 0; kind <= kKinds; ++kind) {
    from[kind] = static_cast<std::uint8_t>(
        std::count_if(kRawLong.begin(), kRawLong.end(), [kind](const RawLong& m) { return m.kind < kind; }));
  }
  return from;
}();

// Whether the extracted data is in order and fits the packing, so that the
// packing loses nothing. The static_assert below checks it as the program
// compiles; the tests check the tables against Unicode's own files.
template <std::size_t N>
constexpr bool MappingsFit(const std::array<RawMapping, N>& raw) {
  for (std::size_t i = 0; i < N; ++i) {
    const RawMapping& m = raw[i];
    if (m.character > 0x10FFFF || (m.character & ~kPlaneMask) != (m.mapped & ~kPlaneMask) ||
        (i > 0 && m.character <= raw[i - 1].character)) {
      return false;
    }
  }
  return true;
}

constexpr bool Fits() {
  if (!MappingsFit(kRawUpper) || !MappingsFit(kRawLower) || !MappingsFit(kRawTitle) || kRawLong.size() > 255) {
    return false;
  }
  for (std::size_t i = 0; i < kRawLong.size(); ++i) {
    const RawLong& m = kRawLong[i];
    const bool after = i == 0 || m.kind > kRawLong[i - 1].kind ||
                       (m.kind == kRawLong[i - 1].kind && m.character > kRawLong[i - 1].character);
    if (m.kind >= kKinds || !after || m.character > kPlaneMask || m.first == 0 || m.first > kPlaneMask ||
        m.second == 0 || m.second > kPlaneMask || m.third > kPlaneMask) {
      return false;
    }
  }
  return true;
}
static_assert(Fits(), "Unicode's case mappings have one that the tables cannot pack");
static_assert(std::to_underlying(Case::kUpper) == 0 && std::to_underlying(Case::kLower) == 1 &&
                  std::to_underlying(Case::kTitle) == 2,
              "case.cmake numbers the kinds of the long mappings as Case does");

// What a run of `table` maps `character` to, or nothing if no run holds
// it.
template <std::size_t N>
std::optional<std::uint32_t> RunMapped(const RunTable<N>& table, std::uint32_t character) noexcept {
  const auto at = std::upper_bound(table.heads.begin(), table.heads.end(), character,
                                   [](std::uint32_t c, std::uint32_t head) { return c < (head >> kFirstShift); });
  if (at == table.heads.begin()) {
    return std::nullopt;
  }
  const auto index = static_cast<std::size_t>(at - table.heads.begin()) - 1;
  const std::uint32_t head = table.heads[index];
  const std::uint32_t offset = character - (head >> kFirstShift);
  const std::uint32_t stride = (head & 1U) + 1;
  const std::uint32_t length = ((head >> kLengthShift) & (kMostRun - 1)) + 1;
  if (offset >= length * stride || offset % stride != 0) {
    return std::nullopt;
  }
  return (character & ~kPlaneMask) | ((character + table.deltas[index]) & kPlaneMask);
}

}  // namespace

CaseMapping MapCase(std::uint32_t character, Case to) noexcept {
  CaseMapping mapping;
  mapping.characters[0] = character;
  if (character < 0x80) {
    const bool small = character >= 'a' && character <= 'z';
    const bool capital = character >= 'A' && character <= 'Z';
    if (to == Case::kLower ? capital : small) {
      mapping.characters[0] = character ^ 0x20U;
    }
    return mapping;
  }
  const std::size_t kind = std::to_underlying(to);
  const auto from = kLong.begin() + kLongFrom[kind];
  const auto end = kLong.begin() + kLongFrom[kind + 1];
  const auto found =
      std::lower_bound(from, end, character, [](const LongMapping& m, std::uint32_t c) { return m.character < c; });
  if (found != end && found->character == character) {
    mapping.count = found->mapped[2] == 0 ? 2 : 3;
    for (std::size_t i = 0; i < mapping.count; ++i) {
      mapping.characters[i] = found->mapped[i];
    }
    return mapping;
  }
  std::optional<std::uint32_t> mapped;
  switch (to) {
    case Case::kUpper:
      mapped = RunMapped(kUpper, character);
      break;
    case Case::kLower:
      mapped = RunMapped(kLower, character);
      break;
    case Case::kTitle:
      mapped = RunMapped(kTitle, character);
      if (!mapped) {
        mapped = RunMapped(kUpper, character);
      }
      break;
  }
  if (mapped) {
    mapping.characters[0] = *mapped;
  }
  return mapping;
}

}  // namespace bn::unicode
