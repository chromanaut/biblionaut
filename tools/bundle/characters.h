#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "core/block_file.h"
#include "draw/font.h"
#include "epub/bundle.h"
#include "epub/character_set.h"
#include "layout/font_coverage.h"

// Finds and prints the characters that the chapters of bundles use, for the
// commands `chapter`, `figures`, and `characters` of bn-bundle.

namespace bn::tools {

// Returns the characters of `set` on one line, in the form that a preset of
// bn-font uses, such as "U+0020-U+007E U+2010".
std::string CharacterRuns(const epub::CharacterSet& set);

// Returns "N in R rows", followed by ", and more with no room" if the set did
// not keep every character.
std::string CharactersCounted(const epub::CharacterSet& set);

// Adds to `set` the characters of every chapter of an open bundle that holds
// text. Adds the number of those chapters to `chapters`, and the number of
// chapters whose segment does not record their characters to `notKept`. Returns
// false, with the reason in `error`, if it cannot read a chapter.
bool AddBookCharacters(epub::Bundle& bundle, core::BlockFile& file, epub::CharacterSet& set, std::size_t& chapters,
                       std::size_t& notKept, std::string& error);

// Reads the fonts image at `path` into `bytes`, and opens it as `fonts`, which
// uses `bytes`. Returns false, with the reason in `error`, if it cannot.
bool OpenFonts(const std::string& path, std::vector<std::uint8_t>& bytes, draw::FontImage& fonts, std::string& error);

// Returns the summary of `set` that the import check reports. If `fonts` is not
// null, also compares the characters with its faces. Then `set` keeps only the
// characters that a page draws and no face has.
layout::CharactersFound CharactersBeside(epub::CharacterSet& set, draw::FontImage* fonts);

// Runs `bn-bundle characters BUNDLE... [--fonts IMAGE]`: prints the characters
// of the bundles' imported chapters for a preset of bn-font. Returns the
// program's exit status.
int Characters(std::span<char* const> arguments);

}  // namespace bn::tools
