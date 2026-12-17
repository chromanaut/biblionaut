#pragma once

#include "core/trace.h"

// Trace ids of book parsing, listed once as X(index, constant, name,
// argument), in the same form as every other part's list:
//
//   index     the id's number within this part. It is part of the trace
//             format: add new ids at the end, and never reuse or renumber one.
//   constant  what code passes to the trace macros.
//   name      what tools show for it.
//   argument  what the record's number means, or "" if it carries none.
//
// The names are only compiled into the trace tool, never into the firmware.
#define BN_EPUB_TRACE_IDS(X)                                                \
  /* Reading a book's package (epub/package.h); the argument is how the  */ \
  /* read ended, a PackageStatus, where 0 means the package was read.    */ \
  /* Package reads it a piece at a time, and the span runs from the      */ \
  /* start of the read to its end, whatever else ran between the pieces. */ \
  /* The same holds for the spans of its parts.                          */ \
  X(0, kSpanPackageRead, "package_read", "status")                          \
  /* The four parts of that read, in the order in which they run.        */ \
  /* Finding and reading container.xml, which names the package file.    */ \
  X(1, kSpanPackageContainer, "package_container", "")                      \
  /* Finding the package file and parsing it.                            */ \
  X(2, kSpanPackageFile, "package_file", "")                                \
  /* Matching what the spine and the metadata name to the files the      */ \
  /* manifest lists: the argument is how many documents the spine named. */ \
  X(3, kSpanPackageResolve, "package_resolve", "documents")                 \
  /* Walking the ZIP file's directory for the files that the package     */ \
  /* needs: the argument is how many files the manifest lists.           */ \
  X(4, kSpanPackageFindFiles, "package_find_files", "files")                \
  /* Finding the style sheets that a document requests                   */ \
  /* (epub/document_sheets.h), from the start of the search to its end,  */ \
  /* whatever else ran between its steps: the argument is how many       */ \
  /* sheets the finder listed for the document.                          */ \
  X(5, kSpanDocumentSheets, "document_sheets", "sheets")                    \
  /* Importing a chapter (epub/chapter_import.h), from Begin() to the    */ \
  /* end of the import, whatever else ran between its steps: the         */ \
  /* argument is how many blocks the chapter has, or none where the      */ \
  /* importer refused the chapter or the import failed.                  */ \
  X(6, kSpanImportChapter, "import_chapter", "blocks")                      \
  /* Each step of that import, named for what the step did. Opening the  */ \
  /* document to find its style sheets, or a step of the sheet finder.   */ \
  X(7, kSpanImportSheets, "import_sheets", "")                              \
  /* Opening the document to read it.                                    */ \
  X(8, kSpanImportOpen, "import_open", "")                                  \
  /* The parser reading a piece of the document: the argument is how     */ \
  /* many blocks the step wrote.                                         */ \
  X(9, kSpanImportPiece, "import_piece", "blocks")                          \
  /* A step of the segment writer ending the blocks.                     */ \
  X(10, kSpanImportEndBlocks, "import_end_blocks", "")                      \
  /* Opening a picture's file, or a step of reading its size; and the    */ \
  /* step after the last of those, which begins the end of the segment.  */ \
  X(11, kSpanImportSizes, "import_sizes", "")                               \
  /* A step of the segment writer finishing the segment.                 */ \
  X(12, kSpanImportFinish, "import_finish", "")                             \
  /* Committing a chapter to its bundle (epub/bundle.h), from            */ \
  /* BeginCommit() to its end: the argument is the chapter's number.     */ \
  X(13, kSpanBundleCommit, "bundle_commit", "chapter")                      \
  /* Each step of that. Filling the segment out to its last sector.      */ \
  X(14, kSpanCommitFill, "commit_fill", "")                                 \
  /* Syncing the file once the segment is filled out.                    */ \
  X(15, kSpanCommitSyncSegment, "commit_sync_segment", "")                  \
  /* Copying a page of the newer slot, with its changes, to the other    */ \
  /* slot: the argument is the page's index in the slot, from 0.         */ \
  X(16, kSpanCommitCopy, "commit_copy", "page")                             \
  /* Syncing the file once the slot is written.                          */ \
  X(17, kSpanCommitSyncSlot, "commit_sync_slot", "")                        \
  /* Importing a chapter: opening the document, or the parser reading a  */ \
  /* piece of it, for the names that it uses, in a book that has more    */ \
  /* rules than the table has room for (epub/document_names.h).          */ \
  X(18, kSpanImportNames, "import_names", "")

namespace bn::epub {

#define BN_EPUB_TRACE_ID_CONSTANT(index, constant, name, argument) \
  inline constexpr core::SpanId constant = core::MakeSpanId(core::TracePart::kEpub, (index));
BN_EPUB_TRACE_IDS(BN_EPUB_TRACE_ID_CONSTANT)
#undef BN_EPUB_TRACE_ID_CONSTANT

}  // namespace bn::epub
