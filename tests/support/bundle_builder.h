#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "book_paths.h"
#include "core/block_file.h"
#include "core/storage.h"
#include "epub/bundle.h"
#include "epub/chapter_import.h"
#include "epub/segment.h"

// Writes a book's bundle (epub/bundle.h) for a test, from chapters that the
// test describes as blocks of text. It drives `BundleMaker`, and a
// `SegmentWriter` for each chapter's segment, in the plainest way.

namespace bn::test {

// One thing in a block: text, a change of style, a picture, or an id.
struct BookPiece {
  enum class What : std::uint8_t { kText, kStyle, kPicture, kAnchor };
  What what = What::kText;
  std::string text;  // The text, or the id's name.
  epub::RunStyle run;
  // The picture's number among the book's pictures, and its size in pixels. The
  // piece specifies no size if either side is 0.
  std::uint16_t picture = epub::kSegmentNoPicture;
  std::uint16_t width = 0;
  std::uint16_t height = 0;
};

struct BookBlock {
  epub::SegmentBlockKind kind = epub::SegmentBlockKind::kParagraph;
  epub::BlockStyle style;
  std::vector<BookPiece> pieces;
  // Where the block began in its source document. 0 means 100 bytes after the
  // block before it, which puts the first block at 100.
  std::uint32_t source = 0;
};

// A chapter: its blocks, or a document that was not imported, and the tags of
// the languages that its style items name, where the first tag is language 1.
// An imported chapter is whole, cut short after its blocks, or refused with no
// blocks, as `state` records, for the reason `reason` (epub::ImportReason).
struct BookChapter {
  bool imported = true;
  std::vector<BookBlock> blocks;
  // The compilers require every member that a designated initializer leaves out
  // to have an initializer here, and clang-tidy reports this one as redundant.
  std::vector<std::string> languages = {};  // NOLINT(readability-redundant-member-init)
  epub::ChapterState state = epub::ChapterState::kWhole;
  std::uint8_t reason = 0;
  // The ids that the document has after the last block.
  std::vector<std::string> idsAtEnd = {};  // NOLINT(readability-redundant-member-init)
};

inline BookPiece BookText(std::string text) {
  BookPiece piece;
  piece.text = std::move(text);
  return piece;
}

inline BookPiece BookStyle(const epub::RunStyle& run) {
  BookPiece piece;
  piece.what = BookPiece::What::kStyle;
  piece.run = run;
  return piece;
}

// An id named `name`, where the block has reached.
inline BookPiece BookAnchor(std::string name) {
  BookPiece piece;
  piece.what = BookPiece::What::kAnchor;
  piece.text = std::move(name);
  return piece;
}

inline BookPiece BookPicture() {
  BookPiece piece;
  piece.what = BookPiece::What::kPicture;
  return piece;
}

// Picture `number` of the book, `width` by `height` pixels.
inline BookPiece BookPicture(std::uint16_t number, std::uint16_t width, std::uint16_t height) {
  BookPiece piece = BookPicture();
  piece.picture = number;
  piece.width = width;
  piece.height = height;
  return piece;
}

// A block that is nothing but picture `number`, `width` by `height`.
inline BookBlock BookPictureBlock(std::uint16_t number, std::uint16_t width, std::uint16_t height,
                                  const epub::BlockStyle& style = {}) {
  BookBlock block;
  block.kind = epub::SegmentBlockKind::kPicture;
  block.style = style;
  block.pieces.push_back(BookPicture(number, width, height));
  return block;
}

// A paragraph of `text`, with `style`.
inline BookBlock BookParagraph(std::string text, const epub::BlockStyle& style = {}) {
  BookBlock block;
  block.style = style;
  block.pieces.push_back(BookText(std::move(text)));
  return block;
}

// An entry of a book's table of contents: its depth, the document it points
// into, the id it points to there (none for the document's start), and its
// label.
struct BookContentsEntry {
  std::uint8_t depth = 0;
  std::uint16_t document = 0;
  std::string id;
  std::string label;
};

// What a bundle's tables hold besides the chapters, the pictures and the
// language: the book's title and its table of contents.
struct BookTables {
  std::string title;
  std::vector<BookContentsEntry> contents;
};

// What a bundle's header page records of the import rules when this code's
// importer makes the bundle. The book shelf has a bundle made under any other
// rules made again (reader/book_shelf.h).
inline epub::BundleBook MadeUnderTheImportersRules() {
  epub::BundleBook book;
  book.textRules = epub::kImportTextRules;
  book.importer = epub::kImportVersion;
  return book;
}

// Writes the bundle of a book of `chapters` at `path` in `storage`, which the
// caller has started. It passes a chapter's text to the segment writer `cut`
// bytes at a time, and moves a cut that falls inside a character to the end of
// that character. The header page describes the book as `about` does, with as
// many documents as there are chapters and as many pictures as `pictures`
// holds. `pictures` holds the records of the pictures table. Of the book's
// strings, the title is the one that `tables` holds, the language is
// `language`, and the rest are empty. The contents are the entries that
// `tables` holds. Returns false if any call fails.
inline bool WriteBundle(core::Storage& storage, std::string_view path, const std::vector<BookChapter>& chapters,
                        std::size_t cut = 700, const epub::BundleBook& about = {},
                        const std::vector<epub::BundleFile>& pictures = {}, std::string_view language = {},
                        const BookTables& tables = {}) {
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> page{};
  std::array<std::uint8_t, 4096> buffer{};
  core::BlockFile file(buffer);
  if (file.Open(storage, path, core::OpenMode::kCreate) != core::StorageStatus::kOk) {
    return false;
  }
  {
    epub::BundleMaker maker(page);
    bool ok = maker.Begin(file) == epub::BundleStatus::kOk &&
              maker.BeginTable(epub::BundleTable::kStrings) == epub::BundleStatus::kOk;
    // The title, the author, the language and the identifier, each stored as a
    // two-byte length followed by its bytes.
    for (const std::string_view text :
         {std::string_view(tables.title), std::string_view(), language, std::string_view()}) {
      const std::array<std::uint8_t, 2> length = {static_cast<std::uint8_t>(text.size() & 0xFFU),
                                                  static_cast<std::uint8_t>(text.size() >> 8U)};
      const std::vector<std::uint8_t> bytes(text.begin(), text.end());
      ok = ok && maker.Write(length) == epub::BundleStatus::kOk && maker.Write(bytes) == epub::BundleStatus::kOk;
    }
    ok = ok && maker.BeginTable(epub::BundleTable::kSpine) == epub::BundleStatus::kOk;
    for (std::size_t i = 0; ok && i < chapters.size(); ++i) {
      ok = maker.WriteFile(epub::BundleFile{}) == epub::BundleStatus::kOk;
    }
    epub::BundleBook book = about;
    book.documents = static_cast<std::uint16_t>(chapters.size());
    book.pictures = static_cast<std::uint16_t>(pictures.size());
    book.contents = static_cast<std::uint16_t>(tables.contents.size());
    ok = ok && maker.BeginTable(epub::BundleTable::kPictures) == epub::BundleStatus::kOk;
    for (std::size_t i = 0; ok && i < pictures.size(); ++i) {
      ok = maker.WriteFile(pictures[i]) == epub::BundleStatus::kOk;
    }
    ok = ok && maker.BeginTable(epub::BundleTable::kContents) == epub::BundleStatus::kOk;
    // Each entry as epub/book_bundle.h describes it: its depth, the length of
    // its id, its document, the length of its label, the id, and the label.
    for (std::size_t i = 0; ok && i < tables.contents.size(); ++i) {
      const BookContentsEntry& entry = tables.contents[i];
      const std::array<std::uint8_t, 6> head = {entry.depth,
                                                static_cast<std::uint8_t>(entry.id.size()),
                                                static_cast<std::uint8_t>(entry.document & 0xFFU),
                                                static_cast<std::uint8_t>(entry.document >> 8U),
                                                static_cast<std::uint8_t>(entry.label.size() & 0xFFU),
                                                static_cast<std::uint8_t>(entry.label.size() >> 8U)};
      const std::vector<std::uint8_t> id(entry.id.begin(), entry.id.end());
      const std::vector<std::uint8_t> label(entry.label.begin(), entry.label.end());
      ok = maker.Write(head) == epub::BundleStatus::kOk && maker.Write(id) == epub::BundleStatus::kOk &&
           maker.Write(label) == epub::BundleStatus::kOk;
    }
    ok = ok && WriteBlankPaths(maker, chapters.size(), pictures.size()) == epub::BundleStatus::kOk &&
         maker.Finish(book) == epub::BundleStatus::kOk;
    if (!ok) {
      return false;
    }
    while (maker.Step()) {
    }
    if (maker.Status() != epub::BundleStatus::kOk) {
      return false;
    }
  }
  file.Close();
  if (file.Open(storage, path, core::OpenMode::kUpdate) != core::StorageStatus::kOk) {
    return false;
  }
  epub::Bundle bundle(page);
  if (bundle.Open(file) != epub::BundleStatus::kOk) {
    return false;
  }
  std::vector<std::uint8_t> memory(epub::kSegmentWriterBytes + 8);
  for (std::size_t number = 0; number < chapters.size(); ++number) {
    const BookChapter& chapter = chapters[number];
    if (!chapter.imported) {
      continue;
    }
    if (chapter.state == epub::ChapterState::kRefused) {
      epub::BundleChapter record;
      record.state = chapter.state;
      record.reason = chapter.reason;
      if (bundle.Commit(number, record) != epub::BundleStatus::kOk) {
        return false;
      }
      continue;
    }
    // The writer's memory begins at a multiple of four, as a vector's does.
    epub::SegmentWriter writer(std::span<std::uint8_t>(memory).first(epub::kSegmentWriterBytes));
    if (writer.Begin(file, bundle.DataEnd()) != epub::SegmentStatus::kOk) {
      return false;
    }
    for (std::size_t i = 0; i < chapter.languages.size(); ++i) {
      if (writer.Language(chapter.languages[i]) != i + 1) {
        return false;
      }
    }
    std::uint32_t source = 0;
    for (const BookBlock& block : chapter.blocks) {
      source = block.source != 0 ? block.source : source + 100;
      if (writer.BeginBlock(block.kind, block.kind == epub::SegmentBlockKind::kHeading ? 2 : 0, block.style, source) !=
          epub::SegmentStatus::kOk) {
        return false;
      }
      for (const BookPiece& piece : block.pieces) {
        epub::SegmentStatus status = epub::SegmentStatus::kOk;
        switch (piece.what) {
          case BookPiece::What::kText:
            for (std::size_t at = 0; at < piece.text.size() && status == epub::SegmentStatus::kOk;) {
              std::size_t end = std::min(piece.text.size(), at + cut);
              while (end < piece.text.size() && (static_cast<std::uint8_t>(piece.text[end]) & 0xC0U) == 0x80U) {
                ++end;
              }
              status = writer.Text(std::string_view(piece.text).substr(at, end - at));
              at = end;
            }
            break;
          case BookPiece::What::kStyle:
            status = writer.Style(piece.run);
            break;
          case BookPiece::What::kPicture:
            status = writer.Picture(piece.picture, 0, epub::StyleLength{}, epub::StyleLength{}, "a picture");
            break;
          case BookPiece::What::kAnchor:
            status = writer.Anchor(piece.text);
            break;
        }
        if (status != epub::SegmentStatus::kOk) {
          return false;
        }
      }
      if (writer.EndBlock() != epub::SegmentStatus::kOk) {
        return false;
      }
    }
    for (const std::string& id : chapter.idsAtEnd) {
      if (writer.Anchor(id) != epub::SegmentStatus::kOk) {
        return false;
      }
    }
    if (writer.BeginEndBlocks() != epub::SegmentStatus::kOk) {
      return false;
    }
    while (writer.Step()) {
    }
    // The sizes of the pictures that the chapter shows, where the test
    // specifies them.
    for (std::size_t i = 0; i < writer.Pictures(); ++i) {
      for (const BookBlock& block : chapter.blocks) {
        for (const BookPiece& piece : block.pieces) {
          if (piece.what == BookPiece::What::kPicture && piece.picture == writer.PictureNumber(i) && piece.width != 0 &&
              piece.height != 0 && writer.SetPictureSize(i, piece.width, piece.height) != epub::SegmentStatus::kOk) {
            return false;
          }
        }
      }
    }
    if (writer.Status() != epub::SegmentStatus::kOk ||
        writer.BeginFinish(chapter.state, chapter.reason, 0) != epub::SegmentStatus::kOk) {
      return false;
    }
    while (writer.Step()) {
    }
    if (writer.Status() != epub::SegmentStatus::kOk ||
        bundle.Commit(number, writer.Chapter()) != epub::BundleStatus::kOk) {
      return false;
    }
  }
  file.Close();
  return true;
}

// Changes the lowest bit of byte `at` of table `table` of the bundle at `path`
// in `storage`, as a card that fails can change it. Returns false if the
// bundle does not open, the table has no such byte, or a read or write fails.
inline bool FlipTableBit(core::Storage& storage, std::string_view path, epub::BundleTable table, std::uint32_t at) {
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> page{};
  std::array<std::uint8_t, 4096> buffer{};
  core::BlockFile file(buffer);
  epub::Bundle bundle(page);
  if (file.Open(storage, path, core::OpenMode::kUpdate) != core::StorageStatus::kOk ||
      bundle.Open(file) != epub::BundleStatus::kOk) {
    return false;
  }
  const epub::Bundle::Place place = bundle.Table(table);
  std::array<std::uint8_t, 1> byte{};
  if (at >= place.bytes || !file.ReadAt(place.offset + at, byte)) {
    return false;
  }
  byte[0] ^= 1U;
  return file.Seek(place.offset + at) && file.Write(byte) && file.Sync();
}

}  // namespace bn::test
