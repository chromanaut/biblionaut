#pragma once

#include <array>
#include <cstdint>
#include <string_view>

#include "epub/document_sheets.h"

namespace bn::epub {

// Summarizes the sheets that DocumentSheets finds for a book's documents as
// counts and a checksum, to compare a device's result with the desktop's, or
// with that of another implementation (docs/document-sheets.md).
//
// Call Reset() after DocumentSheets::BeginBook(), and Add() after each search.
//
// The checksum is the CRC-32 of these lines, each with a line feed at its end:
//
//   D path           A document.
//   S path           Each sheet in the document's list, or `S <style>` for the
//                    document's own rules.
//   X kind count     Each kind of thing left out for the document, by
//                    SheetLeftOutName(), in the order of SheetLeftOut.
//   N                Instead of the S and X lines, if the document could not be
//                    opened.
//
// `bn-css sheets` prints the same D and S lines, but escapes some bytes with a
// backslash.
class SheetsDigest {
 public:
  SheetsDigest() noexcept = default;

  // Clears the digest. The LeftOut() counts of the book's DocumentSheets must
  // also be zero then.
  void Reset() noexcept;

  // Adds the document at `path`, for which `sheets` has just finished a search.
  // The X lines cover what `sheets` has left out since the previous Add() of a
  // document that it could open.
  void Add(std::string_view path, const DocumentSheets& sheets) noexcept;
  // Adds a document for which the caller began no search, because it could not
  // open the document.
  void AddUnopened(std::string_view path) noexcept;

  std::uint32_t Checksum() const noexcept { return checksum_; }
  // The number of documents, and how many of them could not be opened.
  std::uint32_t Documents() const noexcept { return documents_; }
  std::uint32_t Unopened() const noexcept { return unopened_; }
  // The number of sheets in all the lists together, and the number of documents
  // that have their own `<style>` rules.
  std::uint64_t Given() const noexcept { return given_; }
  std::uint32_t WithOwnStyle() const noexcept { return withOwnStyle_; }

 private:
  void Line(std::string_view mark, std::string_view text) noexcept;

  std::uint32_t checksum_ = 0;
  std::uint32_t documents_ = 0;
  std::uint32_t unopened_ = 0;
  std::uint64_t given_ = 0;
  std::uint32_t withOwnStyle_ = 0;
  // DocumentSheets::LeftOut() for each kind, after the last document.
  std::array<std::uint32_t, kSheetLeftOutKinds> leftOut_{};
};

}  // namespace bn::epub
