#pragma once

#include <gtest/gtest.h>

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
#include "epub/segment.h"
#include "storage_fakes.h"

// Bundles that a test describes as chapters of plain paragraphs, written with
// `BundleMaker` and a `SegmentWriter` for each chapter's segment. They are for
// tests of code that reads a bundle and does not depend on how a bundle is
// made.

namespace bn::test {

// A chapter is its paragraphs' text, or, with `imported` false, a spine
// document that was never imported. PutBundle() writes a paragraph as a block,
// or, where it is longer than a block may be, in blocks that carry it on, as
// the importer writes it (CutIntoBlocks()).
struct TestChapter {
  std::vector<std::string> paragraphs;
  bool imported = true;
};

// A paragraph's text cut into the blocks that hold it, where it is longer than
// a block may be (epub::kSegmentMostBlockCharacters). It cuts at the last space
// before the limit and leaves the space out, or, where there is no space, at
// the limit, counting each byte as a character. The importer chooses where to
// cut by its own rules (epub/chapter_import.h), which a test of code that reads
// a bundle does not need.
inline std::vector<std::string_view> CutIntoBlocks(std::string_view text) {
  // A block leaves room for a line end after its text.
  constexpr std::size_t kMost = epub::kSegmentMostBlockCharacters - 1;
  std::vector<std::string_view> parts;
  std::size_t at = 0;
  while (text.size() - at > kMost) {
    const std::size_t space = text.rfind(' ', at + kMost);
    const bool spaced = space != std::string_view::npos && space > at;
    const std::size_t end = spaced ? space : at + kMost;
    parts.push_back(text.substr(at, end - at));
    at = spaced ? end + 1 : end;
  }
  parts.push_back(text.substr(at));
  return parts;
}

// Paragraphs of made-up words, some of them long.
inline TestChapter MadeUpChapter(unsigned seed, int paragraphs) {
  static const std::array<std::string, 12> kWords = {"the",     "harbour", "lamp",         "abababababab",
                                                     "evening", "was",     "ababbaababab", "lit",
                                                     "before",  "anyone",  "had",          "baobabbaobab"};
  TestChapter chapter;
  unsigned state = seed;
  const auto next = [&state](unsigned below) {
    state = (state * 1103515245U) + 12345U;
    return (state >> 16U) % below;
  };
  for (int paragraph = 0; paragraph < paragraphs; ++paragraph) {
    std::string text;
    const unsigned words = 1 + next(160);
    for (unsigned word = 0; word < words; ++word) {
      text += kWords[next(static_cast<unsigned>(kWords.size()))];
      text += word + 1 < words ? " " : ".";
    }
    chapter.paragraphs.push_back(std::move(text));
  }
  return chapter;
}

// One paragraph of very many words.
inline TestChapter OneLongParagraph(unsigned words) {
  TestChapter chapter;
  std::string text;
  for (unsigned word = 0; word < words; ++word) {
    text += word % 7 == 3 ? "harbour " : "lamp ";
  }
  chapter.paragraphs.push_back(text + "lit.");
  return chapter;
}

// Writes a bundle of these chapters at `path`.
inline void PutBundle(FakeStorage& storage, const std::string& path, const std::vector<TestChapter>& chapters) {
  storage.Put(path, {});
  alignas(4) std::array<std::uint8_t, 4096> fileBuffer{};
  alignas(4) std::array<std::uint8_t, 4096> page{};
  std::vector<std::uint8_t> memory(epub::kSegmentWriterBytes);
  core::BlockFile file{fileBuffer};
  {
    epub::BundleMaker maker(page);
    ASSERT_EQ(file.Open(storage, path, core::OpenMode::kCreate), core::StorageStatus::kOk);
    ASSERT_EQ(maker.Begin(file), epub::BundleStatus::kOk);
    ASSERT_EQ(maker.BeginTable(epub::BundleTable::kStrings), epub::BundleStatus::kOk);
    ASSERT_EQ(maker.BeginTable(epub::BundleTable::kSpine), epub::BundleStatus::kOk);
    for (std::size_t i = 0; i < chapters.size(); ++i) {
      ASSERT_EQ(maker.WriteFile(epub::BundleFile{}), epub::BundleStatus::kOk);
    }
    ASSERT_EQ(maker.BeginTable(epub::BundleTable::kPictures), epub::BundleStatus::kOk);
    ASSERT_EQ(maker.BeginTable(epub::BundleTable::kContents), epub::BundleStatus::kOk);
    ASSERT_EQ(WriteBlankPaths(maker, chapters.size()), epub::BundleStatus::kOk);
    epub::BundleBook book;
    book.documents = static_cast<std::uint16_t>(chapters.size());
    ASSERT_EQ(maker.Finish(book), epub::BundleStatus::kOk);
    while (maker.Step()) {
    }
    ASSERT_EQ(maker.Status(), epub::BundleStatus::kOk);
    file.Close();
  }
  epub::Bundle bundle{page};
  ASSERT_EQ(file.Open(storage, path, core::OpenMode::kUpdate), core::StorageStatus::kOk);
  ASSERT_EQ(bundle.Open(file), epub::BundleStatus::kOk);
  for (std::size_t number = 0; number < chapters.size(); ++number) {
    if (!chapters[number].imported) {
      continue;
    }
    epub::SegmentWriter writer{memory};
    ASSERT_EQ(writer.Begin(file, bundle.DataEnd()), epub::SegmentStatus::kOk);
    std::uint32_t source = 0;
    for (const std::string& paragraph : chapters[number].paragraphs) {
      source += 100;
      const std::vector<std::string_view> parts = CutIntoBlocks(paragraph);
      for (std::size_t part = 0; part < parts.size(); ++part) {
        // A block that carries on the one before it records that it does, and
        // has no indent, as the importer writes it.
        epub::BlockStyle style;
        if (part > 0) {
          style.has = static_cast<std::uint16_t>(epub::kBlockIndent | epub::kBlockBreaking);
          style.breaking = epub::kBreakCarriesOn;
        }
        ASSERT_EQ(writer.BeginBlock(epub::SegmentBlockKind::kParagraph, 0, style, source), epub::SegmentStatus::kOk);
        for (std::size_t at = 0; at < parts[part].size(); at += 700) {
          ASSERT_EQ(writer.Text(parts[part].substr(at, 700)), epub::SegmentStatus::kOk);
        }
        ASSERT_EQ(writer.EndBlock(part + 1 < parts.size()), epub::SegmentStatus::kOk);
      }
    }
    ASSERT_EQ(writer.BeginEndBlocks(), epub::SegmentStatus::kOk);
    while (writer.Step()) {
    }
    ASSERT_EQ(writer.Status(), epub::SegmentStatus::kOk);
    ASSERT_EQ(writer.BeginFinish(epub::ChapterState::kWhole, 0, 0), epub::SegmentStatus::kOk);
    while (writer.Step()) {
    }
    ASSERT_EQ(writer.Status(), epub::SegmentStatus::kOk);
    ASSERT_EQ(bundle.Commit(number, writer.Chapter()), epub::BundleStatus::kOk);
  }
  file.Close();
}

}  // namespace bn::test
