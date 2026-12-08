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

// The characters that a book's chapters use, for bn-bundle: as `chapter` and
// `figures` print them, and as `characters` writes them for bn-font.

namespace bn::tools {

// Characters as a preset of bn-font names them, all on one line: each as U+
// and its number in hexadecimal, with at least four digits, and a run of
// more than one character as its first and last with a hyphen between them.
std::string CharacterRuns(const epub::CharacterSet& set);

// Returns "N in R rows", followed by ", and more with no room" where the set
// did not keep every character.
std::string CharactersCounted(const epub::CharacterSet& set);

// Adds to `set` the characters of every imported chapter of an open bundle.
// Counts those chapters in `chapters`, and those of them whose characters
// were not kept in `notKept`. Returns false, with the reason in `error`, if
// a chapter could not be read.
bool AddBookCharacters(epub::Bundle& bundle, core::BlockFile& file, epub::CharacterSet& set, std::size_t& chapters,
                       std::size_t& notKept, std::string& error);

// Reads the fonts image at `path` into `bytes` and opens it. Returns false,
// with the reason in `error`, if it cannot.
bool OpenFonts(const std::string& path, std::vector<std::uint8_t>& bytes, draw::FontImage& fonts, std::string& error);

// Summarizes `set` against `fonts`, if there are any, as the import check
// reports it. Leaves in `set` the characters that no face has.
layout::CharactersFound CharactersBeside(epub::CharacterSet& set, draw::FontImage* fonts);

// bn-bundle characters BUNDLE... [--fonts IMAGE]: prints the characters of
// the bundles' imported chapters as a preset of bn-font lists them.
int Characters(std::span<char* const> arguments);

}  // namespace bn::tools
