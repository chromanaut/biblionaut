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
  /* Reading a book's package (epub/package.h), and how that ended, a    */ \
  /* PackageStatus: 0 is read. It is read a piece at a time, and this is */ \
  /* from its beginning to its end, whatever else was done between the   */ \
  /* pieces. The same goes for its parts.                                */ \
  X(0, kSpanPackageRead, "package_read", "status")                          \
  /* The four parts of that, in the order they come. Finding and reading */ \
  /* container.xml, which names the package file.                        */ \
  X(1, kSpanPackageContainer, "package_container", "")                      \
  /* Finding the package file and parsing it.                            */ \
  X(2, kSpanPackageFile, "package_file", "")                                \
  /* Matching what the spine and the metadata name to the files the      */ \
  /* manifest lists: the argument is how many documents the spine named. */ \
  X(3, kSpanPackageResolve, "package_resolve", "documents")                 \
  /* Going through the ZIP file's directory for the files that are       */ \
  /* wanted: the argument is how many files the manifest lists.          */ \
  X(4, kSpanPackageFindFiles, "package_find_files", "files")                \
  /* Finding the style sheets a document asks for                        */ \
  /* (epub/document_sheets.h), from its beginning to its end, whatever   */ \
  /* else was done between its steps: the argument is how many sheets    */ \
  /* the document was given.                                             */ \
  X(5, kSpanDocumentSheets, "document_sheets", "sheets")                    \
  /* Importing a chapter (epub/chapter_import.h), from Begin() to its    */ \
  /* end, whatever else was done between its steps: the argument is how  */ \
  /* many blocks the chapter has, none where it was refused or failed.   */ \
  X(6, kSpanImportChapter, "import_chapter", "blocks")                      \
  /* Each step of that, named for what it did. Opening the document for  */ \
  /* its style sheets, or a step of the finder of sheets.                */ \
  X(7, kSpanImportSheets, "import_sheets", "")                              \
  /* Opening the document to read it.                                    */ \
  X(8, kSpanImportOpen, "import_open", "")                                  \
  /* Having the parser read a piece of the document: the argument is how */ \
  /* many blocks the step wrote.                                         */ \
  X(9, kSpanImportPiece, "import_piece", "blocks")                          \
  /* A step of the segment's writer ending the blocks.                   */ \
  X(10, kSpanImportEndBlocks, "import_end_blocks", "")                      \
  /* Opening a picture's file, or a step of reading its size; and the    */ \
  /* step after the last, which begins the segment's end.                */ \
  X(11, kSpanImportSizes, "import_sizes", "")                               \
  /* A step of the segment's writer finishing the segment.               */ \
  X(12, kSpanImportFinish, "import_finish", "")                             \
  /* Committing a chapter to its bundle (epub/bundle.h), from            */ \
  /* BeginCommit() to its end: the argument is the chapter's number.     */ \
  X(13, kSpanBundleCommit, "bundle_commit", "chapter")                      \
  /* Each step of that. Filling the segment out to its last sector.      */ \
  X(14, kSpanCommitFill, "commit_fill", "")                                 \
  /* Syncing the file once the segment is filled out.                    */ \
  X(15, kSpanCommitSyncSegment, "commit_sync_segment", "")                  \
  /* Copying a page of the slot in force, changed, to the other: the     */ \
  /* argument is which page of the slot, from 0.                         */ \
  X(16, kSpanCommitCopy, "commit_copy", "page")                             \
  /* Syncing the file once the slot is written.                          */ \
  X(17, kSpanCommitSyncSlot, "commit_sync_slot", "")

namespace bn::epub {

#define BN_EPUB_TRACE_ID_CONSTANT(index, constant, name, argument) \
  inline constexpr core::SpanId constant = core::MakeSpanId(core::TracePart::kEpub, (index));
BN_EPUB_TRACE_IDS(BN_EPUB_TRACE_ID_CONSTANT)
#undef BN_EPUB_TRACE_ID_CONSTANT

}  // namespace bn::epub
