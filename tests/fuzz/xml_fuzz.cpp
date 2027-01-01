// The fuzz target for the XML parser (epub/xml.h), for its batches
// (epub/xml_batch.h), and for the limiter that shortens long tokens before the
// parser reads them (epub/xml_token_limit.h). It also tests the heap inside a
// block (core/region_heap.h) as expat uses it.
//
// The input:
//
//   byte 0   bits 0 and 1: how much memory the parser has
//            bits 2 to 4:  how many bytes the source returns from a call
//            bits 5 to 7:  what happens besides the parsing: nothing (0); the
//                          handler stops the parser at the first, second,
//                          third, tenth, or hundredth call (1 to 5); the
//                          handler tries to use the parser (6); or the target
//                          stops the parser between two steps (7)
//   the rest a document, or arbitrary bytes
//
// The target parses the document three times: without a limit on the tags in a
// step, with a limit, and in batches, where the handler may request pauses. The
// document's length chooses the limits and the pauses. The target checks that:
//
//   - parsing ends with a status that it may end with;
//   - a step calls its source at most once, and reads at most kChunkBytes;
//   - the heap is consistent after every step, the parser frees only memory
//     that the heap allocated, and the parser reports kNoMemory only if the
//     heap failed an allocation;
//   - every name, value, and piece of text is in memory in full, which
//     AddressSanitizer checks, and text arrives in whole characters;
//   - Find() finds an attribute by its name;
//   - the text is at most twice as long as the bytes read, which is the most
//     that a change of encoding can produce. An entity therefore cannot expand
//     into a long text;
//   - a step begins at most kChunkBytes / 3 + 1 elements: as many as fit in its
//     chunk, and one that an earlier chunk began. The parser therefore holds
//     back nothing for a later step;
//   - with a limit, a step reports at most one tag more than the limit, and a
//     step that resumes a paused chunk reads nothing;
//   - all three passes report the same calls and end the same way. If a pass
//     ran out of memory, the calls of the shorter pass equal the first calls of
//     the longer one. The target does not compare the calls if it stopped the
//     parser between steps;
//   - the calls of a batch arrive with the same byte offsets as without
//     batches. After a pause, a step reports nothing more, except the end of an
//     empty element;
//   - ByteOffset() is never past what the parser has read;
//   - a parser that a handler stopped reports nothing more. Begin() and Step()
//     do nothing if a handler calls them;
//   - CaptureBatch() never calls the handler, and captures the same events as a
//     direct parse of the repaired XHTML, up to any request for a replay;
//   - afterward, the same parser reads a small well-formed document correctly.
//
// The target also passes the document to the limiter alone, with each limit in
// kTokenLimits. The highest of these limits is the lowest that any parser has
// (MostTokenBytesFor()), and the others are far below it, so that even a short
// document has tokens to shorten. The target checks that:
//
//   - the limiter keeps the same bytes however the target divides the document,
//     and never keeps more bytes of a piece than the piece has;
//   - a document in which it shortens no token passes unchanged;
//   - if the document is well-formed, the result is too, with the same tags,
//     entities, and text. The attributes that an element keeps are its first
//     ones, and each keeps the start of its value. The target skips this check
//     if the document declares attributes (ATTLIST), because a default can
//     replace an attribute that the limiter dropped.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/byte_source.h"
#include "epub/xml.h"
#include "epub/xml_batch.h"
#include "epub/xml_token_limit.h"
#include "fuzz_support.h"

