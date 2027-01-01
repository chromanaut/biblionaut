#pragma once

#include <cstdint>
#include <string_view>

#include "epub/xml.h"

// For comparing what the parser finds on a device with what it finds on the
// desktop, or with another parser.

namespace bn::epub {

// A handler that reduces the events of one or more documents to a count and a
// checksum.
//
// The digest represents each event by the line that `bn-xml events` prints for
// it:
//
//   (name          the start of an element
//   Aname value    an attribute, in the order of the document
//   )name          the end of an element
//   -text          text: everything between two other events, as one line
//   &name          a reference to an entity that the parser did not expand
//
// In text and values, a backslash, a line feed, a tab, and a carriage return
// become \\, \n, \t, and \r. The checksum is the CRC-32 of the lines with their
// line feeds, and the count is the number of lines. The digest stores no lines.
//
// If two parsers produce the same count and checksum, they found the same
// things in the same order.
class XmlEventDigest final : public XmlHandler {
 public:
  XmlEventDigest() noexcept = default;

  void OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept override;
  void OnEndElement(std::string_view name) noexcept override;
  void OnText(std::string_view text) noexcept override;
  void OnEntity(std::string_view name) noexcept override;

  // Call this after each document, even if the document failed: it ends an
  // unfinished line of text. The count and the checksum continue with the next
  // document, unless the caller calls Reset().
  void EndDocument() noexcept;

  // Resets the count and the checksum to zero.
  void Reset() noexcept;

  std::uint32_t Checksum() const noexcept { return checksum_; }
  std::uint32_t Events() const noexcept { return events_; }
  // The total length of the lines, in bytes.
  std::uint64_t Bytes() const noexcept { return bytes_; }

 private:
  void Add(std::string_view bytes) noexcept;
  void AddEscaped(std::string_view raw) noexcept;
  // Ends the current line of text, if there is any.
  void EndText() noexcept;

  std::uint32_t checksum_ = 0;
  std::uint32_t events_ = 0;
  std::uint64_t bytes_ = 0;
  bool inText_ = false;
};

// Returns whether the tools that check the parser treat a file with this name
// as XML: whether the name ends in .xhtml, .html, .htm, .xml, .opf, or .ncx, in
// any case. The importer uses the type in the package file instead.
bool HasXmlFileEnding(std::string_view name) noexcept;

}  // namespace bn::epub
