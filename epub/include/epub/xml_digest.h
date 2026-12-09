#pragma once

#include <cstdint>
#include <string_view>

#include "epub/xml.h"

// For comparing the XML parser with itself elsewhere (on a device with the
// desktop), or with another parser altogether.

namespace bn::epub {

// Reduces what a parser found in a document, or in several documents one
// after another, to a count and a checksum. Pass it to an XmlParser as the
// handler.
//
// The digest represents each event by the line that `bn-xml events` prints
// for it:
//
//   (name          an element begins
//   Aname value    one of its attributes, in the order they were written
//   )name          an element ends
//   -text          text: everything between two other events, as one line
//   &name          a reference to an entity that the parser did not expand
//
// with each backslash, line end, tab and carriage return in text and values
// written as \\, \n, \t and \r. The checksum is the CRC-32 of those lines,
// each with its line end, and the count is the number of lines. The digest
// keeps none of the lines, so a document of any size costs no memory.
//
// Two parsers that produce the same count and checksum for the same documents
// found the same things in them, in the same order.
class XmlEventDigest final : public XmlHandler {
 public:
  XmlEventDigest() noexcept = default;

  void OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept override;
  void OnEndElement(std::string_view name) noexcept override;
  void OnText(std::string_view text) noexcept override;
  void OnEntity(std::string_view name) noexcept override;

  // Call this when a document ends, however it ended: a line of text may
  // still lack its line end. The count and the checksum then continue into
  // the next document, unless the caller calls Reset().
  void EndDocument() noexcept;

  // Resets the count and the checksum to zero.
  void Reset() noexcept;

  std::uint32_t Checksum() const noexcept { return checksum_; }
  std::uint32_t Events() const noexcept { return events_; }
  // The total length of the lines in bytes: what the checksum covers.
  std::uint64_t Bytes() const noexcept { return bytes_; }

 private:
  void Add(std::string_view bytes) noexcept;
  void AddEscaped(std::string_view raw) noexcept;
  // Ends the current line of text, if there is one.
  void EndText() noexcept;

  std::uint32_t checksum_ = 0;
  std::uint32_t events_ = 0;
  std::uint64_t bytes_ = 0;
  bool inText_ = false;
};

// Whether the tools that check the parser treat a file of this name in an
// EPUB as XML: a name that ends in .xhtml, .html, .htm, .xml, .opf or .ncx,
// in upper or lower case. (An importer relies on the type that the book's
// package file records for each file, not on its name.)
bool HasXmlFileEnding(std::string_view name) noexcept;

}  // namespace bn::epub