namespace {

using bn::epub::XmlAttributes;
using bn::epub::XmlParser;
using bn::epub::XmlStatus;

// The first two sizes are enough for any small document. With the others, the
// parser cannot begin or soon runs out of memory, which tests how it handles a
// failed allocation.
constexpr std::array<std::size_t, 4> kMemoryBytes = {32768, 16384, 8192, 2048};
constexpr unsigned kAmpleMemories = 2;
constexpr std::array<std::size_t, 8> kSourcePieces = {1024, 1, 2, 7, 100, 513, 1000, 1023};

// The values of bits 5 to 7 of byte 0 for a handler that tries to use the
// parser, and for a target that stops the parser between two steps.
constexpr unsigned kMeddles = 6;
constexpr unsigned kStoppedBetweenSteps = 7;
// For the lower values: the call at which the handler stops the parser; 0 for
// never.
constexpr std::array<std::uint32_t, 6> kStopAt = {0, 1, 2, 3, 10, 100};
// The tag limits for the second parse.
constexpr std::array<std::size_t, 4> kTagLimits = {1, 2, 3, 16};
// The choices for the third parse: the memory for batches, the limit on tags,
// and the number of tags after which the handler requests a pause (0 for
// never). The document's length selects one of each, and can select every
// combination.
constexpr std::array<std::size_t, 2> kBatchBytes = {4096, XmlParser::kLeastBatchBytes};
constexpr std::array<std::size_t, 2> kBatchTagLimits = {16, XmlParser::kAllTags};
constexpr std::array<std::size_t, 3> kPauseEvery = {0, 1, 3};
// The limits with which the target tests the limiter alone.
constexpr std::array<std::size_t, 4> kTokenLimits = {64, 100, 300, 928};
// Enough memory for the parser to shorten no token of any input.
constexpr std::size_t kAmpleBytes = 1048576;

std::span<const std::uint8_t> BytesOf(std::string_view text) {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): to view characters as bytes.
  return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

// Checks and records a document's calls. It also stops the parser, tries to use
// it, or requests pauses, as the constructor's arguments specify.
class Listener final : public bn::epub::XmlHandler {
 public:
  Listener(XmlParser& parser, std::uint32_t stopAt, bool meddles, std::size_t pauseEvery) noexcept
      : parser_(parser), stopAt_(stopAt), meddles_(meddles), pauseEvery_(pauseEvery) {}

  void BeginStep() noexcept { paused_ = false; }

  void OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept override {
    BN_FUZZ_CHECK(!name.empty(), "an element with no name began");
    (void)bn::fuzz::Touch(name);
    for (std::size_t i = 0; i < attributes.Count(); ++i) {
      const std::string_view attribute = attributes.Name(i);
      (void)bn::fuzz::Touch(attribute);
      (void)bn::fuzz::Touch(attributes.Value(i));
      // Find() must return the value of the first attribute of that name.
      std::size_t first = 0;
      while (attributes.Name(first) != attribute) {
        ++first;
      }
      std::string_view found;
      BN_FUZZ_CHECK(attributes.Find(attribute, found) && found.data() == attributes.Value(first).data(),
                    "an attribute was not found by its name");
    }
    BN_FUZZ_CHECK(attributes.Name(attributes.Count()).empty() && attributes.Value(attributes.Count()).empty(),
                  "there was an attribute past the last");
    ++begun;
    ++tags;
    events += "(" + std::string(name);
    Told();
    AskForPause(name);
  }

  void OnEndElement(std::string_view name) noexcept override {
    BN_FUZZ_CHECK(!name.empty(), "an element with no name ended");
    (void)bn::fuzz::Touch(name);
    ++tags;
    events += ")" + std::string(name);
    if (paused_ && name == startedLast_) {
      paused_ = false;  // The end of an empty element may follow the pause.
    }
    Told();
    AskForPause({});
  }

  void OnText(std::string_view text) noexcept override {
    BN_FUZZ_CHECK(!text.empty(), "a piece of text with nothing in it was told of");
    BN_FUZZ_CHECK(bn::fuzz::IsWholeCharacters(text), "a piece of text was cut inside a character");
    textBytes += text.size();
    events += "-" + std::string(text);
    Told();
  }

  void OnEntity(std::string_view name) noexcept override {
    (void)bn::fuzz::Touch(name);
    events += "&" + std::string(name);
    Told();
  }

  std::uint32_t told = 0;              // The number of calls.
  std::size_t begun = 0;               // The number of elements that began.
  std::size_t tags = 0;                // The number of start and end tags.
  std::size_t textBytes = 0;           // The length of all text, in bytes.
  bool stoppedParser = false;          // Whether the handler has stopped the parser.
  std::string events;                  // A record of the calls.
  std::vector<std::uint32_t> offsets;  // The parser's ByteOffset() at each call.

 private:
  void AskForPause(std::string_view started) noexcept {
    startedLast_ = started;
    if (pauseEvery_ != 0 && tags % pauseEvery_ == 0 && !stoppedParser) {
      parser_.PauseAfterTag();
      paused_ = true;
    }
  }

