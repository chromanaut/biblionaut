#pragma once

#include "core/trace.h"

// The trace IDs of book parsing, each listed once as X(index, constant, name,
// argument), like every other part's list:
//
//   index     The ID's number within this part. It is part of the trace
//             format: add new IDs at the end, and never reuse or renumber one.
//   constant  What code passes to the trace macros.
//   name      What the tools show for the ID.
//   argument  The meaning of the record's number, or "" if it has none.
//
// The trace tool contains the names, but the firmware does not.
#define BN_EPUB_TRACE_IDS(X)                                                   \
  /* Reading a book's package (epub/package.h), from the start to the       */ \
  /* end. Package reads in steps, and the span also covers whatever         */ \
  /* ran between the steps, as do the spans of its four parts. The          */ \
  /* argument is a PackageStatus, where 0 means that Package read the       */ \
  /* book.                                                                  */ \
  X(0, kSpanPackageRead, "package_read", "status")                             \
  /* The first part of reading the package: finding and reading             */ \
  /* container.xml, which names the package file.                           */ \
  X(1, kSpanPackageContainer, "package_container", "")                         \
  /* The second part: finding and parsing the package file.                 */ \
  X(2, kSpanPackageFile, "package_file", "")                                   \
  /* The third part: finding the spine's and the metadata's files in the    */ \
  /* manifest. The argument is how many documents the spine has.            */ \
  X(3, kSpanPackageResolve, "package_resolve", "documents")                    \
  /* The last part: walking the ZIP file's directory for the files that the */ \
  /* package needs. The argument is the number of files in the manifest.    */ \
  X(4, kSpanPackageFindFiles, "package_find_files", "files")                   \
  /* Finding the style sheets of a document                                 */ \
  /* (epub/document_sheets.h), from the start to the end, including         */ \
  /* whatever ran between the steps. The argument is the number of          */ \
  /* sheets found.                                                          */ \
  X(5, kSpanDocumentSheets, "document_sheets", "sheets")                       \
  /* Importing a chapter (epub/chapter_import.h), from Begin() to the end,  */ \
  /* including whatever ran between the steps. The argument is the number   */ \
  /* of blocks in the chapter, or 0 if the importer refused the chapter or  */ \
  /* failed.                                                                */ \
  X(6, kSpanImportChapter, "import_chapter", "blocks")                         \
  /* A step of an import, as are the next five and import_names: opening    */ \
  /* the document to find its style sheets, or a step of that search.       */ \
  X(7, kSpanImportSheets, "import_sheets", "")                                 \
  /* Opening the document to read it.                                       */ \
  X(8, kSpanImportOpen, "import_open", "")                                     \
  /* Parsing a piece of the document. The argument is the number of blocks  */ \
  /* that the step wrote.                                                   */ \
  X(9, kSpanImportPiece, "import_piece", "blocks")                             \
  /* Ending the blocks in the segment writer.                               */ \
  X(10, kSpanImportEndBlocks, "import_end_blocks", "")                         \
  /* Opening a picture's file, or reading its size. The step after the last */ \
  /* picture begins to finish the segment.                                  */ \
  X(11, kSpanImportSizes, "import_sizes", "")                                  \
  /* Finishing the segment in the segment writer.                           */ \
  X(12, kSpanImportFinish, "import_finish", "")                                \
  /* Committing a chapter to its bundle (epub/bundle.h), from BeginCommit() */ \
  /* to the end. The argument is the chapter's number.                      */ \
  X(13, kSpanBundleCommit, "bundle_commit", "chapter")                         \
  /* A step of a commit, as are the next three: padding the last sector.    */ \
  X(14, kSpanCommitFill, "commit_fill", "")                                    \
  /* Syncing the file after the segment is padded.                          */ \
  X(15, kSpanCommitSyncSegment, "commit_sync_segment", "")                     \
  /* Copying a page of the newer slot, with its changes, to the other slot. */ \
  /* The argument is the page's index in the slot.                          */ \
  X(16, kSpanCommitCopy, "commit_copy", "page")                                \
  /* Syncing the file after the slot is written.                            */ \
  X(17, kSpanCommitSyncSlot, "commit_sync_slot", "")                           \
  /* Reading the names that a document uses, in a book with more rules than */ \
  /* the table has room for (epub/document_names.h): opening the document,  */ \
  /* or parsing a piece of it.                                              */ \
  X(18, kSpanImportNames, "import_names", "")

namespace bn::epub {

#define BN_EPUB_TRACE_ID_CONSTANT(index, constant, name, argument) \
  inline constexpr core::SpanId constant = core::MakeSpanId(core::TracePart::kEpub, (index));
BN_EPUB_TRACE_IDS(BN_EPUB_TRACE_ID_CONSTANT)
#undef BN_EPUB_TRACE_ID_CONSTANT

}  // namespace bn::epub
