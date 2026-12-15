#pragma once

#include <cstddef>
#include <cstdint>

// Why the importer cut a chapter short or refused it (epub/chapter_import.h).
// A chapter's record in the bundle stores the reason as a number
// (BundleChapter::reason, epub/bundle.h). Code that reads a record and reports
// its reason needs this header and nothing else of the importer, so this
// header includes none of the project's other headers.

namespace bn::epub {

// The reason that the chapter's record holds.
enum class ImportReason : std::uint8_t {
  kNone = 0,
  kNoFile,      // The book has no such file, or it could not be opened.
  kUnreadable,  // The file could not be read to its end: it is damaged in the book.
  kNotXml,      // The document is not XML from where the chapter ends.
  kNoMemory,    // The parser had too little memory for the document.
};

inline constexpr std::size_t kImportReasons = 5;

// "none", "no file", "unreadable", "not XML", "no memory".
const char* ImportReasonName(ImportReason reason) noexcept;

}  // namespace bn::epub
