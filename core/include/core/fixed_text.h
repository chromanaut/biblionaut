#pragma once

#include <array>
#include <cstddef>
#include <string_view>

namespace bn::core {

// A short piece of UTF-8 text, such as a title or a name, kept in a
// dedicated buffer. It holds at most N bytes; it truncates text that does
// not fit, always at the end of a character and never inside one.
template <std::size_t N>
class FixedText {
 public:
  constexpr FixedText() noexcept = default;

  std::string_view View() const noexcept { return {bytes_.data(), length_}; }
  std::size_t Size() const noexcept { return length_; }
  bool Empty() const noexcept { return length_ == 0; }
  // True if text was dropped from the end because there was no room for it.
  bool Truncated() const noexcept { return truncated_; }
  static constexpr std::size_t Capacity() noexcept { return N; }

  void Clear() noexcept {
    length_ = 0;
    truncated_ = false;
  }

  // Appends `text`, or as many whole characters of it as fit. Once any text
  // has been dropped, later calls append nothing.
  void Append(std::string_view text) noexcept {
    if (truncated_) {
      return;
    }
    std::size_t fits = text.size();
    if (fits > N - length_) {
      fits = N - length_;
      // Back up to the start of the character that would have been cut:
      // every byte of a character after its first begins with the bits 10.
      while (fits > 0 && (static_cast<unsigned char>(text[fits]) & 0xC0U) == 0x80U) {
        --fits;
      }
      truncated_ = true;
    }
    for (std::size_t i = 0; i < fits; ++i) {
      bytes_[length_ + i] = text[i];
    }
    length_ += fits;
  }

  // Like Append(), but replaces every run of spaces, tabs and line ends in
  // `text` with one space, and keeps none at the very start. A run at the
  // end of `text` stays as a space: RemoveTrailingSpace() removes it when
  // no more text is coming.
  void AppendCollapsed(std::string_view text) noexcept {
    for (std::size_t i = 0; i < text.size() && !truncated_;) {
      if (IsSpace(text[i])) {
        while (i < text.size() && IsSpace(text[i])) {
          ++i;
        }
        if (length_ != 0 && bytes_[length_ - 1] != ' ') {
          Append(" ");
        }
        continue;
      }
      std::size_t end = i;
      while (end < text.size() && !IsSpace(text[end])) {
        ++end;
      }
      Append(std::string_view(text.data() + i, end - i));
      i = end;
    }
  }

  void RemoveTrailingSpace() noexcept {
    while (length_ != 0 && bytes_[length_ - 1] == ' ') {
      --length_;
    }
  }

 private:
  static constexpr bool IsSpace(char ch) noexcept { return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r'; }

  std::array<char, N> bytes_{};
  std::size_t length_ = 0;
  bool truncated_ = false;
};

}  // namespace bn::core
