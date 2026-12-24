#include "reader/book_notes.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "epub/import_reason.h"
#include "reader/book_note.h"
#include "reader/shelf_importer.h"

namespace {

using bn::epub::ImportReason;
using bn::reader::BookNote;
using bn::reader::NoteReason;
using bn::reader::NoteWords;
using bn::reader::NotOpened;
using bn::reader::PreparingBook;
using bn::reader::PreparingChapter;
using bn::reader::WordsOf;
using NotImported = bn::reader::ShelfImporter::NotImported;

constexpr NotImported kNotImported[] = {
    NotImported::kNoEpub,   NotImported::kNoMemory, NotImported::kFailed,     NotImported::kCardFailed,
    NotImported::kCardFull, NotImported::kTooLarge, NotImported::kOtherRules,
};

constexpr NotOpened kNotOpened[] = {
    NotOpened::kNotABook,      NotOpened::kNameTooLong, NotOpened::kUnreadable,  NotOpened::kNotPrepared,
    NotOpened::kNothingToShow, NotOpened::kPageNotSet,  NotOpened::kPageNotRead,
};

// The words of the note `note` for each of its reasons, of the second of three
// chapters of Dune.
std::vector<NoteWords> EveryReason(BookNote note) {
  std::vector<NoteWords> words;
  const auto add = [&words, note](const NoteReason& reason) {
    words.push_back(WordsOf(note, reason, 1, 3, "Dune.epub"));
  };
  switch (note) {
    case BookNote::kNone:
      add({});
      break;
    case BookNote::kRefused:
    case BookNote::kCutShort:
      for (std::size_t reason = 0; reason < bn::epub::kImportReasons; ++reason) {
        add({.chapter = static_cast<ImportReason>(reason)});
      }
      break;
    case BookNote::kNotImported:
    case BookNote::kBookNotImported:
      for (const NotImported why : kNotImported) {
        add({.notImported = why});
      }
      break;
    case BookNote::kBookNotOpened:
      for (const NotOpened why : kNotOpened) {
        add({.notOpened = why});
      }
      break;
  }
  return words;
}

constexpr BookNote kNotes[] = {BookNote::kRefused, BookNote::kCutShort, BookNote::kNotImported,
                               BookNote::kBookNotImported, BookNote::kBookNotOpened};

TEST(BookNotes, NameTheChapterAndHowManyTheBookHas) {
  for (const NoteWords& words : EveryReason(BookNote::kRefused)) {
    EXPECT_EQ(words.title, "Chapter 2 of 3 cannot be shown");
  }
  for (const NoteWords& words : EveryReason(BookNote::kCutShort)) {
    EXPECT_EQ(words.title, "Chapter 2 of 3 is incomplete");
  }
  for (const NoteWords& words : EveryReason(BookNote::kNotImported)) {
    EXPECT_EQ(words.title, "Chapter 2 of 3 cannot be opened");
  }
  EXPECT_EQ(PreparingChapter(1, 3).title, "Preparing chapter 2 of 3");
}

TEST(BookNotes, NameTheBookByItsFileWithoutTheEnding) {
  for (const NoteWords& words : EveryReason(BookNote::kBookNotImported)) {
    EXPECT_EQ(words.title, "Dune cannot be opened");
  }
  for (const NotOpened why : kNotOpened) {
    const bool page = why == NotOpened::kPageNotSet || why == NotOpened::kPageNotRead;
    EXPECT_EQ(WordsOf(BookNote::kBookNotOpened, {.notOpened = why}, 0, 0, "Dune.epub").title,
              page ? "This page cannot be shown" : "Dune cannot be opened");
  }
  EXPECT_EQ(WordsOf(BookNote::kBookNotOpened, {}, 0, 0, "").title, "This book cannot be opened");
  EXPECT_EQ(PreparingBook("Dune").title, "Preparing Dune");
  EXPECT_EQ(PreparingBook("").title, "Preparing the book");
}

TEST(BookNotes, StateInASentenceWhyInWordsThatSayNothingOfHowTheFirmwareWorks) {
  std::vector<NoteWords> all = {PreparingBook("Dune"), PreparingBook(""), PreparingChapter(1, 3)};
  for (const BookNote note : kNotes) {
    const std::vector<NoteWords> words = EveryReason(note);
    all.insert(all.end(), words.begin(), words.end());
  }
  for (const NoteWords& words : all) {
    ASSERT_FALSE(words.title.empty());
    ASSERT_FALSE(words.text.empty()) << words.title;
    EXPECT_NE(words.title.back(), '.') << words.title;
    EXPECT_EQ(words.text.back(), '.') << words.text;
    std::string said = words.title + " " + std::string(words.text);
    std::ranges::transform(said, said.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const char* term : {"import", "bundle", "segment", "refused", "spine", "xml", "zip"}) {
      EXPECT_EQ(said.find(term), std::string::npos) << said;
    }
  }
}

TEST(BookNotes, GiveEachReasonItsOwnText) {
  const auto text = [](BookNote note, const NoteReason& reason) {
    return WordsOf(note, reason, 1, 3, "Dune.epub").text;
  };
  std::set<std::string_view> texts;
  for (const NotImported why : kNotImported) {
    texts.insert(text(BookNote::kNotImported, {.notImported = why}));
  }
  EXPECT_EQ(texts.size(), std::size(kNotImported));
  texts.clear();
  for (const NotImported why : {NotImported::kNoEpub, NotImported::kNoMemory, NotImported::kFailed,
                                NotImported::kCardFailed, NotImported::kCardFull, NotImported::kTooLarge}) {
    texts.insert(text(BookNote::kBookNotImported, {.notImported = why}));
  }
  EXPECT_EQ(texts.size(), 6U);
  texts.clear();
  for (const NotOpened why : kNotOpened) {
    texts.insert(text(BookNote::kBookNotOpened, {.notOpened = why}));
  }
  EXPECT_EQ(texts.size(), std::size(kNotOpened));
}

TEST(BookNotes, HaveNoWordsForAPageOfText) {
  const NoteWords words = WordsOf(BookNote::kNone, {}, 1, 3, "Dune.epub");
  EXPECT_TRUE(words.title.empty());
  EXPECT_TRUE(words.text.empty());
}

}  // namespace
