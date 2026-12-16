#pragma once

#include <cstdint>

#include "epub/document_blocks.h"
#include "epub/segment.h"
#include "epub/style_stack.h"

// The styles that the chapter importer (epub/chapter_import.h) records in a
// chapter's segment, worked out from the styles that DocumentBlocks reports
// for a document's blocks and text; used only by this part's own sources.
// import_styles.cpp also holds ChapterImporter::TableStarts, which records
// where the tables of a chapter's blocks begin.

namespace bn::epub {

// The style of a block whose record is `record`, as the segment records it,
// with `dropped` of its first characters recorded as a drop cap. Only the
// importer knows where the block's row and table begin, and its TableStarts
// fills those in: here they are 0.
BlockStyle BlockStyleOf(const BlockRecord& record, unsigned dropped) noexcept;

// The style of a block that is not the first of its element, given the style
// of the element's first block: one that carries a paragraph on (`carriesOn`),
// or one after a picture that the importer wrote as a block of its own. It
// has none of what only the first block has: its space before, its marker, its
// indent, a page break before it, or a drop cap.
BlockStyle RestOf(BlockStyle first, bool carriesOn) noexcept;

// The style of text in a block whose size is `blockSize`, with the text's size
// as a fraction of the block's in thousandths, and the StyleStack's number for
// its language, or 0 where `bookLanguage` is true because that language is the
// book's own.
RunStyle RunStyleOf(const TextStyle& text, std::uint16_t blockSize, bool bookLanguage) noexcept;

}  // namespace bn::epub
