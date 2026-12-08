#pragma once

#include <array>
#include <cstdint>
#include <string_view>

#include "epub/document_sheets.h"

// Summarizes the sheets found for a book's documents, so that one result
// can be compared with another: a device's with the desktop's, or with a
// result from a separate implementation.

namespace bn::epub {

// What the documents of a book received, reduced to counts and a checksum.
// Call Reset() when a book begins (DocumentSheets::BeginBook()), and Add()
// for each document once DocumentSheets has found its sheets.
//
// The digest represents each document as lines:
//
//   D path           the document, by its path in the book
//   S path           each sheet it receives, in the order of its list;
//                    `S <style>` for the sheet of its own `<style>` rules
//   X kind count     each kind of thing left out for it, in the order of
//                    SheetLeftOut, as SheetLeftOutName() names it, with
//                    the count; no line for a kind with none
//
// and a document that could not be opened as its `D` line followed by `N`.
// The checksum is the CRC-32 of those lines, each with its line ending.
// The `D` and `S` lines are the ones that `bn-css sheets` prints, except
// for a byte that the tool escapes with a backslash. The digest stores
// none of the lines.
//
// Two results with the same checksum covered the same documents in the
// same order, gave each the same sheets in the same order, and left out
// the same number of things of each kind for each document.
class SheetsDigest {
 public:
  SheetsDigest() noexcept = default;

  // Clears the digest, for a book whose counts of what was left out also
  // start from zero.
  void Reset() noexcept;

  // Adds the document at `path`, whose sheets `sheets` has just finished
  // finding, or which `sheets` could not open. What was left out for it is
  // what `sheets` has counted since the previous document was added.
  void Add(std::string_view path, const DocumentSheets& sheets) noexcept;
  // Adds a document that could not be opened before anything could ask
  // for its sheets.
  void AddUnopened(std::string_view path) noexcept;

  std::uint32_t Checksum() const noexcept { return checksum_; }
  // How many documents were added, and how many of them could not be opened.
  std::uint32_t Documents() const noexcept { return documents_; }
  std::uint32_t Unopened() const noexcept { return unopened_; }
  // How many sheets the documents received, counting a sheet once for each
  // document that has it; and how many documents have rules of their own.
  std::uint64_t Given() const noexcept { return given_; }
  std::uint32_t WithOwnStyle() const noexcept { return withOwnStyle_; }

 private:
  void Line(std::string_view mark, std::string_view text) noexcept;

  std::uint32_t checksum_ = 0;
  std::uint32_t documents_ = 0;
  std::uint32_t unopened_ = 0;
  std::uint64_t given_ = 0;
  std::uint32_t withOwnStyle_ = 0;
  // What had been left out, by kind, when the last document was added.
  std::array<std::uint32_t, kSheetLeftOutKinds> leftOut_{};
};

}  // namespace bn::epub
