#pragma once

#include <cstdint>
#include <span>
#include <string_view>

// The built-in hyphenation tables, each in the form that layout/hyphenator.h
// reads in place, and each naming its language
// (layout::Hyphenator::Language()).
//
// During the build, bn-hyphen makes each table from patterns that the build
// downloads (third_party/hyph-en-us/CMakeLists.txt). The build compiles the
// table in as constant data: on the device it stays in flash, the code
// reads it there, and nothing is copied into memory. Only a program that
// asks for the tables contains them.

namespace bn::hyphenation {

struct Patterns {
  // As layout::Hyphenator::Open() takes it.
  std::span<const std::uint8_t> table;
  // The patterns' copyright line and notice, which go with every copy of
  // them, the table included.
  std::string_view notice;
  // First 32 bits of the packed table's SHA-256, computed by the build.
  std::uint32_t id = 0;
};

// Every built-in table, in no meaningful order.
std::span<const Patterns> BuiltIn() noexcept;

}  // namespace bn::hyphenation
