#include "hyphen/pack.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "core/endian.h"
#include "core/text.h"
#include "core/utf8.h"
#include "layout/hyphenator.h"

namespace bn::hyphen_tool {

namespace {

// The limits and the constants of the table's format (docs/hyphenation.md).
constexpr std::size_t kMostLetters = 254;
constexpr std::size_t kMostEdges = 0xFFFF;
constexpr std::size_t kMostValueBytes = 0x7FFE;
constexpr std::uint32_t kNoNext = 0xFFFF;
constexpr std::uint32_t kLastEdge = 0x8000;
// The numbers of an exception. They are higher than the digits of a pattern, so
// no pattern can change them. As in a pattern, an odd number allows a break.
constexpr std::uint8_t kNeverBreak = 14;
constexpr std::uint8_t kMayBreak = 15;

// A letter's number in the table, or kWordEnd.
using Symbol = std::uint8_t;
constexpr Symbol kWordEnd = 0;

// A pattern's numbers other than 0, in order from the pattern's end. Each pair
// is the position, as a count of letters back from the end, and the number.
using Value = std::vector<std::pair<std::uint8_t, std::uint8_t>>;

// A sequence of code points from an input, and the line that it is on.
struct Token {
  std::vector<std::uint32_t> characters;
  std::size_t line = 0;
};

std::string OnLine(std::size_t line, const std::string& what) { return "line " + std::to_string(line) + ": " + what; }

bool IsSpace(std::uint32_t character) { return character < 0x80U && core::IsAsciiSpace(static_cast<char>(character)); }

// Splits text into tokens at white space, and ignores everything from a `%` to
// the end of the line. With `byLine`, each token is a whole line without its
// spaces.
bool Tokens(std::string_view text, bool byLine, std::vector<Token>& tokens, std::string& error) {
  Token token;
  std::size_t line = 1;
  bool inComment = false;
  const auto end = [&] {
    if (!token.characters.empty()) {
      tokens.push_back(token);
      token.characters.clear();
    }
  };
  for (std::size_t at = 0; at < text.size();) {
    const core::Character read = core::CharacterAt(text, at);
    if (!read.good) {
      error = OnLine(line, "the text is not valid UTF-8");
      return false;
    }
    const std::uint32_t character = read.codePoint;
    at += read.bytes;
    if (character == '\n') {
      end();
      ++line;
      inComment = false;
    } else if (inComment) {
      // Skip it.
    } else if (character == '%') {
      inComment = true;
    } else if (IsSpace(character)) {
      if (!byLine) {
        end();
      }
    } else {
      if (token.characters.empty()) {
        token.line = line;
      }
      token.characters.push_back(character);
    }
  }
  end();
  return true;
}

// A parsed pattern. `numbers` has one element for the position before each
// letter, and one for the position after the last.
struct Pattern {
  std::vector<std::uint32_t> letters;  // 0 for the end of a word.
  std::vector<std::uint8_t> numbers;
};

bool ReadPattern(const Token& token, Pattern& pattern, std::string& error) {
  pattern = Pattern{};
  pattern.numbers.push_back(0);
  bool numbered = false;  // Whether the current position already has a number.
  for (std::size_t i = 0; i < token.characters.size(); ++i) {
    const std::uint32_t character = token.characters[i];
    if (character >= '0' && character <= '9') {
      if (numbered) {
        error = OnLine(token.line, "a pattern has two numbers at one place");
        return false;
      }
      pattern.numbers.back() = static_cast<std::uint8_t>(character - '0');
      numbered = true;
      continue;
    }
    if (character == '.') {
      const bool first = pattern.letters.empty() && !numbered;
      const bool last = i + 1 == token.characters.size();
      if (!first && !last) {
        error = OnLine(token.line, "a pattern has a `.` that is not at either end");
        return false;
      }
      pattern.letters.push_back(0);
    } else {
      pattern.letters.push_back(character);
    }
    pattern.numbers.push_back(0);
    numbered = false;
  }
  if (std::ranges::none_of(pattern.letters, [](std::uint32_t letter) { return letter != 0; })) {
    error = OnLine(token.line, "a pattern has no letters");
    return false;
  }
  return true;
}

// Converts an exception to a pattern that matches only the whole word, with a
// number at every position between two letters.
bool ReadException(const Token& token, Pattern& pattern, std::string& error) {
  pattern = Pattern{};
  pattern.letters.push_back(0);
  pattern.numbers = {0, 0};
  for (const std::uint32_t character : token.characters) {
    if (character == '-') {
      if (pattern.letters.size() < 2 || pattern.numbers.back() == kMayBreak) {
        error = OnLine(token.line, "an exception has a `-` with no letter before it");
        return false;
      }
      pattern.numbers.back() = kMayBreak;
      continue;
    }
    if (character == '.' || (character >= '0' && character <= '9')) {
      error = OnLine(token.line, "an exception must be a word with a `-` at each place where it may be broken");
      return false;
    }
    pattern.letters.push_back(character);
    pattern.numbers.push_back(kNeverBreak);
  }
  if (pattern.letters.size() < 2) {
    error = OnLine(token.line, "an exception has no letters");
    return false;
  }
  if (pattern.numbers.back() == kMayBreak) {
    error = OnLine(token.line, "an exception has a `-` with no letter after it");
    return false;
  }
  // The positions before the first letter and after the last need no number.
  pattern.numbers[1] = 0;
  pattern.numbers.back() = 0;
  pattern.letters.push_back(0);
  pattern.numbers.push_back(0);
  return true;
}

// A node of the tree of patterns, before Packer merges identical branches.
struct Node {
  std::map<Symbol, std::size_t> children;
  Value value;
};

// An edge holds its letter, one more than the offset of its pattern's numbers
// (or 0 if no pattern ends there), and the index of the next state (or
// kNoNext).
using Edge = std::tuple<Symbol, std::uint32_t, std::uint32_t>;
using State = std::vector<Edge>;

class Packer {
 public:
  explicit Packer(Packed& packed) : packed_(packed) { nodes_.emplace_back(); }