  void Told() noexcept {
    BN_FUZZ_CHECK(!stoppedParser, "a handler was told of something after one had stopped the parser");
    BN_FUZZ_CHECK(!paused_, "a step went on after its handler had asked for a pause");
    offsets.push_back(parser_.ByteOffset());
    ++told;
    if (meddles_ && told == 2) {
      // Calls Begin() and Step() from inside the handler. Neither may do
      // anything.
      bn::core::MemoryByteSource other(BytesOf("<other/>"));
      BN_FUZZ_CHECK(parser_.Begin(other, *this) == XmlStatus::kInUse && !parser_.Step() &&
                        parser_.Status() == XmlStatus::kOk && other.Remaining() == 8,
                    "a parser could be used from inside one of its own handlers");
    }
    if (told == stopAt_) {
      parser_.Stop();
      stoppedParser = true;
    }
  }

  XmlParser& parser_;
  std::uint32_t stopAt_;
  bool meddles_;
  std::size_t pauseEvery_;
  bool paused_ = false;      // Whether the handler has requested a pause in this step.
  std::string startedLast_;  // The element that began at the last tag; empty after an end tag.
};

// Records a document's calls, with the attributes.
class Recorder final : public bn::epub::XmlHandler {
 public:
  void OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept override {
    events += "(" + std::string(name);
    for (std::size_t i = 0; i < attributes.Count(); ++i) {
      events += " " + std::string(attributes.Name(i)) + "=" + std::string(attributes.Value(i));
    }
  }
  void OnEndElement(std::string_view name) noexcept override { events += ")" + std::string(name); }
  void OnText(std::string_view text) noexcept override { events += "-" + std::string(text); }
  void OnEntity(std::string_view name) noexcept override { events += "&" + std::string(name); }

