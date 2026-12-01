#pragma once

#include <cstdint>
#include <span>
#include <string_view>

// The tables of hyphenation that are built in, each as layout/hyphenator.h
// reads it where it lies, and each saying which language it is of
// (layout::Hyphenator::Language()).
//
// Each table is made as part of the build, by bn-hyphen, from patterns the
// build downloads (third_party/hyph-en-us/CMakeLists.txt). It is compiled
// in as constant data: on the device it stays in flash and is read there,
// and nothing is copied into memory. The tables are only in a program that
// asks for them.

namespace bn::hyphenation {

struct Patterns {
  // As layout::Hyphenator::Open() takes it.
  std::span<const std::uint8_t> table;
  // The patterns' copyright line and notice, which go with every copy of
  // them, the table included.
  std::string_view notice;
};

// Every table that is built in, in no order that means anything.
std::span<const Patterns> BuiltIn() noexcept;

}  // namespace bn::hyphenation
