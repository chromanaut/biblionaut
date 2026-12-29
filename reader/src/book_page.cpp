#include "reader/book_page.h"

namespace bn::reader {

BookPage BookPage::OfText(std::size_t chapter, const layout::ChapterPage& layout) noexcept {
  BookPage page;
  page.chapter_ = chapter;
  page.layout_ = layout;
  return page;
}

BookPage BookPage::OfNote(std::size_t chapter, BookNote note, const NoteReason& reason,
                          layout::ChapterPlace at) noexcept {
  BookPage page = None(chapter, note, reason);
  page.layout_.found = true;
  page.layout_.first = at;
  page.layout_.next = at;
  return page;
}

BookPage BookPage::None(std::size_t chapter, BookNote note, const NoteReason& reason) noexcept {
  BookPage page;
  page.chapter_ = chapter;
  page.note_ = note;
  page.reason_ = reason;
  return page;
}

bool BookPage::SameText(const BookPage& other) const noexcept {
  return HasText() && other.HasText() && chapter_ == other.chapter_ && First() == other.First() &&
         Next() == other.Next();
}

}  // namespace bn::reader
