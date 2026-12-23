// The fuzz target for the glyph store (draw/glyph_store.h), over flash that
// is erased at the start or that holds what the input says.
//
// The input:
//
//   byte 0   bits 0 and 1: the shape of a group
//            bits 2 and 3: how many groups the flash has
//            bit 4: the flash begins with bytes of the input in every
//                   group, and is not all erased
//            bit 5: with bit 4, each group begins with the header of its
//                   shape, and the input's bytes follow it
//   with bit 4, a number of two bytes (low byte first), and that many bytes
//   then     requests, four bytes each: what to do, which key, and a
//            number of two bytes (low byte first)
//
//   The keys from 224 on are sixteen pairs, and the two keys of a pair have
//   the same tag, the same group and the same first slot.
//
//   what to do, by the first byte's remainder on division by eight:
//     0, 1  store a value for the key, as long as the number says
//     2, 3  find the key's value
//     4     erase one sector of the group that the number selects
//     5     the power fails during the next write, after as many bytes as
//           the number's low byte says, and comes back after that request
//     6     close the store and open it again, as a restart does
//     7     store a value in two parts
//
// What must hold, whatever the flash holds and whatever the requests are:
//
//   - the store reads nothing outside the flash, and a value that it finds
//     lies inside one group of the flash;
//   - it writes only what flash can store without an erase;
//   - a search examines at most kMostProbes slots in each of two groups;
//   - a value that the store accepted is the key's value, byte for byte,
//     until its group is erased, through any loss of power and any
//     restart;
//   - a value whose writing the power cut short is found whole or not at
//     all;
//   - the store finds nothing for a key that it never accepted a value for,
//     in flash that began erased;
//   - a request to store an acceptable value fails only when the power
//     fails, and reports no room only when neither of the key's groups is
//     erased or has both room for the record and an erased slot within
//     reach;
//   - storing writes at most a header, the record in pieces of kWriteBytes
//     and a slot;
//   - an erase step erases at most one sector, and reports correctly whether
//     the group is then wholly erased.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <vector>

#include "core/nor_flash.h"
#include "draw/glyph_store.h"
#include "fuzz_support.h"