  void Add(const std::vector<Symbol>& symbols, const std::vector<std::uint8_t>& numbers) {
    std::size_t node = 0;
    for (const Symbol symbol : symbols) {
      const auto found = nodes_[node].children.find(symbol);
      if (found != nodes_[node].children.end()) {
        node = found->second;
      } else {
        nodes_.emplace_back();
        nodes_[node].children[symbol] = nodes_.size() - 1;
        node = nodes_.size() - 1;
      }
    }
    // If a pattern occurs twice, each position gets the larger number.
    std::array<std::uint8_t, 256> byBack{};
    for (const auto& [back, number] : nodes_[node].value) {
      byBack[back] = number;
    }
    for (std::size_t place = 0; place < numbers.size(); ++place) {
      const std::size_t back = symbols.size() - place;
      byBack[back] = std::max(byBack[back], numbers[place]);
    }
    nodes_[node].value.clear();
    for (std::size_t back = 0; back <= symbols.size(); ++back) {
      if (byBack[back] != 0) {
        nodes_[node].value.emplace_back(static_cast<std::uint8_t>(back), byBack[back]);
      }
    }
    packed_.deepest = std::max(packed_.deepest, symbols.size());
  }

  // Converts the tree to states without duplicates, and writes their edges and
  // values. Returns false, and sets the error, if they do not fit in a table.
  bool Write(std::vector<std::uint8_t>& edges, std::vector<std::uint8_t>& values) {
    const std::uint32_t root = StatesOfTheTree();
    if (!packed_.error.empty()) {
      return false;
    }
    packed_.edgesUnshared = nodes_.size() - 1;
    if (root == kNoNext) {
      packed_.widest = 1;
      values = values_;
      return true;
    }
    // The first edge of each state. The root must be first, because the
    // hyphenator begins at edge 0. The others follow in breadth-first order.
    std::vector<std::uint32_t> startOf(states_.size(), kNoNext);
    std::vector<std::uint32_t> order = {root};
    std::size_t total = states_[root].size();
    startOf[root] = 0;
    for (std::size_t at = 0; at < order.size(); ++at) {
      // By index, not by reference: `order` grows during this loop.
      const std::uint32_t state = order[at];
      for (const Edge& edge : states_[state]) {
        const std::uint32_t next = std::get<2>(edge);
        if (next != kNoNext && startOf[next] == kNoNext) {
          startOf[next] = static_cast<std::uint32_t>(total);
          total += states_[next].size();
          order.push_back(next);
        }
      }
    }
    if (total > kMostEdges) {
      packed_.error = "too many patterns: they need " + std::to_string(total) + " edges, and a table holds at most " +
                      std::to_string(kMostEdges);
      return false;
    }
    for (const std::uint32_t state : order) {
      const State& leaving = states_[state];
      packed_.widest = std::max(packed_.widest, leaving.size());
      for (std::size_t n = 0; n < leaving.size(); ++n) {
        const auto& [symbol, value, next] = leaving[n];
        const std::uint32_t nextAt = next == kNoNext ? kNoNext : startOf[next];
        const std::uint32_t valueAndLast = value | (n + 1 == leaving.size() ? kLastEdge : 0U);
        edges.push_back(symbol);
        edges.push_back(static_cast<std::uint8_t>(nextAt & 0xFFU));
        edges.push_back(static_cast<std::uint8_t>(nextAt >> 8U));
        edges.push_back(static_cast<std::uint8_t>(valueAndLast & 0xFFU));
        edges.push_back(static_cast<std::uint8_t>(valueAndLast >> 8U));
      }
    }
    packed_.states = order.size();
    packed_.edges = total;
    values = values_;
    return true;
  }

