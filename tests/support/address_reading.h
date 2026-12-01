#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

// What the paragraph setter takes for an address on the web or for e-mail
// (layout/paragraph_setter.h, where the rules are written out), worked out
// a second way for its tests: a word taken apart with the standard
// library's searches and split into its labels, with nothing shared with
// the setter's single pass over its bytes.

namespace bn::test {

inline bool IsAsciiLetter(char ch) { return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'); }
inline bool IsAsciiLetterOrFigure(char ch) { return IsAsciiLetter(ch) || (ch >= '0' && ch <= '9'); }

// Whether `name` is the name of a domain: labels of letters, figures and
// hyphens with a dot between each two, the one before the last of two
// bytes or more, and the last of two to six letters, all small or all
// capitals.
inline bool IsDomainName(std::string_view name) {
  std::vector<std::string> labels(1);
  for (const char ch : name) {
    if (ch == '.') {
      labels.emplace_back();
    } else {
      labels.back() += ch;
    }
  }
  if (labels.size() < 2 || labels[labels.size() - 2].size() < 2) {
    return false;
  }
  for (const std::string& label : labels) {
    if (label.empty()) {
      return false;
    }
  }
  const std::string& last = labels.back();
  const bool small = std::all_of(last.begin(), last.end(), [](char ch) { return ch >= 'a' && ch <= 'z'; });
  const bool capitals = std::all_of(last.begin(), last.end(), [](char ch) { return ch >= 'A' && ch <= 'Z'; });
  return last.size() >= 2 && last.size() <= 6 && (small || capitals);
}

// `word` without the brackets and quotation marks that open it.
inline std::string_view WithoutOpenings(std::string_view word) {
  const std::array<std::string_view, 8> openings = {
      "(", "[", "<", "\"", "'", "\xC2\xAB", "\xE2\x80\x98", "\xE2\x80\x9C",
  };
  for (bool opened = true; opened;) {
    opened = false;
    for (const std::string_view opening : openings) {
      if (word.starts_with(opening)) {
        word.remove_prefix(opening.size());
        opened = true;
      }
    }
  }
  return word;
}

// `word` without the punctuation that ends it: what closes a bracket or a
// quotation, or ends a sentence.
inline std::string_view WithoutClosings(std::string_view word) {
  const std::array<std::string_view, 15> closings = {
      ".", ",", ";", ":", "!", "?", ")", "]", "}", ">", "\"", "'", "\xE2\x80\x99", "\xE2\x80\x9D", "\xC2\xBB",
  };
  for (bool closed = true; closed;) {
    closed = false;
    for (const std::string_view closing : closings) {
      if (word.ends_with(closing)) {
        word.remove_suffix(closing.size());
        closed = true;
      }
    }
  }
  return word;
}

// Whether the setter takes `word`, the bytes between two spaces, for an
// address.
inline bool IsAddress(std::string_view word) {
  // "://" with a letter before it, anywhere.
  for (std::size_t at = word.find("://"); at != std::string_view::npos; at = word.find("://", at + 1)) {
    if (at > 0 && IsAsciiLetter(word[at - 1])) {
      return true;
    }
  }
  // An @ with a letter or a figure on either side, and after it a dot that
  // a letter follows: after the first such @, as any dot after a later one
  // is after it too.
  std::size_t at = word.find('@');
  while (at != std::string_view::npos && (at == 0 || at + 1 >= word.size() || !IsAsciiLetterOrFigure(word[at - 1]) ||
                                          !IsAsciiLetterOrFigure(word[at + 1]))) {
    at = word.find('@', at + 1);
  }
  if (at != std::string_view::npos) {
    for (std::size_t dot = word.find('.', at); dot != std::string_view::npos; dot = word.find('.', dot + 1)) {
      if (dot + 1 < word.size() && IsAsciiLetter(word[dot + 1])) {
        return true;
      }
    }
  }

  // What has to be at the start, after any brackets and quotation marks.
  const std::string_view rest = WithoutOpenings(word);
  if (rest.size() > 4 && rest[3] == '.' && IsAsciiLetterOrFigure(rest[4])) {
    std::string first(rest.substr(0, 3));
    std::transform(first.begin(), first.end(), first.begin(),
                   [](char ch) { return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch; });
    if (first == "www") {
      return true;
    }
  }
  // The name of a domain, and after it a slash and anything, or nothing
  // with a letter or a figure in it.
  const auto inName = [](char ch) { return IsAsciiLetterOrFigure(ch) || ch == '-' || ch == '.'; };
  const auto nameEnd = static_cast<std::size_t>(std::find_if_not(rest.begin(), rest.end(), inName) - rest.begin());
  std::string_view name = rest.substr(0, nameEnd);
  const std::string_view after = rest.substr(nameEnd);
  if (!after.starts_with('/') && std::any_of(after.begin(), after.end(), IsAsciiLetterOrFigure)) {
    return false;
  }
  if (name.ends_with('.')) {
    name.remove_suffix(1);  // A sentence's full stop.
  }
  return IsDomainName(name);
}

// Where a line may end inside `word`, an address, by the Chicago Manual of
// Style's rule for breaking one: how many bytes of the word come before
// each place, in order. After a colon but not inside "://", and after a
// double slash; before a single slash or any of . - _ ~ ? # % , @ that more
// of the address follows; before or after = and &; and never where there
// is not address on both sides.
inline std::vector<std::size_t> AddressBreaks(std::string_view word) {
  const std::size_t start = word.size() - WithoutOpenings(word).size();
  const std::size_t end = WithoutClosings(word).size();
  const auto at = [&word](std::size_t place) { return place < word.size() ? word[place] : '\0'; };
  std::vector<std::size_t> places;
  for (std::size_t place = start + 1; place < end; ++place) {
    const char here = word[place];
    const char before = word[place - 1];
    const bool singleSlash = here == '/' && before != '/' && at(place + 1) != '/';
    const bool breaksBefore =
        (singleSlash || std::string_view(".-_~?#%,@=&").find(here) != std::string_view::npos) && place + 1 < end;
    const bool afterColon = before == ':' && (here != '/' || at(place + 1) != '/');
    const bool afterSlashes = place >= 2 && before == '/' && word[place - 2] == '/' && here != '/';
    const bool afterOthers = before == '=' || before == '&';
    if (breaksBefore || afterColon || afterSlashes || afterOthers) {
      places.push_back(place);
    }
  }
  return places;
}

}  // namespace bn::test
