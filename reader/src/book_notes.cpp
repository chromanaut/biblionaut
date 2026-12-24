#include "reader/book_notes.h"

#include <cstddef>
#include <string>
#include <string_view>

#include "epub/import_reason.h"
#include "reader/book_menu.h"
#include "reader/book_note.h"
#include "reader/shelf_importer.h"

namespace bn::reader {

namespace {

using NotImported = ShelfImporter::NotImported;

// The title of a note about chapter `chapter` of `chapters`: `before`, its
// number among them, and `after`.
std::string ChapterTitle(std::string_view before, std::size_t chapter, std::size_t chapters, std::string_view after) {
  std::string title(before);
  title.append(std::to_string(chapter + 1)).append(" of ").append(std::to_string(chapters)).append(after);
  return title;
}

// The title of a note that the viewer cannot open the book whose file is
// named `file`: the book's name, so that the reader knows which book it is.
std::string CannotOpenTitle(std::string_view file) {
  const std::string_view label = BookMenu::BookLabel(file);
  return label.empty() ? std::string("This book cannot be opened") : std::string(label) + " cannot be opened";
}

// The words of the note of a chapter that the importer refused or cut short:
// which chapter, and why.
void ChapterWords(BookNote note, epub::ImportReason reason, std::size_t chapter, std::size_t chapters,
                  std::string& title, std::string_view& text) {
  const bool refused = note == BookNote::kRefused;
  title = ChapterTitle("Chapter ", chapter, chapters, refused ? " cannot be shown" : " is incomplete");
  switch (reason) {
    case epub::ImportReason::kNoMemory:
      text = refused ? "This chapter is too large for this device to show."
                     : "The rest of this chapter is too large for this device to show.";
      return;
    case epub::ImportReason::kNotXml:
      text = refused ? "This chapter is not formatted correctly in the book, so it cannot be shown."
                     : "This chapter is not formatted correctly in the book, so the rest of it cannot be shown.";
      return;
    case epub::ImportReason::kUnreadable:
      text = refused ? "Part of the book's file is damaged, so this chapter cannot be shown."
                     : "Part of the book's file is damaged, so the rest of this chapter cannot be shown.";
      return;
    case epub::ImportReason::kNoFile:
      text = refused ? "This chapter is missing from the book's file."
                     : "The rest of this chapter could not be read from the book.";
      return;
    case epub::ImportReason::kNone:
      break;
  }
  text = refused ? "This chapter could not be read from the book."
                 : "The rest of this chapter could not be read from the book.";
}

// The words of the note that the viewer could not import a chapter now.
void NotImportedWords(NotImported why, std::size_t chapter, std::size_t chapters, std::string& title,
                      std::string_view& text) {
  title = ChapterTitle("Chapter ", chapter, chapters, " cannot be opened");
  switch (why) {
    case NotImported::kNoEpub:
      text =
          "To open this chapter, the device needs the book's EPUB file, which is not on the memory card. Copy it "
          "back to the card to keep reading.";
      return;
    case NotImported::kNoMemory:
      text = "The device does not have enough free memory to open it right now.";
      return;
    case NotImported::kCardFailed:
      text =
          "The device could not read the book's EPUB file from the memory card. Open and close the menu to try "
          "again.";
      return;
    case NotImported::kCardFull:
      text = "The memory card is full. To open this chapter, delete files that you no longer need from the card.";
      return;
    case NotImported::kTooLarge:
      text = "This book is too large for this device to prepare its chapters.";
      return;
    case NotImported::kOtherRules:
      text = "Reopen this book from the library so the device can prepare it for reading.";
      return;
    case NotImported::kFailed:
      break;
  }
  text = "Something went wrong while preparing it from the book's EPUB file.";
}

// The words of the note that the viewer could not make the bundle of the
// book whose file is named `file` now.
void BookNotImportedWords(NotImported why, std::string_view file, std::string& title, std::string_view& text) {
  title = CannotOpenTitle(file);
  switch (why) {
    case NotImported::kNoEpub:
      text =
          "To open this book, the device needs to prepare it again from its EPUB file, which is not on the memory "
          "card. Copy it back to the card to read this book.";
      return;
    case NotImported::kNoMemory:
      text = "The device does not have enough free memory to prepare it right now.";
      return;
    case NotImported::kCardFull:
      text = "The memory card is full. To open this book, delete files that you no longer need from the card.";
      return;
    case NotImported::kTooLarge:
      text = "This book is too large for this device to open.";
      return;
    case NotImported::kCardFailed:
      text =
          "The device could not read the book's EPUB file from the memory card. Open and close the menu to try "
          "again.";
      return;
    case NotImported::kFailed:
    case NotImported::kOtherRules:  // Only a chapter's import ends this way.
      break;
  }
  text = "Something went wrong while preparing it from its EPUB file.";
}

// The words of the note that the viewer cannot open the book whose file is
// named `file`, or show its page.
void NotOpenedWords(NotOpened why, std::string_view file, std::string& title, std::string_view& text) {
  title = CannotOpenTitle(file);
  switch (why) {
    case NotOpened::kNotABook:
      text = "This file is not a book the device can read.";
      return;
    case NotOpened::kNameTooLong:
      text = "The name of its file on the memory card is too long. Give the file a shorter name to read this book.";
      return;
    case NotOpened::kUnreadable:
      break;
    case NotOpened::kNotPrepared:
      text = "Something went wrong while preparing it from its EPUB file.";
      return;
    case NotOpened::kNothingToShow:
      text = "It has nothing in it the device can show.";
      return;
    case NotOpened::kPageNotSet:
      title = "This page cannot be shown";
      text = "Something went wrong while laying out the page. Open and close the menu to try again.";
      return;
    case NotOpened::kPageNotRead:
      title = "This page cannot be shown";
      text = "The device could not read the book from the memory card. Open and close the menu to try again.";
      return;
  }
  text = "The device could not read it from the memory card.";
}

}  // namespace

NoteWords WordsOf(BookNote note, const NoteReason& reason, std::size_t chapter, std::size_t chapters,
                  std::string_view file) {
  NoteWords words;
  switch (note) {
    case BookNote::kNone:
      break;
    case BookNote::kRefused:
    case BookNote::kCutShort:
      ChapterWords(note, reason.chapter, chapter, chapters, words.title, words.text);
      break;
    case BookNote::kNotImported:
      NotImportedWords(reason.notImported, chapter, chapters, words.title, words.text);
      break;
    case BookNote::kBookNotImported:
      BookNotImportedWords(reason.notImported, file, words.title, words.text);
      break;
    case BookNote::kBookNotOpened:
      NotOpenedWords(reason.notOpened, file, words.title, words.text);
      break;
  }
  return words;
}

NoteWords PreparingBook(std::string_view title) {
  return {.title = title.empty() ? std::string("Preparing the book") : "Preparing " + std::string(title),
          .text = "The book is being prepared for reading, and will open when it is ready."};
}

NoteWords PreparingChapter(std::size_t chapter, std::size_t chapters) {
  return {.title = ChapterTitle("Preparing chapter ", chapter, chapters, {}),
          .text = "This chapter is being prepared for reading, and will open when it is ready."};
}

}  // namespace bn::reader
