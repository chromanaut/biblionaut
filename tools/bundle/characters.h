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

// The characters a book's chapters use, for bn-bundle: as `chapter` and
// `figures` say them, and as `characters` writes them for bn-font.

namespace bn::tools {

// Characters as a preset of bn-font names them: U+ and the number in
// hexadecimal, of four figures at the least, a run of more than one as its
// first and last with a hyphen between, all on one line.
std::string CharacterRuns(const epub::CharacterSet& set);

// "N in R rows", and ", and more with no room" where not every character
// was kept.
std::string CharactersCounted(const epub::CharacterSet& set);

// Adds the characters of every chapter of an open bundle that was imported
// to `set`, and counts those chapters, and of them those whose characters
// were not kept. False, with `error` saying why, if one could not be read.
bool AddBookCharacters(epub::Bundle& bundle, core::BlockFile& file, epub::CharacterSet& set, std::size_t& chapters,
                       std::size_t& notKept, std::string& error);

// Reads the fonts image at `path` into `bytes` and opens it. False, with
// `error` saying why, if it cannot be.
bool OpenFonts(const std::string& path, std::vector<std::uint8_t>& bytes, draw::FontImage& fonts, std::string& error);

// What `set` comes to beside `fonts`, if there are any, as the import
// check says it. `set` is left holding the characters no face has.
layout::CharactersFound CharactersBeside(epub::CharacterSet& set, draw::FontImage* fonts);

// bn-bundle characters BUNDLE... [--fonts IMAGE]: the characters of the
// bundles' imported chapters, as a preset of bn-font.
int Characters(std::span<char* const> arguments);

}  // namespace bn::tools
