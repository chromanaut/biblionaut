#pragma once

#include <array>
#include <cstdio>
#include <string>
#include <string_view>

// Functions that escape the text of a book, such as a title or a name in its
// ZIP file, before a desktop tool prints it. Such text can contain a newline,
// which would confuse a program that reads the output line by line.

namespace bn::tools {

// Returns `text` with each byte below 0x20, and each backslash, written in
// hexadecimal, such as \x0A.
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

// Returns `text` with each newline, tab, carriage return, and backslash written
// as a C escape: \n, \t, \r, or \\. Every other byte stays the same.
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
