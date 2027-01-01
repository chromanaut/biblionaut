#pragma once

#include <cstdint>
#include <span>
#include <string_view>

// The hyphenation tables that are compiled into a program. Each table is in
// the form that layout/hyphenator.h reads, and names its language
// (layout::Hyphenator::Language()).
//
// During the build, bn-hyphen makes each table from patterns that the build
// downloads (third_party/hyph-en-us/CMakeLists.txt). The tables are constant
// data, which the hyphenator reads in place. On a device they stay in flash.
// docs/hyphenation.md explains how the firmware chooses a table.

namespace bn::hyphenation {

struct Patterns {
  // The table, for layout::Hyphenator::Open().
  std::span<const std::uint8_t> table;
  // The patterns' copyright line and notice, which must go with every copy of
  // the patterns, including the table.
  std::string_view notice;
  // The first 32 bits of the table's SHA-256, which the build computes.
  std::uint32_t id = 0;
};

// Returns every built-in table, in no particular order.
std::span<const Patterns> BuiltIn() noexcept;

}  // namespace bn::hyphenation