namespace {

using bn::core::MemoryNorFlash;
using bn::draw::GlyphKey;
using bn::draw::GlyphStore;
using bn::draw::GlyphStoreGroup;
using bn::draw::GlyphStoreShape;
using bn::draw::GlyphStoreStatus;

constexpr std::size_t kSector = MemoryNorFlash::kSectorBytes;
constexpr std::array<GlyphStoreShape, 4> kShapes = {{{.groupSectors = 1, .slots = 8},
                                                     {.groupSectors = 1, .slots = 40},
                                                     {.groupSectors = 2, .slots = 3},
                                                     {.groupSectors = 4, .slots = 300}}};
constexpr std::array<std::size_t, 4> kGroups = {1, 2, 3, 5};
// The most requests of an input that the target carries out.
constexpr std::size_t kMostRequests = 400;

struct Known {
  std::vector<std::uint8_t> value;
  std::size_t group = 0;
  bool whole = true;  // False for a value whose writing the power cut short.
};

// Sixteen pairs of glyphs of font 9. The two keys of a pair have the same
// tag, the same group however many groups a flash here has, and the same
// first slot in every shape here: only their bytes in a record tell them
// apart. They are the first such pairs of the font, found by trying its
// glyphs in turn.
constexpr std::size_t kFirstTwin = 224;
constexpr std::array<std::array<std::uint32_t, 2>, 16> kTwins = {{{276208, 524300},
                                                                  {74731, 525270},
                                                                  {275436, 525584},
                                                                  {274620, 525888},
                                                                  {75892, 526409},
                                                                  {277904, 527212},
                                                                  {77151, 527714},
                                                                  {272261, 528761},
                                                                  {79132, 529697},
                                                                  {270726, 530298},
                                                                  {273637, 530969},
                                                                  {81812, 532393},
                                                                  {67053, 533968},
                                                                  {269898, 534710},
                                                                  {68441, 535396},
                                                                  {268361, 536245}}};

GlyphKey KeyOf(std::uint8_t which) noexcept {
  const std::uint32_t number = which;
  if (number >= kFirstTwin) {
    return {.font = 9, .glyph = kTwins[(number - kFirstTwin) / 2][number % 2], .size = 30, .rules = 1};
  }
  return {.font = number & 3U, .glyph = number >> 2U, .size = 30, .rules = 1};
}

std::vector<std::uint8_t> ValueOf(std::uint8_t which, std::size_t length) {
  std::vector<std::uint8_t> value(length);
  std::uint32_t state = (std::uint32_t{which} * 2654435761U) ^ static_cast<std::uint32_t>(length);
  for (std::uint8_t& byte : value) {
    state = state * 1664525U + 1013904223U;
    // Every fourth value is mostly erased bytes, which a record may hold.
    byte = (which % 4 == 3 && (state >> 20U) % 4 != 0) ? std::uint8_t{0xFF} : static_cast<std::uint8_t>(state >> 24U);
  }
  return value;
}

bool Same(std::span<const std::uint8_t> found, const std::vector<std::uint8_t>& value) noexcept {
  return std::ranges::equal(found, value);
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const std::uint32_t choices = input.Byte();
  const GlyphStoreShape shape = kShapes[choices & 3U];
  const std::size_t groups = kGroups[(choices >> 2U) & 3U];
  const std::size_t groupBytes = shape.groupSectors * kSector;
  const std::size_t tableEnd = 16 + std::size_t{shape.slots} * 8;
  const bool erasedAtStart = (choices & 0x10U) == 0;

  // No margin: the sanitizer reports a read past either end.
  std::vector<std::uint8_t> memory(groups * groupBytes, 0xFF);
  if (!erasedAtStart) {
    const std::span<const std::uint8_t> bytes = input.Take(input.Number16());
    for (std::size_t group = 0; group < groups; ++group) {
      std::size_t at = group * groupBytes;
      if ((choices & 0x20U) != 0) {
        const std::array<std::uint8_t, 8> header = {'B',
                                                    'N',
                                                    'G',
                                                    'S',
                                                    2,
                                                    shape.groupSectors,
                                                    static_cast<std::uint8_t>(shape.slots & 0xFFU),
                                                    static_cast<std::uint8_t>(shape.slots >> 8U)};
        for (std::size_t i = 0; i < header.size(); ++i) {
          memory[at + i] = header[i];
          memory[at + header.size() + i] = static_cast<std::uint8_t>(~header[i]);
        }
        at += 16;
      }
      const std::size_t count = std::min(bytes.size(), groupBytes - 16);
      std::copy_n(bytes.begin(), count, memory.begin() + static_cast<std::ptrdiff_t>(at));
    }
  }
  MemoryNorFlash flash(memory);
  GlyphStore store;
  BN_FUZZ_CHECK(store.Open(flash, shape) == GlyphStoreStatus::kOk, "the store did not open");
  BN_FUZZ_CHECK(store.Groups() == groups, "the store has another number of groups");

  std::map<std::uint8_t, Known> known;
  const std::uint8_t* const begin = flash.Bytes().data();

  // Checks a value that the store found, and returns whether it is the
  // value that the target expects for the key.
  const auto found = [&](GlyphStore& from, std::uint8_t which) {
    const std::span<const std::uint8_t> value = from.Find(KeyOf(which));
    BN_FUZZ_CHECK(from.LastSteps() <= 2 * GlyphStore::kMostProbes, "a search examined too many slots");
    const auto expected = known.find(which);
    if (value.empty()) {
      BN_FUZZ_CHECK(expected == known.end() || !expected->second.whole, "the store lost a value");
      if (expected != known.end()) {
        known.erase(expected);
      }
      return false;
    }
    const auto offset = static_cast<std::size_t>(value.data() - begin);
    const std::size_t group = from.LastGroup();
    BN_FUZZ_CHECK(
        group < groups && offset >= group * groupBytes + tableEnd && offset + value.size() < (group + 1) * groupBytes,
        "a value does not lie among its group's records");
    BN_FUZZ_CHECK(value.size() <= GlyphStore::kMostValueBytes, "a value is too long");
    if (expected == known.end()) {
      BN_FUZZ_CHECK(!erasedAtStart, "the store found a value that nothing stored");
      return true;
    }
    BN_FUZZ_CHECK(Same(value, expected->second.value), "a value changed");
    BN_FUZZ_CHECK(expected->second.whole ? group == expected->second.group : true, "a value moved");
    expected->second.whole = true;
    expected->second.group = group;
    return true;
  };

  bool cut = false;
  for (std::size_t request = 0; request < kMostRequests && !input.Empty(); ++request) {
    const std::uint8_t what = input.Byte() % 8;
    const std::uint8_t which = input.Byte();
    const std::uint32_t number = input.Number16();
    switch (what) {
      case 0:
      case 1:
      case 7: {
        const std::size_t length = (number & 0x8000U) != 0 ? number % 17000 : number % 600;
        const std::vector<std::uint8_t> value = ValueOf(which, length);
        const bool acceptable =
            length != 0 && length <= GlyphStore::kMostValueBytes && 19 + length <= groupBytes - tableEnd;
        const bool had = found(store, which);
        const std::size_t writes = flash.Writes();
        const std::size_t split = what == 7 ? std::min<std::size_t>(length, which) : length;
        const GlyphStoreStatus status =
            store.Put(KeyOf(which), std::span(value).first(split), std::span(value).subspan(split));
        BN_FUZZ_CHECK(store.LastSteps() <= 2 * GlyphStore::kMostProbes, "storing examined too many slots");
        BN_FUZZ_CHECK(
            flash.Writes() - writes <= 2 + (19 + length + GlyphStore::kWriteBytes - 1) / GlyphStore::kWriteBytes,
            "storing made too many writes");
        const bool off = flash.PowerIsOff();
        flash.PowerOn();
        cut = false;
        if (!acceptable) {
          BN_FUZZ_CHECK(status == GlyphStoreStatus::kBadValue, "the store took a value it cannot hold");
          break;
        }
        if (had) {
          BN_FUZZ_CHECK(status == GlyphStoreStatus::kPresent, "the store stored a second value for a key");
          break;
        }
        if (status == GlyphStoreStatus::kOk || status == GlyphStoreStatus::kAside) {
          const std::size_t own = store.GroupOf(KeyOf(which));
          BN_FUZZ_CHECK(store.LastGroup() == (status == GlyphStoreStatus::kOk ? own : (own + 1) % groups),
                        "the value went to another group than the store reports");
          known[which] = Known{.value = value, .group = store.LastGroup()};
          BN_FUZZ_CHECK(found(store, which), "the store does not find what it stored");
          break;
        }
        if (status == GlyphStoreStatus::kFailed) {
          BN_FUZZ_CHECK(off, "storing failed with the power on");
          known[which] = Known{.value = value, .whole = false};
          // A store may not rely on what it knew before the write failed.
          found(store, which);
          break;
        }
        BN_FUZZ_CHECK(status == GlyphStoreStatus::kFull, "storing ended in a status that it cannot have");
        const std::size_t own = store.GroupOf(KeyOf(which));
        for (const std::size_t group : {own, (own + 1) % groups}) {
          const GlyphStoreGroup described = store.Describe(group);
          BN_FUZZ_CHECK(described.state != GlyphStoreGroup::State::kErased, "no room, beside an erased group");
          const std::size_t reach = std::min<std::size_t>(GlyphStore::kMostProbes, shape.slots);
          BN_FUZZ_CHECK(described.state != GlyphStoreGroup::State::kOpen || described.bytesFree < 19 + length ||
                            described.slotsWritten >= reach,
                        "no room, in a group with room and a slot");
        }
        break;
      }
      case 2:
      case 3:
        found(store, which);
        break;
      case 4: {
        const std::size_t group = number % groups;
        const std::size_t erases = flash.Erases();
        const GlyphStoreStatus status = store.EraseStep(group);
        BN_FUZZ_CHECK(flash.Erases() - erases <= 1, "a step erased more than one sector");
        BN_FUZZ_CHECK(status == GlyphStoreStatus::kOk || status == GlyphStoreStatus::kMore, "an erase failed");
        const bool erased = std::ranges::all_of(flash.Bytes().subspan(group * groupBytes, groupBytes),
                                                [](std::uint8_t byte) { return byte == 0xFF; });
        BN_FUZZ_CHECK(erased == (status == GlyphStoreStatus::kOk), "a step misreported whether the group is erased");
        BN_FUZZ_CHECK(store.Describe(group).state != GlyphStoreGroup::State::kOpen,
                      "a group is open after an erase step");
        std::erase_if(known, [group](const auto& entry) { return !entry.second.whole || entry.second.group == group; });
        break;
      }
      case 5:
        if (!cut) {
          flash.CutPowerAfter(number & 0xFFU, static_cast<std::uint8_t>(number >> 8U));
          cut = true;
        }
        break;
      default:
        BN_FUZZ_CHECK(store.Open(flash, shape) == GlyphStoreStatus::kOk, "the store did not open again");
        break;
    }
    BN_FUZZ_CHECK(flash.Refused() == 0, "the store wrote what flash cannot store without an erase");
  }
  flash.PowerOn();
  // Everything that was stored is there at the end, in a store that has
  // read nothing yet.
  GlyphStore last;
  BN_FUZZ_CHECK(last.Open(flash, shape) == GlyphStoreStatus::kOk, "the store did not open");
  const std::map<std::uint8_t, Known> atEnd = known;
  for (const auto& [which, value] : atEnd) {
    found(last, which);
  }
  return 0;
}
