#pragma once

#include <cstdint>

#include "epub/document_blocks.h"
#include "epub/segment.h"
#include "epub/style_stack.h"

// Converts the styles that DocumentBlocks reports for a document's blocks and
// text into the styles that a segment records, for the chapter importer
// (epub/chapter_import.h). Only this part's own sources use this header.
// import_styles.cpp also defines the functions of ChapterImporter::TableStarts.

namespace bn::epub {

// Returns the style that the segment records for the block that `record`
// describes. `dropped` is the number of characters in the block's drop cap.
// BlockStyleOf() leaves `rowStart`, `tableStart`, and `tableColumns` at 0, and
// TableStarts::Fill() sets them.
BlockStyle BlockStyleOf(const BlockRecord& record, unsigned dropped) noexcept;

// Returns the style of a later block of an element, given the style of the
// element's first block. `carriesOn` is true for a block that continues a long
// paragraph. It is false for a picture's separate block, and for the block
// after that. The result leaves out what only the first block has: the space
// before it, its marker, its indent, its page break, and its drop cap.
BlockStyle RestOf(BlockStyle first, bool carriesOn) noexcept;

// Returns the style of text in a block whose size is `blockSize`. The result
// holds the text's size in thousandths of the block's size, and the
// StyleStack's number for the text's language. `bookLanguage` is whether the
// text is in the book's own language. The number is 0 if `bookLanguage` is
// true, or if the text has no declared language.
RunStyle RunStyleOf(const TextStyle& text, std::uint16_t blockSize, bool bookLanguage) noexcept;

}  // namespace bn::epub
