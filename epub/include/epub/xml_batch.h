#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

// Stores the events that expat reports in one step of an XmlParser, in order,
// until the parser passes them to its handler (docs/xml.md, Batches).
//
// An event is a tag, a piece of text, or a reference to an entity, with its
// byte offset in the document. The batch copies the text, because expat's copy
// is valid only during expat's call. The caller provides the memory.
//
// Used by one task at a time.

namespace bn::epub {

class XmlBatch {
 public:
  enum class Kind : std::uint8_t { kStart, kEnd, kText, kEntity };

  // One event. Valid until the next Add() or Begin().
  struct Event {
    Kind kind = Kind::kText;
    std::uint32_t byteOffset = 0;
    std::string_view text;  // The element's name, the text, or the entity's name.
    // The attributes of a start tag: name, value, name, value, ..., each with a
    // null at its end. starts[i] is where string i begins in `strings`.
    const char* strings = nullptr;
    const std::uint16_t* starts = nullptr;
    std::size_t attributes = 0;
  };

  // Empties the batch, and sets the memory for events. `memory` may be empty.
  // Nothing else may use it while the batch has events.
  void Begin(std::span<std::uint8_t> memory) noexcept;

  // Adds an event. `pairs` is a start tag's attributes, as expat passes them:
  // name, value, name, value, ..., and then a null. It is null for every other
  // event. Returns false, and adds nothing, if the event does not fit. After
  // the first Take(), do not call Add() until the batch is empty.
  [[nodiscard]] bool Add(Kind kind, std::uint32_t byteOffset, std::string_view text, const char* const* pairs) noexcept;

  // Removes the first event and returns it. The batch must not be empty.
  Event Take() noexcept;

  bool Empty() const noexcept { return taken_ == used_; }
  // How many bytes of memory are left for events.
  std::size_t Room() const noexcept { return memory_.size() - used_; }

  // Returns the most memory that the events of one token need. The token has at
  // most `bytes` bytes, and the DOCTYPE declares no values for attributes.
  //
  // Conversion to UTF-8 can double the token's length. Each attribute needs six
  // bytes besides its name and value, but has at least four other bytes in the
  // document, which double to eight. The 64 bytes are for the records: two for
  // an empty-element tag, or at most three for text, which expat converts a
  // kilobyte at a time.
  static constexpr std::size_t MostTokenBytesFor(std::size_t bytes) noexcept { return (2 * bytes) + 64; }

 private:
  // The header of an event in memory. The event's strings follow it.
  struct Record {
    std::uint32_t byteOffset = 0;
    std::uint16_t bytes = 0;      // The size of the event, with this record.
    std::uint16_t textBytes = 0;  // The length of the text.
    std::uint16_t attributes = 0;
    Kind kind = Kind::kText;
    bool sameName = false;  // Whether this end tag ends the element of the previous event, which has the name.
  };

  std::span<std::uint8_t> memory_;
  std::size_t used_ = 0;      // The size of the events.
  std::size_t taken_ = 0;     // The size of the events that Take() has returned.
  bool afterStart_ = false;   // Whether the last event added is a start tag.
  std::string_view started_;  // The name in the last event that Take() returned, if it is a start tag.
};

}  // namespace bn::epub