 private:
  // Builds a state for each node that has children, or reuses an identical
  // state. Returns the root's state, or kNoNext if the tree is empty. Add()
  // creates a node after its parent, so a loop from the last node to the first
  // reaches the children of a node before the node.
  std::uint32_t StatesOfTheTree() {
    std::vector<std::uint32_t> stateOf(nodes_.size(), kNoNext);
    for (std::size_t node = nodes_.size(); node-- > 0;) {
      if (nodes_[node].children.empty()) {
        continue;
      }
      State state;
      state.reserve(nodes_[node].children.size());
      for (const auto& [symbol, child] : nodes_[node].children) {
        state.emplace_back(symbol, ValueOf(nodes_[child].value), stateOf[child]);
      }
      const auto [found, added] = stateIds_.try_emplace(state, static_cast<std::uint32_t>(states_.size()));
      if (added) {
        states_.push_back(state);
      }
      stateOf[node] = found->second;
    }
    return stateOf[0];
  }

  // Returns one more than the offset of `value` in values_, or 0 if `value` is
  // empty. Adds it to values_ unless an identical one is already there.
  std::uint32_t ValueOf(const Value& value) {
    if (value.empty()) {
      return 0;
    }
    const auto [found, added] = valueIds_.try_emplace(value, static_cast<std::uint32_t>(values_.size() + 1));
    if (added) {
      values_.push_back(static_cast<std::uint8_t>(value.size()));
      for (const auto& [back, number] : value) {
        values_.push_back(back);
        values_.push_back(number);
      }
      if (values_.size() > kMostValueBytes && packed_.error.empty()) {
        packed_.error = "too many patterns: their numbers need more than " + std::to_string(kMostValueBytes) + " bytes";
      }
    }
    return found->second;
  }

