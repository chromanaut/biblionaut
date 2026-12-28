#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

// Keeps what expat reports in one step of an XmlParser, in order, until the
// parser reports it to its handler (epub/xml.h, Batches).
//
// An event is a tag, a piece of text or a reference to an entity, with its byte
// offset in the document. The batch copies the names, the values and the text,
// because expat's own copies last only as long as the call that passes them.
// The caller provides the memory, and an event that has no room is left out.

namespace bn::epub {

class XmlBatch {
 public:
  enum class Kind : std::uint8_t { kStart, kEnd, kText, kEntity };

  // One event, valid until the next Add() or Begin().
  struct Event {
    Kind kind = Kind::kText;
    std::uint32_t byteOffset = 0;
    std::string_view text;  // The element's name, the text, or the entity's name.
    // For a start tag, the names and the values of its attributes in turn: each
    // ends with a null, and begins as far into `strings` as `starts` says.
    const char* strings = nullptr;
    const std::uint16_t* starts = nullptr;
    std::size_t attributes = 0;
  };

  // Prepares to keep events in `memory`, which may be empty, and forgets those
  // that the batch kept. The memory must stay alive, and nothing else may use
  // it, for as long as the batch keeps events there.
  void Begin(std::span<std::uint8_t> memory) noexcept;

  // Keeps an event after the others. `pairs` is a start tag's attributes, as
  // expat passes them: name, value, name, value, ..., ended by a null. It is
  // null for every other event. Returns false, and keeps nothing of the event,
  // if it has no room. Must not be called once Take() has taken an event, until
  // it has taken them all.
  [[nodiscard]] bool Add(Kind kind, std::uint32_t byteOffset, std::string_view text, const char* const* pairs) noexcept;

  // Takes the first of the events that remain, of which there must be one.
  Event Take() noexcept;

  bool Empty() const noexcept { return taken_ == used_; }
  // How many more bytes of memory the batch has for events.
  std::size_t Room() const noexcept { return memory_.size() - used_; }

  // The most memory that the events of one token of a document take, where the
  // token is at most `bytes` long and the document's type declares no
  // attributes. A change to UTF-8 can double a token's bytes. An attribute
  // takes six bytes besides its name and its value, and at least four in the
  // document, which double to eight. The rest is for the records of the events:
  // two for an empty-element tag, and at most three for a piece of text, which
  // expat converts a kilobyte at a time.
  static constexpr std::size_t MostTokenBytesFor(std::size_t bytes) noexcept { return (2 * bytes) + 64; }

 private:
  // What precedes each event's strings in memory.
  struct Record {
    std::uint32_t byteOffset = 0;
    std::uint16_t bytes = 0;      // Of memory that the event takes, with this record.
    std::uint16_t textBytes = 0;  // The length of its text.
    std::uint16_t attributes = 0;
    Kind kind = Kind::kText;
    bool sameName = false;  // An end tag of the element that the event before began: its name is there.
  };

  std::span<std::uint8_t> memory_;
  std::size_t used_ = 0;      // How much of the memory the events take,
  std::size_t taken_ = 0;     // and how much of that Take() has taken.
  bool afterStart_ = false;   // The last event kept is a start tag.
  std::string_view started_;  // The name in the last event taken, if that is a start tag.
};

}  // namespace bn::epub
