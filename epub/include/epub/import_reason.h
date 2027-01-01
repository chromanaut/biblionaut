#pragma once

#include <cstddef>
#include <cstdint>

// The reason that the importer cut a chapter short or refused it
// (epub/chapter_import.h). A chapter's record in the bundle stores the reason
// as a number (BundleChapter::reason, epub/bundle.h). This header includes no
// other header of the project, so that code can report a record's reason
// without including the importer.

namespace bn::epub {

// The reason in the chapter's record.
enum class ImportReason : std::uint8_t {
  kNone = 0,
  kNoFile,      // The importer could not find or open the chapter's file.
  kUnreadable,  // The importer could not read the file to its end.
  kNotXml,      // The document has an error that the parser does not repair, or an unsupported encoding.
  kNoMemory,    // The parser had too little memory for the document.
};

inline constexpr std::size_t kImportReasons = 5;

// Returns "none", "no file", "unreadable", "not XML", or "no memory".
const char* ImportReasonName(ImportReason reason) noexcept;

}  // namespace bn::epub
