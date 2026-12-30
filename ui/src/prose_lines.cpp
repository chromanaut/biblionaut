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

// The lines that the first allocation has room for: a short license has fewer
// on any device.
constexpr std::size_t kFirstRoom = 64;

std::size_t SkipSpaces(std::string_view text, std::size_t at) noexcept {
  while (at < text.size() && text[at] == ' ') {
    ++at;
  }
  return at;
}

// The most bytes of a line that the functions below measure at once, several
// times what a page has room for. The limit bounds the work for a text whose
// characters take no room, or whose words have no end.
constexpr std::size_t kMostLineBytes = 512;

// Whether a character of UTF-8 begins at `at`, or the text ends there.
bool Begins(std::string_view text, std::size_t at) noexcept {
  return at >= text.size() || (static_cast<std::uint8_t>(text[at]) & 0xC0U) != 0x80U;
}

// Where a word that begins at `at`, ends at `end` or later and is too wide for
// a line is cut: after its last character that still fits, and after its first
// if none does.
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

// Where the line of `text` that begins at `at` ends: after its first word,
// which ends at `first`, whatever its width, and after each word that follows
// and still fits in `width`, as ScreenText::LineEnd() has it. That function
// measures the line again for each of its words. This one begins `guess` bytes
// on, which is how long the last full line was, and moves a word at a time
// from there, so it measures most lines twice: the line that fits, and the same
// with a word more.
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
    // Back to the last word that fits.
    do {
      end = text.rfind(' ', end - 1);
    } while (end > first && !fits(end));
    return end;
  }
  // On to the last word that fits.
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
  // Where the word that `at` is in ends. A word that is cut into several lines
  // is searched for its end once.
  std::size_t wordEnd = 0;
  while (at < paragraph.size()) {
    if (at >= wordEnd) {
      wordEnd = std::min(paragraph.find(' ', at), paragraph.size());
    }
    // A word longer than any line is cut without being measured whole.
    const bool tooLong = wordEnd - at > kMostLineBytes;
    std::size_t end = tooLong ? wordEnd : LineEndNear(paragraph, at, wordEnd, guess_, text, style, width);
    if (end == wordEnd && (tooLong || text.Width(paragraph.substr(at, end - at), style) > width)) {
      end = CutWord(paragraph, at, std::min(end, at + kMostLineBytes), text, style, width);
    } else if (end < paragraph.size()) {
      // A line that the paragraph ends on says nothing of how much fits.
      guess_ = end - at;
    }
    // Between two spaces in a row is a word of no characters, which a line may
    // end with.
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