  std::string events;
};

void CheckMemory(const XmlParser& parser) {
  BN_FUZZ_CHECK(parser.Memory().IsConsistent(), "the parser's memory is not in order");
  BN_FUZZ_CHECK(parser.Memory().MisuseCount() == 0, "the parser gave back memory it had not been given");
  BN_FUZZ_CHECK(parser.Memory().Used() <= parser.Memory().Capacity() &&
                    parser.Memory().HighWaterSinceReset() <= parser.Memory().Capacity(),
                "the parser has more memory in use than it was given");
}

// Compares the two ways in which the chapter importer reads repaired XHTML:
// Step(), and CaptureBatch(). A job calls CaptureBatch() on another task, where
// it must never call the handler, even for malformed or oversized input.
void CheckCapture(XmlParser& parser, std::span<const std::uint8_t> document, std::span<std::uint8_t> batch) {
  bn::core::MemoryByteSource serial(document);
  Recorder expected;
  if (parser.Begin(serial, expected, 16, bn::epub::XmlRepairs::kHtml, batch) != XmlStatus::kOk) {
    return;
  }
  while (parser.Step()) {
  }
  const auto status = parser.Status();
  const auto offset = parser.ByteOffset();
  bn::core::MemoryByteSource source(document);
  Recorder direct;
  Recorder actual;
  BN_FUZZ_CHECK(parser.Begin(source, direct, 16, bn::epub::XmlRepairs::kHtml, batch) == XmlStatus::kOk,
                "the same document could not start twice");
  for (;;) {
    bn::epub::XmlBatch events;
    const auto result = parser.CaptureBatch(batch, events);
    BN_FUZZ_CHECK(direct.events.empty(), "a worker called the chapter handler");
    CheckMemory(parser);
    if (result == XmlParser::Capture::kReplay) {
      BN_FUZZ_CHECK(expected.events.starts_with(actual.events), "capture changed the chapter before replay");
      return;
    }
    while (!events.Empty()) {
      const auto event = events.Take();
      actual.DispatchEvent(event.kind, event.text, XmlAttributes(event));
    }
    if (result == XmlParser::Capture::kEnd) {
      break;
    }
  }
  BN_FUZZ_CHECK(actual.events == expected.events && parser.Status() == status && parser.ByteOffset() == offset,
                "capturing events changed the chapter or its end");
}

// How one parse of the document ended.
struct Reading {
  XmlStatus status = XmlStatus::kNotStarted;
  bool finished = false;
  int errorCode = 0;
  std::uint32_t line = 0;
  std::uint32_t byteOffset = 0;
  std::string events;
  std::vector<std::uint32_t> offsets;
  bool stoppedByHandler = false;
  bool stoppedBetweenSteps = false;
};

// Parses the document, and checks the parser after each step and at the end.
// The source returns `piece` bytes from a call, and a step reports at most
// `tagsPerStep` tags. `behaviour` is the value of bits 5 to 7 of byte 0. If
// `batch` is not empty, the parser uses it for batches. The handler requests a
// pause after every `pauseEvery` tags; 0 for never.
Reading Read(XmlParser& parser, std::span<const std::uint8_t> document, std::size_t piece, unsigned behaviour,
             std::size_t tagsPerStep, std::span<std::uint8_t> batch = {}, std::size_t pauseEvery = 0) {
  bn::fuzz::PiecewiseSource source(document, piece);
  Listener listener(parser, behaviour < kStopAt.size() ? kStopAt[behaviour] : 0, behaviour == kMeddles, pauseEvery);

  Reading reading;
  bool more = parser.Begin(source, listener, tagsPerStep, bn::epub::XmlRepairs::kNone, batch) == XmlStatus::kOk;
  std::size_t steps = 0;
  bool stoppedForTags = false;  // Whether the previous step reached the tag limit.
  while (more) {
    const std::size_t takenBefore = source.Taken();
    const std::size_t callsBefore = source.Calls();
    const std::size_t begunBefore = listener.begun;
    const std::size_t tagsBefore = listener.tags;
    listener.BeginStep();
    more = parser.Step(!batch.empty());
    ++steps;
    BN_FUZZ_CHECK(source.Calls() - callsBefore <= 1 && source.Taken() - takenBefore <= XmlParser::kChunkBytes,
                  "a step took more from its source than one piece");
    BN_FUZZ_CHECK(listener.begun - begunBefore <= (XmlParser::kChunkBytes / 3) + 1,
                  "a step began more elements than its piece and the one thing it finished can hold");
    if (tagsPerStep != XmlParser::kAllTags) {
      BN_FUZZ_CHECK(listener.tags - tagsBefore <= tagsPerStep + 1, "a step reported more tags than its limit allows");
      BN_FUZZ_CHECK(!stoppedForTags || source.Calls() == callsBefore,
                    "a step that resumed a paused piece read from the source");
      stoppedForTags = listener.tags - tagsBefore >= tagsPerStep;
    }
    CheckMemory(parser);
    BN_FUZZ_CHECK(parser.ByteOffset() <= source.Taken(), "the parser says it has got past what it has read");
    BN_FUZZ_CHECK(listener.textBytes <= 2 * source.Taken(), "more text came out than twice what went in");
    if (more && behaviour == kStoppedBetweenSteps && steps == 2) {
      parser.Stop();
      reading.stoppedBetweenSteps = true;
      BN_FUZZ_CHECK(parser.Status() == XmlStatus::kStopped, "a parser stopped between steps does not say so");
    }
  }

  const XmlStatus status = parser.Status();
  BN_FUZZ_CHECK(status == XmlStatus::kOk || status == XmlStatus::kNotWellFormed ||
                    status == XmlStatus::kUnsupportedEncoding || status == XmlStatus::kNoMemory ||
                    status == XmlStatus::kStopped,
                "parsing ended with a status it cannot end with here");
  BN_FUZZ_CHECK(parser.Finished() == (status == XmlStatus::kOk),
                "a document is called read to its end that was not, or the other way about");
  BN_FUZZ_CHECK(!parser.Step() && parser.Status() == status, "a parser that had ended went on");
  if (listener.stoppedParser || reading.stoppedBetweenSteps) {
    BN_FUZZ_CHECK(status == XmlStatus::kStopped, "a parser that was stopped does not say so");
  } else {
    BN_FUZZ_CHECK(status != XmlStatus::kStopped, "a parser says it was stopped that nobody stopped");
  }
  if (status == XmlStatus::kNoMemory) {
    BN_FUZZ_CHECK(parser.Memory().FailureCount() > 0,
                  "the parser says it ran out of memory, and its memory refused nothing");
  }
  BN_FUZZ_CHECK(
      (parser.ErrorCode() != 0) == (status == XmlStatus::kNotWellFormed || status == XmlStatus::kUnsupportedEncoding),
      "the parser gives a number for a mistake when there was none, or none when there was one");
  BN_FUZZ_CHECK(parser.Line() >= 1, "the parser is at a line before the first");

  reading.status = status;
  reading.finished = parser.Finished();
  reading.errorCode = parser.ErrorCode();
  reading.line = parser.Line();
  reading.byteOffset = parser.ByteOffset();
  reading.events = std::move(listener.events);
  reading.offsets = std::move(listener.offsets);
  reading.stoppedByHandler = listener.stoppedParser;
  return reading;
}

// Passes `document` to the limiter in pieces of `piece` bytes. Returns the
// bytes that the limiter kept, and how many tokens it shortened.
std::pair<std::vector<std::uint8_t>, std::uint32_t> Shortened(std::span<const std::uint8_t> document, std::size_t most,
                                                              std::size_t piece) {
  bn::epub::XmlTokenLimiter limiter;
  limiter.Begin(most);
  std::vector<std::uint8_t> kept;
  for (std::size_t at = 0; at < document.size(); at += piece) {
    const std::span<const std::uint8_t> next = document.subspan(at, std::min(piece, document.size() - at));
    std::vector<std::uint8_t> bytes(next.begin(), next.end());
    const std::size_t count = limiter.Shorten(bytes);
    BN_FUZZ_CHECK(count <= bytes.size(), "the limiter kept more bytes of a piece than the piece has");
    kept.insert(kept.end(), bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(count));
  }
  return {std::move(kept), limiter.Shortened()};
}

// Collects a document's tags, attributes, and entities, and all of its text.
class Shape final : public bn::epub::XmlHandler {
 public:
  struct Tag {
    std::string name;  // After '(' for a start tag, ')' for an end tag, or '&' for an entity.
    std::vector<std::pair<std::string, std::string>> attributes;
  };

