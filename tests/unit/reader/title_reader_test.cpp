#include "reader/title_reader.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <string>
#include <vector>

#include "core/storage.h"
#include "reader/workspace.h"
#include "storage_fakes.h"
#include "test_books.h"

namespace {

using bn::reader::ReaderWorkspace;
using bn::reader::TitleReader;
using bn::test::EpubNamed;
using bn::test::FakeStorage;
using Result = TitleReader::Result;

// Reads one book, and holds each step to its bound.
Result ReadBook(TitleReader& reader, FakeStorage& storage, const std::string& name) {
  reader.Begin(name);
  EXPECT_TRUE(reader.Reading());
  bool more = true;
  for (int steps = 0; more; ++steps) {
    if (steps > 1000) {
      ADD_FAILURE() << "the reading does not end";
      break;
    }
    const std::size_t before = storage.reads.size();
    more = reader.Step();
    std::size_t read = 0;
    for (std::size_t i = before; i < storage.reads.size(); ++i) {
      read += storage.reads[i].size;
    }
    EXPECT_LE(read, 5U * 4096);
  }
  EXPECT_FALSE(reader.Reading());
  return reader.Ended();
}

struct Card {
  Card() {
    EXPECT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    storage.Put("/books/one.epub", EpubNamed("One", "A. Writer"));
    storage.Put("/books/two.epub", EpubNamed("Two", ""));
    storage.Put("/books/bad.epub", {1, 2, 3});
    storage.Put("/books/odd.epub", bn::test::EpubOfPackage("this is no package"));
  }
  FakeStorage storage;
};

TEST(TitleReader, ReadsOneBookAfterAnother) {
  Card card;
  TitleReader reader(card.storage);
  ASSERT_TRUE(reader.Take());
  EXPECT_EQ(ReadBook(reader, card.storage, "one.epub"), Result::kRead);
  EXPECT_EQ(reader.Title(), "One");
  EXPECT_EQ(reader.Author(), "A. Writer");
  EXPECT_EQ(ReadBook(reader, card.storage, "two.epub"), Result::kRead);
  EXPECT_EQ(reader.Title(), "Two");
  EXPECT_EQ(reader.Author(), "") << "nothing is left of the book before";
}

TEST(TitleReader, TellsABookItCannotReadFromACardThatFails) {
  Card card;
  TitleReader reader(card.storage);
  ASSERT_TRUE(reader.Take());
  EXPECT_EQ(ReadBook(reader, card.storage, "bad.epub"), Result::kUnreadable);
  EXPECT_EQ(ReadBook(reader, card.storage, "odd.epub"), Result::kUnreadable);
  EXPECT_EQ(reader.Title(), "");
  EXPECT_EQ(ReadBook(reader, card.storage, "gone.epub"), Result::kCardFailed);

  // The card fails at each read in turn, and then at none.
  int reads = 0;
  for (; reads < 100; ++reads) {
    card.storage.failReadAfter = reads;
    const Result result = ReadBook(reader, card.storage, "one.epub");
    if (card.storage.failReadAfter >= 0) {
      EXPECT_EQ(result, Result::kRead);
      break;
    }
    EXPECT_EQ(result, Result::kCardFailed) << "after " << reads << " reads";
  }
  card.storage.failReadAfter = -1;
  EXPECT_GE(reads, 1);
  EXPECT_EQ(ReadBook(reader, card.storage, "one.epub"), Result::kRead);
  EXPECT_EQ(reader.Title(), "One");
}

TEST(TitleReader, BorrowsFromTheWorkspaceAndReturnsAllOfIt) {
  Card card;
  ReaderWorkspace workspace;
  ASSERT_TRUE(workspace.Reserve(480));
  const std::size_t primary = workspace.Primary().Available();
  TitleReader reader(card.storage, &workspace);
  // Before the first picture, one region serves both borrowers; after it, two.
  for (const bool split : {false, true}) {
    if (split) {
      ASSERT_TRUE(workspace.PrepareDecoder());
    }
    ASSERT_TRUE(reader.Take());
    EXPECT_TRUE(reader.Take()) << "it has it already";
    EXPECT_FALSE(workspace.SwitchTo(ReaderWorkspace::Use::kImport));
    EXPECT_EQ(ReadBook(reader, card.storage, "one.epub"), Result::kRead);
    EXPECT_EQ(reader.Title(), "One");
    // It gives up a book that it has not finished.
    reader.Begin("two.epub");
    EXPECT_TRUE(reader.Step());
    reader.Release();
    EXPECT_FALSE(reader.Reading());
    EXPECT_EQ(reader.Title(), "");
    EXPECT_EQ(card.storage.OpenCount(), 0);
  }
  ASSERT_TRUE(workspace.SwitchTo(ReaderWorkspace::Use::kImport));
  ASSERT_TRUE(workspace.SwitchTo(ReaderWorkspace::Use::kPages));
  EXPECT_EQ(workspace.Primary().Available(), primary);
}

TEST(TitleReader, TakesNothingWhereTheWorkspaceIsInUse) {
  Card card;
  ReaderWorkspace workspace;
  ASSERT_TRUE(workspace.Reserve(480));
  TitleReader reader(card.storage, &workspace);
  auto other = bn::reader::ArrayIn<std::byte>(&workspace.Primary(), workspace.Primary().Available() - 40'000);
  ASSERT_NE(other, nullptr);
  EXPECT_FALSE(reader.Take());
  other.reset();
  EXPECT_TRUE(workspace.Primary().Empty()) << "it returned the part that it had borrowed";
  EXPECT_TRUE(reader.Take());
}

}  // namespace
