#pragma once

#include <array>
#include <cstdio>
#include <string>
#include <string_view>

// How the desktop tools print text that they did not write: a name in a ZIP
// file, a book's title, a paragraph. Such text can hold a newline, which would
// confuse a program that reads the output line by line.

namespace bn::tools {

// Returns `text` with each byte below a space, and each backslash, written as
// its number: \x0A.
inline std::string Printable(std::string_view text) {
  std::string out;
  for (const char ch : text) {
    const auto byte = static_cast<unsigned char>(ch);
    if (byte < 0x20 || byte == '\\') {
      std::array<char, 8> escaped{};
      std::snprintf(escaped.data(), escaped.size(), "\\x%02X", static_cast<unsigned>(byte));
      out += escaped.data();
    } else {
      out += ch;
    }
  }
  return out;
}

// Returns `text` with each newline, tab, carriage return and backslash written
// as C writes it: \n, \t, \r and \\. It leaves every other byte as it is.
inline std::string Escaped(std::string_view text) {
  std::string out;
  for (const char ch : text) {
    if (ch == '\n') {
      out += "\\n";
    } else if (ch == '\t') {
      out += "\\t";
    } else if (ch == '\r') {
      out += "\\r";
    } else if (ch == '\\') {
      out += "\\\\";
    } else {
      out += ch;
    }
  }
  return out;
}

}  // namespace bn::tools