  Packed& packed_;
  std::vector<Node> nodes_;
  std::map<State, std::uint32_t> stateIds_;
  std::vector<State> states_;
  std::map<Value, std::uint32_t> valueIds_;
  std::vector<std::uint8_t> values_;
};

// Appends the low 16 bits of `value`.
void Put16(std::vector<std::uint8_t>& bytes, std::size_t value) {
  bytes.resize(bytes.size() + 2);
  core::StoreLe16(bytes, bytes.size() - 2, static_cast<std::uint16_t>(value));
}

}  // namespace

Packed Pack(std::string_view patterns, std::string_view exceptions, std::string_view letters,
            const PackOptions& options) {
  Packed packed;
  if (options.leftMin == 0 || options.rightMin == 0) {
    packed.error = "a break needs at least one letter before it and one after it";
    return packed;
  }

  // The patterns and the exceptions, both as patterns.
  std::vector<Pattern> all;
  std::vector<Token> tokens;
  if (!Tokens(patterns, false, tokens, packed.error)) {
    packed.error = "patterns, " + packed.error;
    return packed;
  }
  for (const Token& token : tokens) {
    Pattern pattern;
    if (!ReadPattern(token, pattern, packed.error)) {
      packed.error = "patterns, " + packed.error;
      return packed;
    }
    all.push_back(pattern);
  }
  packed.patterns = all.size();
  tokens.clear();
  if (!Tokens(exceptions, false, tokens, packed.error)) {
    packed.error = "exceptions, " + packed.error;
    return packed;
  }
  for (const Token& token : tokens) {
    Pattern pattern;
    if (!ReadException(token, pattern, packed.error)) {
      packed.error = "exceptions, " + packed.error;
      return packed;
    }
    all.push_back(pattern);
  }
  packed.exceptions = all.size() - packed.patterns;

  // The language's letters are those in the patterns, the exceptions, and the
  // list of letters. Their numbers follow the order of their code points.
  tokens.clear();
  if (!Tokens(letters, true, tokens, packed.error)) {
    packed.error = "letters, " + packed.error;
    return packed;
  }
  std::map<std::uint32_t, Symbol> symbolOf;
  for (const Pattern& pattern : all) {
    for (const std::uint32_t letter : pattern.letters) {
      if (letter != 0) {
        symbolOf[letter] = 0;
      }
    }
  }
  for (const Token& token : tokens) {
    symbolOf[token.characters[0]] = 0;
  }
  if (symbolOf.size() > kMostLetters) {
    packed.error = "too many letters: " + std::to_string(symbolOf.size()) + ", and a table holds at most " +
                   std::to_string(kMostLetters);
    return packed;
  }
  Symbol next = 1;
  for (auto& [letter, symbol] : symbolOf) {
    symbol = next;
    ++next;
  }
  packed.letters = symbolOf.size();

  // The table's letter list contains each letter and its other forms.
  std::map<std::uint32_t, Symbol> listed = symbolOf;
  const auto alsoStandsFor = [&](std::uint32_t character, std::uint32_t letter, std::size_t line) {
    const auto [found, added] = listed.try_emplace(character, symbolOf[letter]);
    if (!added && found->second != symbolOf[letter]) {
      packed.error = "letters, " + OnLine(line, "a character counts as two letters");
      return false;
    }
    return true;
  };
  if (tokens.empty()) {
    for (std::uint32_t small = 'a'; small <= 'z'; ++small) {
      if (symbolOf.contains(small) && !alsoStandsFor(small - 'a' + 'A', small, 0)) {
        return packed;
      }
    }
  }
  for (const Token& token : tokens) {
    for (std::size_t i = 1; i < token.characters.size(); ++i) {
      if (!alsoStandsFor(token.characters[i], token.characters[0], token.line)) {
        return packed;
      }
    }
  }
  if (listed.size() > layout::Hyphenator::kMaxListed) {
    packed.error = "too many characters count as letters: " + std::to_string(listed.size()) +
                   ", and a table holds at most " + std::to_string(layout::Hyphenator::kMaxListed);
    return packed;
  }
  packed.listed = listed.size();

  Packer packer(packed);
  for (const Pattern& pattern : all) {
    if (pattern.letters.size() > layout::Hyphenator::kMaxDeepest) {
      packed.error = "a pattern has " + std::to_string(pattern.letters.size()) +
                     " letters, and a table holds patterns of at most " +
                     std::to_string(layout::Hyphenator::kMaxDeepest) + " letters";
      return packed;
    }
    std::vector<Symbol> symbols;
    symbols.reserve(pattern.letters.size());
    for (const std::uint32_t letter : pattern.letters) {
      symbols.push_back(letter == 0 ? kWordEnd : symbolOf[letter]);
    }
    packer.Add(symbols, pattern.numbers);
  }
  std::vector<std::uint8_t> edges;
  std::vector<std::uint8_t> values;
  if (!packer.Write(edges, values)) {
    return packed;
  }
  packed.deepest = std::max<std::size_t>(packed.deepest, 1);
  packed.valueBytes = values.size();

  if (options.language.size() > layout::Hyphenator::kMaxLanguageBytes) {
    packed.error = "the language's tag is " + std::to_string(options.language.size()) +
                   " bytes long, and a table holds at most " + std::to_string(layout::Hyphenator::kMaxLanguageBytes);
    return packed;
  }
  std::vector<std::uint8_t>& table = packed.table;
  table = {'B', 'N', 'H', 'Y', 2, options.leftMin, options.rightMin, static_cast<std::uint8_t>(packed.deepest)};
  Put16(table, packed.listed);
  Put16(table, packed.edges);
  Put16(table, packed.valueBytes);
  table.push_back(static_cast<std::uint8_t>(packed.widest));
  table.push_back(static_cast<std::uint8_t>(options.language.size()));
  table.insert(table.end(), options.language.begin(), options.language.end());
  for (const auto& [character, symbol] : listed) {
    table.push_back(static_cast<std::uint8_t>(character & 0xFFU));
    table.push_back(static_cast<std::uint8_t>((character >> 8U) & 0xFFU));
    table.push_back(static_cast<std::uint8_t>((character >> 16U) & 0xFFU));
    table.push_back(symbol);
  }
  table.insert(table.end(), edges.begin(), edges.end());
  table.insert(table.end(), values.begin(), values.end());
  packed.ok = true;
  return packed;
}

}  // namespace bn::hyphen_tool