  void OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept override {
    Tag tag{.name = "(" + std::string(name), .attributes = {}};
    for (std::size_t i = 0; i < attributes.Count(); ++i) {
      tag.attributes.emplace_back(attributes.Name(i), attributes.Value(i));
    }
    tags.push_back(std::move(tag));
  }
  void OnEndElement(std::string_view name) noexcept override {
    tags.push_back({.name = ")" + std::string(name), .attributes = {}});
  }
  void OnText(std::string_view piece) noexcept override { text += piece; }
  void OnEntity(std::string_view name) noexcept override {
    tags.push_back({.name = "&" + std::string(name), .attributes = {}});
  }

  std::vector<Tag> tags;
  std::string text;
};

// Checks the limiter with the limit `most`, as the top of this file describes.
void CheckLimiter(std::span<const std::uint8_t> document, std::size_t piece, std::size_t most) {
  const auto [kept, shortened] = Shortened(document, most, std::max<std::size_t>(document.size(), 1));
  const auto [inPieces, shortenedInPieces] = Shortened(document, most, piece);
  BN_FUZZ_CHECK(inPieces == kept && shortenedInPieces == shortened,
                "the limiter kept other bytes of a document that arrived in pieces");
  if (shortened == 0) {
    BN_FUZZ_CHECK(std::ranges::equal(kept, document), "the limiter changed a document it shortened no token of");
    return;
  }

  static std::vector<std::uint8_t> memory(kAmpleBytes);
  static XmlParser parser(memory);
  bn::core::MemoryByteSource wholeSource(document);
  Shape whole;
  if (parser.Parse(wholeSource, whole) != XmlStatus::kOk) {
    return;
  }
  BN_FUZZ_CHECK(parser.TokensShortened() == 0, "a parser with ample memory shortened a token");
  static constexpr std::string_view kDeclaresAttributes = "<!ATTLIST";
  if (!std::ranges::search(document, BytesOf(kDeclaresAttributes)).empty()) {
    return;
  }
  bn::core::MemoryByteSource keptSource(kept);
  Shape shorter;
  BN_FUZZ_CHECK(parser.Parse(keptSource, shorter) == XmlStatus::kOk,
                "what the limiter kept of a well-formed document is not well-formed");
  BN_FUZZ_CHECK(shorter.text == whole.text, "the limiter changed a document's text");
  BN_FUZZ_CHECK(shorter.tags.size() == whole.tags.size(), "the limiter changed how many tags a document has");
  for (std::size_t i = 0; i < whole.tags.size(); ++i) {
    const Shape::Tag& before = whole.tags[i];
    const Shape::Tag& after = shorter.tags[i];
    BN_FUZZ_CHECK(after.name == before.name, "the limiter changed a tag's name or kind");
    BN_FUZZ_CHECK(after.attributes.size() <= before.attributes.size(), "the limiter gave a tag more attributes");
    for (std::size_t a = 0; a < after.attributes.size(); ++a) {
      BN_FUZZ_CHECK(after.attributes[a].first == before.attributes[a].first &&
                        before.attributes[a].second.starts_with(after.attributes[a].second),
                    "an attribute that the limiter kept is not the start of the one in the document");
    }
  }
}

// Checks that two parses of a document, with different steps, reported the same
// calls and ended the same way.
void CompareReadings(const Reading& one, const Reading& other) {
  if (one.stoppedBetweenSteps || other.stoppedBetweenSteps) {
    // The target stopped the two parses at different points of the document, so
    // it compares nothing.
  } else if (one.status != XmlStatus::kNoMemory && other.status != XmlStatus::kNoMemory) {
    BN_FUZZ_CHECK(other.status == one.status && other.finished == one.finished && other.errorCode == one.errorCode &&
                      other.events == one.events,
                  "the length of a step changed the calls the handler received, or how parsing ended");
    // In a batch, expat is already past the event at which the handler stops
    // the parser, so the two parses end at different points.
    BN_FUZZ_CHECK(one.stoppedByHandler || (other.line == one.line && other.byteOffset == one.byteOffset),
                  "the length of a step changed where parsing ended");
  } else {
    // Expat allocates at each pause, so the two parses can run out of memory at
    // different points, or only one of them can. Up to that point, the handler
    // must receive the same calls.
    const bool oneIsShorter = one.events.size() <= other.events.size();
    const std::string& shorter = oneIsShorter ? one.events : other.events;
    const std::string& longer = oneIsShorter ? other.events : one.events;
    BN_FUZZ_CHECK(longer.starts_with(shorter),
                  "the length of a step changed the calls the handler received before the parser ran out of memory");
  }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const unsigned choices = input.Byte();
  const unsigned behaviour = (choices >> 5U) & 7U;
  const std::span<const std::uint8_t> document = input.Rest();

  // Fills the parser's memory with a pattern, so that the parser cannot rely on
  // zeros.
  static std::vector<std::uint8_t> memory(kMemoryBytes[0]);
  std::ranges::fill(memory, std::uint8_t{0xEE});
  const unsigned memoryChoice = choices & 3U;
  const std::span<std::uint8_t> given = std::span<std::uint8_t>(memory).first(kMemoryBytes[memoryChoice]);
  XmlParser parser(given);
  const std::size_t piece = kSourcePieces[(choices >> 2U) & 7U];

  for (const std::size_t most : kTokenLimits) {
    CheckLimiter(document, piece, most);
  }

  const Reading whole = Read(parser, document, piece, behaviour, XmlParser::kAllTags);
  const std::size_t limit = kTagLimits[document.size() % kTagLimits.size()];
  const Reading limited = Read(parser, document, piece, behaviour, limit);
  CompareReadings(whole, limited);
  static std::vector<std::uint8_t> batch(kBatchBytes[0]);
  std::size_t choice = document.size();
  const std::size_t batchBytes = kBatchBytes[choice % kBatchBytes.size()];
  choice /= kBatchBytes.size();
  const std::size_t batchLimit = kBatchTagLimits[choice % kBatchTagLimits.size()];
  choice /= kBatchTagLimits.size();
  const Reading batched =
      Read(parser, document, piece, behaviour, batchLimit, std::span<std::uint8_t>(batch).first(batchBytes),
           kPauseEvery[choice % kPauseEvery.size()]);
  CompareReadings(limited, batched);
  const std::size_t both = std::min(limited.offsets.size(), batched.offsets.size());
  BN_FUZZ_CHECK(std::equal(batched.offsets.begin(), batched.offsets.begin() + static_cast<std::ptrdiff_t>(both),
                           limited.offsets.begin()),
                "a call from a batch came with the parser somewhere else");

  CheckCapture(parser, document, batch);

  // After any document, the parser must read the next one correctly, if it has
  // enough memory.
  bn::core::MemoryByteSource good(BytesOf(R"(<?xml version="1.0"?><a b="c">d<e f="g"/>&amp;</a>)"));
  Recorder recorder;
  const XmlStatus again = parser.Parse(good, recorder);
  CheckMemory(parser);
  if (again == XmlStatus::kNoMemory) {
    BN_FUZZ_CHECK(memoryChoice >= kAmpleMemories, "a small good document did not fit in 16 KB");
  } else {
    BN_FUZZ_CHECK(again == XmlStatus::kOk && parser.Finished() && recorder.events == "(a b=c-d(e f=g)e-&)a",
                  "a parser did not read a good document rightly after another");
  }
  return 0;
}
