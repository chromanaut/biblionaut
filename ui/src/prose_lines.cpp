#include "ui/prose_lines.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <string_view>
#include <utility>

#include "ui/screen_text.h"

namespace bn::ui {

namespace {

// The number of lines for which the first allocation has room. A short license
// has fewer lines on every device.
constexpr std::size_t kFirstRoom = 64;

std::size_t SkipSpaces(std::string_view text, std::size_t at) noexcept {
  while (at < text.size() && text[at] == ' ') {
    ++at;
  }
  return at;
}

// The most bytes that the functions below measure at once, several times more
// than a line can hold. This limits the work for a text with very long words,
// or with characters that have no width.
constexpr std::size_t kMostLineBytes = 512;

// Returns whether a UTF-8 character begins at `at`, or the text ends there.
bool Begins(std::string_view text, std::size_t at) noexcept {
  return at >= text.size() || (static_cast<std::uint8_t>(text[at]) & 0xC0U) != 0x80U;
}

// Returns where to cut a word that is too wide for a line: after the last
// character that fits, or after the first if none fits. The word begins at
// `at`, and ends at `end` or later.
std::size_t CutWord(std::string_view text, std::size_t at, std::size_t end, ScreenText& screenText,
                    const ScreenText::Style& style, std::int32_t width) noexcept {
  std::size_t cut = at;
  for (std::size_t next = at + 1; next <= end; ++next) {
    if (!Begins(text, next)) {
      continue;
    }
    if (cut != at && screenText.Width(text.substr(at, next - at), style) > width) {
      break;
    }
    cut = next;
  }
  return cut;
}

// Returns the end of the line of `text` that begins at `at`, which is the
// result of ScreenText::LineEnd(). The line has the first word, which ends at
// `first`, and each further word that fits in `width`.
//
// LineEnd() measures the line again for each of its words. This function starts
// `guess` bytes after `at`, which is the length of the previous full line, and
// moves by a word at a time. It therefore measures most lines twice: the line
// that fits, and the line with one more word.
std::size_t LineEndNear(std::string_view text, std::size_t at, std::size_t first, std::size_t guess,
                        ScreenText& screenText, const ScreenText::Style& style, std::int32_t width) noexcept {
  const auto fits = [&](std::size_t end) {
    return end - at <= kMostLineBytes && screenText.Width(text.substr(at, end - at), style) <= width;
  };
  std::size_t end = text.size();
  if (guess < text.size() - at) {
    end = text.rfind(' ', at + guess);
    end = end == std::string_view::npos || end < first ? first : end;
  }
  if (end > first && !fits(end)) {
    // The guess is too long. Move back to the last word that fits.
    do {
      end = text.rfind(' ', end - 1);
    } while (end > first && !fits(end));
    return end;
  }
  // Move forward to the last word that fits.
  while (end < text.size()) {
    const std::size_t next = std::min(text.find(' ', end + 1), text.size());
    if (!fits(next)) {
      break;
    }
    end = next;
  }
  return end;
}

}  // namespace

void ProseLines::Clear() noexcept {
  lines_.reset();
  count_ = 0;
  room_ = 0;
  paragraphs_ = 0;
  guess_ = 0;
  cut_ = false;
}

bool ProseLines::Push(const Line& line) noexcept {
  if (count_ == room_) {
    const std::size_t room = room_ == 0 ? kFirstRoom : room_ + (room_ / 2);
    std::unique_ptr<Line[]> larger(new (std::nothrow) Line[room]);
    if (larger == nullptr) {
      cut_ = true;
      return false;
    }
    std::copy_n(lines_.get(), count_, larger.get());
    lines_ = std::move(larger);
    room_ = room;
  }
  lines_[count_++] = line;
  return true;
}

void ProseLines::Add(std::string_view paragraph, ScreenText& text, const ScreenText::Style& style,
                     std::int32_t width) noexcept {
  if (cut_) {
    return;
  }
  if (paragraphs_ > UINT16_MAX) {
    cut_ = true;
    return;
  }
  const auto number = static_cast<std::uint16_t>(paragraphs_++);
  paragraph = paragraph.substr(0, kMostParagraphBytes);
  std::size_t at = SkipSpaces(paragraph, 0);
  if (at == paragraph.size()) {
    static_cast<void>(Push({.paragraph = number, .begin = 0, .end = 0}));
    return;
  }
  // The end of the word that contains `at`. The loop searches for it at most
  // once for each word, even if the word fills several lines.
  std::size_t wordEnd = 0;
  while (at < paragraph.size()) {
    if (at >= wordEnd) {
      wordEnd = std::min(paragraph.find(' ', at), paragraph.size());
    }
    // Cut a word with more bytes than a line can hold without measuring all of
    // it.
    const bool tooLong = wordEnd - at > kMostLineBytes;
    std::size_t end = tooLong ? wordEnd : LineEndNear(paragraph, at, wordEnd, guess_, text, style, width);
    if (end == wordEnd && (tooLong || text.Width(paragraph.substr(at, end - at), style) > width)) {
      end = CutWord(paragraph, at, std::min(end, at + kMostLineBytes), text, style, width);
    } else if (end < paragraph.size()) {
      // The paragraph's last line may be short, so it does not show how much
      // fits.
      guess_ = end - at;
    }
    // The line may end after an empty word between two spaces. Remove its
    // spaces.
    const std::size_t next = SkipSpaces(paragraph, end);
    while (end > at && paragraph[end - 1] == ' ') {
      --end;
    }
    if (!Push({.paragraph = number, .begin = static_cast<std::uint16_t>(at), .end = static_cast<std::uint16_t>(end)})) {
      return;
    }
    at = next;
  }
}

std::string_view ProseLines::In(std::string_view paragraph, const Line& line) noexcept {
  if (line.begin >= line.end || line.end > paragraph.size()) {
    return {};
  }
  return paragraph.substr(line.begin, std::size_t{line.end} - line.begin);
}

}  // namespace bn::ui
