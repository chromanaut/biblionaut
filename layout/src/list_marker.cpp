#include "layout/list_marker.h"

#include <array>

#include "epub/style_values.h"

namespace bn::layout {

namespace {

// Builds a marker's text from its end to its start.
class Backwards {
 public:
  void Put(char ch) noexcept {
    if (size_ < bytes_.size()) {
      ++size_;
      bytes_[bytes_.size() - size_] = ch;
    }
  }
  void Put(std::string_view text) noexcept {
    for (std::size_t i = text.size(); i > 0; --i) {
      Put(text[i - 1]);
    }
  }
  std::string_view View() const noexcept { return {bytes_.data() + (bytes_.size() - size_), size_}; }

 private:
  std::array<char, kMostMarkerBytes> bytes_{};
  std::size_t size_ = 0;
};

void Figures(std::uint32_t number, std::size_t least, Backwards& text) noexcept {
  std::size_t written = 0;
  do {
    text.Put(static_cast<char>('0' + (number % 10)));
    number /= 10;
    ++written;
  } while (number != 0);
  for (; written < least; ++written) {
    text.Put('0');
  }
}

// CSS's alphabetic system, which has no zero: the letters count from 1, so aa
// follows z.
void Letters(std::uint32_t number, char a, Backwards& text) noexcept {
  while (number != 0) {
    --number;
    const auto letter = static_cast<int>(number % 26);
    text.Put(static_cast<char>(a + letter));
    number /= 26;
  }
}

// CSS's additive system, with the roman numerals' symbols.
void Roman(std::uint32_t number, bool capital, Backwards& text) noexcept {
  struct Symbol {
    std::uint32_t value;
    std::string_view small;
    std::string_view large;
  };
  static constexpr std::array<Symbol, 13> kSymbols = {{{1000, "m", "M"},
                                                       {900, "cm", "CM"},
                                                       {500, "d", "D"},
                                                       {400, "cd", "CD"},
                                                       {100, "c", "C"},
                                                       {90, "xc", "XC"},
                                                       {50, "l", "L"},
                                                       {40, "xl", "XL"},
                                                       {10, "x", "X"},
                                                       {9, "ix", "IX"},
                                                       {5, "v", "V"},
                                                       {4, "iv", "IV"},
                                                       {1, "i", "I"}}};
  // The division goes from the largest symbol to the smallest, and Backwards
  // needs the smallest first.
  std::array<std::uint8_t, kSymbols.size()> times{};
  for (std::size_t i = 0; i < kSymbols.size(); ++i) {
    times[i] = static_cast<std::uint8_t>(number / kSymbols[i].value);
    number %= kSymbols[i].value;
  }
  for (std::size_t i = kSymbols.size(); i > 0; --i) {
    for (std::uint8_t time = 0; time < times[i - 1]; ++time) {
      text.Put(capital ? kSymbols[i - 1].large : kSymbols[i - 1].small);
    }
  }
}

}  // namespace

std::string_view MarkerText(std::uint8_t marker, std::uint32_t number,
                            std::span<char, kMostMarkerBytes> room) noexcept {
  using epub::StyleMarker;
  Backwards text;
  switch (static_cast<StyleMarker>(marker)) {
    case StyleMarker::kDisc:
      text.Put("\xE2\x80\xA2");
      break;
    case StyleMarker::kCircle:
      text.Put("\xE2\x97\xA6");
      break;
    case StyleMarker::kSquare:
      text.Put("\xE2\x96\xAA");
      break;
    case StyleMarker::kDecimal:
    case StyleMarker::kDecimalLeadingZero:
      text.Put('.');
      Figures(number, static_cast<StyleMarker>(marker) == StyleMarker::kDecimal ? 1 : 2, text);
      break;
    case StyleMarker::kLowerAlpha:
    case StyleMarker::kUpperAlpha:
      text.Put('.');
      if (number == 0) {
        Figures(number, 1, text);
      } else {
        Letters(number, static_cast<StyleMarker>(marker) == StyleMarker::kLowerAlpha ? 'a' : 'A', text);
      }
      break;
    case StyleMarker::kLowerRoman:
    case StyleMarker::kUpperRoman:
      text.Put('.');
      if (number == 0 || number > 3999) {
        Figures(number, 1, text);
      } else {
        Roman(number, static_cast<StyleMarker>(marker) == StyleMarker::kUpperRoman, text);
      }
      break;
    case StyleMarker::kNone:
      break;
  }
  const std::string_view made = text.View();
  for (std::size_t i = 0; i < made.size(); ++i) {
    room[i] = made[i];
  }
  return {room.data(), made.size()};
}

}  // namespace bn::layout
