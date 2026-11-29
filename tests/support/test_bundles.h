#pragma once

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/block_file.h"
#include "core/storage.h"
#include "epub/bundle.h"
#include "epub/segment.h"
#include "storage_fakes.h"

// Bundles as a test writes them down, with the maker of the container and
// the writer of a chapter's segment: chapters of plain paragraphs, for
// tests of what reads a bundle and has no business with how one is made.

namespace bn::test {

// A chapter is its blocks' text; or, with `imported` false, a document of
// the spine that was never imported.
struct TestChapter {
  std::vector<std::string> blocks;
  bool imported = true;
};

// Blocks of made-up words, some of them long.
inline TestChapter MadeUpChapter(unsigned seed, int blocks) {
  static const std::array<std::string, 12> kWords = {"the",     "harbour", "lamp",         "abababababab",
                                                     "evening", "was",     "ababbaababab", "lit",
                                                     "before",  "anyone",  "had",          "baobabbaobab"};
  TestChapter chapter;
  unsigned state = seed;
  const auto next = [&state](unsigned below) {
    state = (state * 1103515245U) + 12345U;
    return (state >> 16U) % below;
  };
  for (int block = 0; block < blocks; ++block) {
    std::string text;
    const unsigned words = 1 + next(160);
    for (unsigned word = 0; word < words; ++word) {
      text += kWords[next(static_cast<unsigned>(kWords.size()))];
      text += word + 1 < words ? " " : ".";
    }
    chapter.blocks.push_back(std::move(text));
  }
  return chapter;
}

// One block of very many words.
inline TestChapter OneLongBlock(unsigned words) {
  TestChapter chapter;
  std::string text;
  for (unsigned word = 0; word < words; ++word) {
    text += word % 7 == 3 ? "harbour " : "lamp ";
  }
  chapter.blocks.push_back(text + "lit.");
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
    for (const std::string& text : chapters[number].blocks) {
      source += 100;
      ASSERT_EQ(writer.BeginBlock(epub::SegmentBlockKind::kParagraph, 0, {}, source), epub::SegmentStatus::kOk);
      for (std::size_t at = 0; at < text.size(); at += 700) {
        ASSERT_EQ(writer.Text(std::string_view(text).substr(at, 700)), epub::SegmentStatus::kOk);
      }
      ASSERT_EQ(writer.EndBlock(), epub::SegmentStatus::kOk);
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
