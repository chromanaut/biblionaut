// The fuzz target for the repairer of a chapter's XHTML (epub/xml_repair.h).
//
// The input:
//
//   byte 0   bits 0 to 2: how many bytes the target gives the repairer at a
//                         time
//            bits 3 to 5: how much room the target gives it to write into
//   the rest a document, or bytes that look like one
//
// What must hold, whatever the bytes are:
//
//   - the repairer finishes, and no call writes more than its room;
//   - it makes no more calls than the bytes it writes, the pieces it takes
//     and a few more, so every call does something;
//   - it writes the same bytes, and counts the same repairs, whatever pieces
//     it reads the document in and whatever room it writes into;
//   - it writes no more than MostWrittenFor() the document's length;
//   - where the parser reads the document whole without repairs, the repairer
//     writes it byte for byte and repairs nothing, unless an element that HTML
//     defines as empty is written with an end tag (`<br></br>`): the repairer
//     puts what is between the two after the element, which the target cannot
//     see when it is a comment, so it leaves such a document out.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/byte_source.h"
#include "epub/xml.h"
#include "epub/xml_repair.h"
#include "fuzz_support.h"

namespace {

using bn::epub::XmlAttributes;
using bn::epub::XmlParser;
using bn::epub::XmlRepairer;
using bn::epub::XmlStatus;

constexpr std::array<std::size_t, 8> kPieces = {1024, 1, 2, 3, 7, 100, 513, 1000};
constexpr std::array<std::size_t, 8> kRooms = {1024, 1, 2, 5, 64, 300, 1000, 1023};
// Memory with which the parser reads any input of this target.
constexpr std::size_t kAmpleBytes = 1048576;

// HTML's elements that never have content, as the repairer knows them.
constexpr std::array<std::string_view, 18> kEmptyElements = {"area",  "base",  "basefont", "bgsound", "br",    "col",
                                                             "embed", "frame", "hr",       "img",     "input", "keygen",
                                                             "link",  "meta",  "param",    "source",  "track", "wbr"};

bool IsEmptyElement(std::string_view name) {
  return std::ranges::any_of(kEmptyElements, [name](std::string_view empty) {
    return name.size() == empty.size() && std::ranges::equal(name, empty, [](char one, char other) {
             return (one >= 'A' && one <= 'Z' ? static_cast<char>(one - 'A' + 'a') : one) == other;
           });
  });
}

// What the repairer wrote.
struct Written {
  std::string text;
  std::uint32_t repairs = 0;
};

Written Repair(std::span<const std::uint8_t> document, std::size_t piece, std::size_t room) {
  std::vector<std::uint8_t> memory(XmlRepairer::kMemoryBytes);
  XmlRepairer repairer;
  repairer.Begin(memory);
  Written written;
  std::vector<std::uint8_t> out(room);
  std::size_t at = 0;
  std::size_t pieces = 0;
  std::size_t calls = 0;
  while (!repairer.Finished()) {
    const std::span<std::uint8_t> space = repairer.Room();
    if (!space.empty()) {
      const std::size_t count = std::min({space.size(), piece, document.size() - at});
      std::copy_n(document.data() + at, count, space.data());
      at += count;
      ++pieces;
      repairer.Received(count);
    }
    const std::size_t made = repairer.Write(out);
    BN_FUZZ_CHECK(made <= out.size(), "the repairer wrote past its room");
    written.text.append(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(made));
    ++calls;
    BN_FUZZ_CHECK(calls <= written.text.size() + pieces + 16, "the repairer made a call that did nothing");
  }
  BN_FUZZ_CHECK(repairer.Room().empty(), "the repairer offered room after the document ended");
  written.repairs = repairer.Repairs();
  return written;
}

// Reads a document without repairs, and notes whether an element that HTML
// defines as empty has an end tag of its own: its end is reported at another
// place in the document than its start, which an empty-element tag is not.
class Listener final : public bn::epub::XmlHandler {
 public:
  explicit Listener(const XmlParser& parser) noexcept : parser_(parser) {}
  void OnStartElement(std::string_view name, const XmlAttributes& /*attributes*/) noexcept override {
    starts_.push_back(IsEmptyElement(name) ? parser_.ByteOffset() : kNotEmpty);
  }
  void OnEndElement(std::string_view /*name*/) noexcept override {
    if (!starts_.empty()) {
      if (starts_.back() != kNotEmpty && starts_.back() != parser_.ByteOffset()) {
        emptyWithEndTag = true;
      }
      starts_.pop_back();
    }
  }
  void OnText(std::string_view /*text*/) noexcept override {}
  void OnEntity(std::string_view /*name*/) noexcept override {}

  bool emptyWithEndTag = false;

 private:
  static constexpr std::uint32_t kNotEmpty = 0xFFFFFFFF;
  const XmlParser& parser_;
  std::vector<std::uint32_t> starts_;
};

class Source final : public bn::core::ByteSource {
 public:
  explicit Source(std::span<const std::uint8_t> bytes) noexcept : bytes_(bytes) {}
  [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> into) noexcept override {
    const std::size_t count = std::min(into.size(), bytes_.size() - at_);
    std::copy_n(bytes_.data() + at_, count, into.data());
    at_ += count;
    return static_cast<std::ptrdiff_t>(count);
  }

 private:
  std::span<const std::uint8_t> bytes_;
  std::size_t at_ = 0;
};

}  // namespace

// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const unsigned choices = input.Byte();
  const std::size_t piece = kPieces.at(choices & 7U);
  const std::size_t room = kRooms.at((choices >> 3U) & 7U);
  const std::span<const std::uint8_t> document = input.Rest();

  const Written whole = Repair(document, XmlRepairer::kInputBytes, 1024);
  const Written parts = Repair(document, piece, room);
  BN_FUZZ_CHECK(parts.text == whole.text && parts.repairs == whole.repairs,
                "the repairer wrote otherwise when the pieces were others");
  BN_FUZZ_CHECK(whole.text.size() <= XmlRepairer::MostWrittenFor(document.size()),
                "the repairer wrote more than it says it can");

  // A document that is XML passes unchanged.
  std::vector<std::uint8_t> memory(kAmpleBytes);
  XmlParser parser(memory);
  Listener listener(parser);
  Source source(document);
  if (parser.Parse(source, listener) == XmlStatus::kOk && parser.Finished() && !listener.emptyWithEndTag) {
    BN_FUZZ_CHECK(
        whole.text.size() == document.size() &&
            std::ranges::equal(whole.text, document,
                               [](char one, std::uint8_t other) { return static_cast<std::uint8_t>(one) == other; }),
        "the repairer changed a document that is XML");
    BN_FUZZ_CHECK(whole.repairs == 0, "the repairer counted repairs in a document that is XML");
  }
  return 0;
}
