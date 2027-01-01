#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "layout/hyphenator.h"

// Helpers for tests of hyphenation. A test writes patterns as TeX does, in the
// lowercase letters a to z: "hy3ph", ".un1", "4m1p". This header finds the
// hyphenation points of a word by laying every pattern over every position
// where it fits. It also builds a simple table of patterns that shares no code
// with the project's builder, and shows a word with a `-` at each break that a
// table allows.

namespace bn::test {

// A parsed pattern: its letters, with a `.` for the start or end of a word, and
// the number before each letter and after the last letter.
struct HyphenPattern {
  std::string letters;
  std::vector<std::uint8_t> numbers;
};

inline HyphenPattern ParseHyphenPattern(std::string_view text) {
  HyphenPattern pattern;
  pattern.numbers.push_back(0);
  for (const char ch : text) {
    if (ch >= '0' && ch <= '9') {
      pattern.numbers.back() = static_cast<std::uint8_t>(ch - '0');
    } else {
      pattern.letters += ch;
      pattern.numbers.push_back(0);
    }
  }
  return pattern;
}

// Returns the hyphenation points that the patterns assign `word`, each as the
// number of letters before it. `word` may hold only lowercase letters.
inline std::vector<std::size_t> PlacesByHand(const std::vector<std::string>& patterns, std::string_view word,
                                             std::size_t leftMin, std::size_t rightMin) {
  const std::string marked = "." + std::string(word) + ".";
  std::vector<std::uint8_t> levels(marked.size() + 1, 0);
  for (const std::string& text : patterns) {
    const HyphenPattern pattern = ParseHyphenPattern(text);
    for (std::size_t at = 0; at + pattern.letters.size() <= marked.size(); ++at) {
      if (marked.compare(at, pattern.letters.size(), pattern.letters) != 0) {
        continue;
      }
      for (std::size_t place = 0; place < pattern.numbers.size(); ++place) {
        levels[at + place] = std::max(levels[at + place], pattern.numbers[place]);
      }
    }
  }
  std::vector<std::size_t> places;
  for (std::size_t before = leftMin; before + rightMin <= word.size(); ++before) {
    if (levels[before + 1] % 2 == 1) {
      places.push_back(before);
    }
  }
  return places;
}

// A character that the table treats as one of the letters a to z.
struct OtherForm {
  std::uint32_t codePoint = 0;
  char letter = 'a';
};

// Returns a table of the patterns for `language`. It stores the trie without
// compressing it: a state for every node that branches, and a separate copy of
// each repeated branch. The table's letters 1 to 26 are a to z in either case.
inline std::vector<std::uint8_t> PlainHyphenTable(const std::vector<std::string>& patterns, std::uint8_t leftMin,
                                                  std::uint8_t rightMin, const std::vector<OtherForm>& others = {},
                                                  std::string_view language = "en") {
  struct Node {
    std::map<std::uint8_t, std::size_t> children;
    std::vector<std::uint8_t> value;  // As it goes into the table; empty if no pattern ends here.
  };
  const auto symbolOf = [](char letter) {
    return letter == '.' ? std::uint8_t{0} : static_cast<std::uint8_t>(letter - 'a' + 1);
  };
  std::vector<Node> nodes(1);
  std::size_t deepest = 1;
  for (const std::string& text : patterns) {
    const HyphenPattern pattern = ParseHyphenPattern(text);
    std::size_t node = 0;
    for (const char letter : pattern.letters) {
      const std::uint8_t symbol = symbolOf(letter);
      if (!nodes[node].children.contains(symbol)) {
        nodes[node].children[symbol] = nodes.size();
        nodes.emplace_back();
      }
      node = nodes[node].children[symbol];
    }
    // The numbers that are not 0, by their position counted back from the
    // pattern's end. If the trie already holds the pattern, each position keeps
    // the larger number.
    std::array<std::uint8_t, 256> byBack{};
    for (std::size_t i = 1; i < nodes[node].value.size(); i += 2) {
      byBack[nodes[node].value[i]] = nodes[node].value[i + 1];
    }
    for (std::size_t place = 0; place < pattern.numbers.size(); ++place) {
      const std::size_t back = pattern.letters.size() - place;
      byBack[back] = std::max(byBack[back], pattern.numbers[place]);
    }
    std::vector<std::uint8_t> value = {0};
    for (std::size_t back = 0; back <= pattern.letters.size(); ++back) {
      if (byBack[back] != 0) {
        value.push_back(static_cast<std::uint8_t>(back));
        value.push_back(byBack[back]);
        ++value[0];
      }
    }
    nodes[node].value = value[0] != 0 ? value : std::vector<std::uint8_t>{};
    deepest = std::max(deepest, pattern.letters.size());
  }

  // Each node that branches is a state. `startOf` holds the index of each
  // state's first edge. The root's state is first.
  std::vector<std::size_t> startOf(nodes.size(), 0xFFFF);
  std::vector<std::size_t> order;
  std::size_t edgeCount = 0;
  std::size_t widest = 1;
  if (!nodes[0].children.empty()) {
    order.push_back(0);
    startOf[0] = 0;
    edgeCount = nodes[0].children.size();
  }
  for (std::size_t at = 0; at < order.size(); ++at) {
    const std::size_t node = order[at];
    widest = std::max(widest, nodes[node].children.size());
    for (const auto& [symbol, child] : nodes[node].children) {
      if (!nodes[child].children.empty()) {
        startOf[child] = edgeCount;
        edgeCount += nodes[child].children.size();
        order.push_back(child);
      }
    }
  }
  std::vector<std::uint8_t> edges;
  std::vector<std::uint8_t> values;
  for (const std::size_t node : order) {
    std::size_t left = nodes[node].children.size();
    for (const auto& [symbol, child] : nodes[node].children) {
      --left;
      std::size_t value = 0;
      if (!nodes[child].value.empty()) {
        value = values.size() + 1;
        values.insert(values.end(), nodes[child].value.begin(), nodes[child].value.end());
      }
      value |= left == 0 ? 0x8000U : 0U;
      edges.push_back(symbol);
      edges.push_back(static_cast<std::uint8_t>(startOf[child] & 0xFFU));
      edges.push_back(static_cast<std::uint8_t>(startOf[child] >> 8U));
      edges.push_back(static_cast<std::uint8_t>(value & 0xFFU));
      edges.push_back(static_cast<std::uint8_t>(value >> 8U));
    }
  }

  // The characters that are letters, in code-point order.
  std::map<std::uint32_t, std::uint8_t> listed;
  for (char letter = 'a'; letter <= 'z'; ++letter) {
    listed[static_cast<std::uint32_t>(letter)] = symbolOf(letter);
    listed[static_cast<std::uint32_t>(letter - 'a' + 'A')] = symbolOf(letter);
  }
  for (const OtherForm& other : others) {
    listed[other.codePoint] = symbolOf(other.letter);
  }

  std::vector<std::uint8_t> table = {'B', 'N', 'H', 'Y', 2, leftMin, rightMin, static_cast<std::uint8_t>(deepest)};
  const auto put16 = [&](std::size_t value) {
    table.push_back(static_cast<std::uint8_t>(value & 0xFFU));
    table.push_back(static_cast<std::uint8_t>(value >> 8U));
  };
  put16(listed.size());
  put16(edgeCount);
  put16(values.size());
  table.push_back(static_cast<std::uint8_t>(widest));
  table.push_back(static_cast<std::uint8_t>(language.size()));
  table.insert(table.end(), language.begin(), language.end());
  for (const auto& [codePoint, symbol] : listed) {
    table.push_back(static_cast<std::uint8_t>(codePoint & 0xFFU));
    table.push_back(static_cast<std::uint8_t>((codePoint >> 8U) & 0xFFU));
    table.push_back(static_cast<std::uint8_t>((codePoint >> 16U) & 0xFFU));
    table.push_back(symbol);
  }
  table.insert(table.end(), edges.begin(), edges.end());
  table.insert(table.end(), values.begin(), values.end());
  return table;
}

// Returns the hyphenation points that a table assigns a stretch of letters,
// each as the number of letters before it. docs/hyphenation.md describes the
// table. `letters` holds the table's letter for each character of the stretch.
//
// From each position, and from the mark at each end of the stretch, the search
// follows states while letters remain. In each state it examines one edge at a
// time, up to the edge marked last or the table's greatest width, and follows
// the first edge for the letter. Hyphenator::Open() must accept the table. The
// function reads nothing outside the table, whatever its edges and values are.
inline std::vector<std::size_t> PlacesByReadingTable(std::span<const std::uint8_t> table,
                                                     std::span<const std::uint8_t> letters) {
  const auto number16 = [&](std::size_t at) { return std::uint32_t{table[at]} | (std::uint32_t{table[at + 1]} << 8U); };
  const std::size_t leftMin = table[5];
  const std::size_t rightMin = table[6];
  const std::size_t deepest = table[7];
  const std::size_t edgeCount = number16(10);
  const std::size_t valueCount = number16(12);
  const std::size_t widest = table[14];
  const std::size_t edges = 16 + table[15] + (number16(8) * 4);
  const std::size_t values = edges + (edgeCount * 5);

  std::vector<std::uint8_t> symbols = {0};
  symbols.insert(symbols.end(), letters.begin(), letters.end());
  symbols.push_back(0);
  std::vector<std::uint8_t> levels(symbols.size() + 1, 0);
  for (std::size_t from = 0; from < symbols.size(); ++from) {
    std::size_t state = 0;
    for (std::size_t step = 0; step < std::min(symbols.size() - from, deepest); ++step) {
      std::size_t taken = edgeCount;
      for (std::size_t n = 0; n < widest && state + n < edgeCount; ++n) {
        const std::size_t at = edges + ((state + n) * 5);
        if (table[at] == symbols[from + step]) {
          taken = state + n;
          break;
        }
        if ((number16(at + 3) & 0x8000U) != 0) {
          break;
        }
      }
      if (taken == edgeCount) {
        break;
      }
      const std::size_t at = edges + (taken * 5);
      // The numbers of the pattern that ends here, if they are inside the
      // values and there are at most as many as a pattern has positions.
      const std::size_t value = number16(at + 3) & 0x7FFFU;
      if (value != 0 && value - 1 < valueCount) {
        const std::size_t count = table[values + value - 1];
        if (count <= deepest + 1 && valueCount - value >= count * 2) {
          for (std::size_t i = 0; i < count; ++i) {
            const std::size_t back = table[values + value + (2 * i)];
            const std::uint8_t number = table[values + value + (2 * i) + 1];
            if (back <= step + 1) {
              levels[from + step + 1 - back] = std::max(levels[from + step + 1 - back], number);
            }
          }
        }
      }
      if (number16(at + 1) == 0xFFFFU) {
        break;
      }
      state = number16(at + 1);
    }
  }
  std::vector<std::size_t> places;
  for (std::size_t before = leftMin; before + rightMin <= letters.size(); ++before) {
    if ((levels[before + 1] & 1U) != 0) {
      places.push_back(before);
    }
  }
  return places;
}

// Returns the hyphenation points that an open table assigns `word`, each as the
// number of bytes before it.
inline std::vector<std::size_t> PlacesByTable(layout::Hyphenator& hyphenator, std::string_view word) {
  std::array<std::uint8_t, layout::Hyphenator::kMaxLetters> places{};
  const std::size_t count = hyphenator.Find(word, places);
  return {places.begin(), places.begin() + static_cast<std::ptrdiff_t>(count)};
}

// Returns `word` with a `-` at each of `places`.
inline std::string ShownBroken(std::string_view word, const std::vector<std::size_t>& places) {
  std::string shown;
  std::size_t next = 0;
  for (std::size_t at = 0; at < word.size(); ++at) {
    if (next < places.size() && places[next] == at) {
      shown += '-';
      ++next;
    }
    shown += word[at];
  }
  return shown;
}

// Returns `word` with a `-` at each break that the table allows, or
// "(not a table)" if Hyphenator::Open() rejects the table.
inline std::string BrokenByTable(std::span<const std::uint8_t> table, std::string_view word) {
  layout::Hyphenator hyphenator;
  if (hyphenator.Open(table) != layout::HyphenStatus::kOk) {
    return "(not a table)";
  }
  return ShownBroken(word, PlacesByTable(hyphenator, word));
}

}  // namespace bn::test
