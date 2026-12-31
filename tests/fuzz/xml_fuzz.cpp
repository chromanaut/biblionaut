// The fuzz target for the XML parser (epub/xml.h), and with it for the heap
// inside a block that the parser allocates its memory from
// (core/region_heap.h), used as expat uses it.
//
// The input:
//
//   byte 0   bits 0 and 1: how much memory the parser has
//            bits 2 to 4:  how many bytes the source returns from a call
//            bits 5 to 7:  what the handler does besides listening:
//                          nothing; stops the parser at the first, second,
//                          third, tenth or hundredth call it receives;
//                          tries to use the parser from inside itself; or
//                          nothing, while the target stops the parser
//                          between two steps
//   the rest a document, or bytes that look like one
//
// What must hold, whatever the bytes are:
//
//   - parsing ends, with a status that parsing can return;
//   - a step calls its source once, and requests no more than kChunkBytes;
//   - the parser's heap is consistent after every step, and the parser never
//     frees memory that the heap did not allocate to it;
//   - the parser reports running out of memory only when its heap failed
//     an allocation;
//   - every name, value and piece of text that the parser reports can be
//     read in full, and text arrives in whole characters;
//   - Find() finds an attribute by its name, with the value it has;
//   - the parser reports no more text than twice the bytes it has read (the
//     most that a change of encoding can produce from them), so nothing
//     expands;
//   - a step begins no more elements than its piece and the one item it
//     finishes can hold (kChunkBytes / 3 + 1), so the parser keeps nothing
//     it read at an earlier step to report at a later one;
//   - when the target parses the document again with a tag limit (1, 2, 3
//     or 16, chosen by the document's length), no step reports more than
//     the limit plus one, and a step that resumes a paused piece reads
//     nothing from the source;
//   - the parse with the limit reports the same calls and ends the same way
//     as the parse without it, unless the parser was stopped between steps
//     or either parse ran out of memory; in those two cases the calls of
//     one parse are the start of the calls of the other;
//   - the same holds for a third parse, in batches and with a limit or none,
//     whose handler asks for a pause after every tag, every third, or none.
//     Each call comes with the parser at the same byte offset as in the second
//     parse. After a tag where the handler asks, the step reports nothing
//     more, except the end of an empty element whose tag no batch holds;
//   - the byte offset that the parser reports is not past what it has read;
//   - after a handler stops the parser, the handler receives nothing more.
//     A handler that tries to begin or step the parser from inside a call
//     is rejected and changes nothing;
//   - afterwards, the same parser reads a small well-formed document correctly.
//
// The target also gives the document to the limiter that the parser shortens
// long tokens with (epub/xml_token_limit.h), by itself and with each of four
// limits far below any parser's (64, 100, 300 and 928 bytes), so that
// documents of a few hundred bytes reach every cut:
//
//   - the limiter keeps the same bytes whether it receives the document
//     whole or in the source's pieces, and never more bytes than a piece
//     has;
//   - a document that it shortens no token of passes unchanged;
//   - where the document is well-formed, what the limiter keeps of it is
//     well-formed too, with the same tags, entities and text, and each
//     element has the first of its attributes, each with the start of its
//     value. The target does not check this for a document that declares
//     attributes (ATTLIST), whose defaults take the place of attributes that
//     the limiter dropped.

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

// The first two are enough for any small document. The others are too
// small to begin with, or run out early: they test how the parser handles
// a failed allocation.
constexpr std::array<std::size_t, 4> kMemoryBytes = {32768, 16384, 8192, 2048};
constexpr unsigned kAmpleMemories = 2;
constexpr std::array<std::size_t, 8> kSourcePieces = {1024, 1, 2, 7, 100, 513, 1000, 1023};

// What the handler does besides listening (bits 5 to 7 of byte 0).
constexpr unsigned kMeddles = 6;
constexpr unsigned kStoppedBetweenSteps = 7;
// For the values below those two: the number of the call at which the
// handler stops the parser; 0 for never.
constexpr std::array<std::uint32_t, 6> kStopAt = {0, 1, 2, 3, 10, 100};
// The tag limits for the second parse.
constexpr std::array<std::size_t, 4> kTagLimits = {1, 2, 3, 16};
// The third parse: how much memory it has for batches, its limit, and after how
// many tags the handler asks for a pause; 0 for never. The document's length
// chooses one of each, and every combination has its lengths.
constexpr std::array<std::size_t, 2> kBatchBytes = {4096, XmlParser::kLeastBatchBytes};
constexpr std::array<std::size_t, 2> kBatchTagLimits = {16, XmlParser::kAllTags};
constexpr std::array<std::size_t, 3> kPauseEvery = {0, 1, 3};
// The lengths that the limiter by itself shortens tokens to.
constexpr std::array<std::size_t, 4> kTokenLimits = {64, 100, 300, 928};
// Memory with which the parser shortens no token of an input: more than
// three times the longest input.
constexpr std::size_t kAmpleBytes = 1048576;

std::span<const std::uint8_t> BytesOf(std::string_view text) {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): characters, as the bytes they are.
  return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

// Receives a document's calls, checks them, and misbehaves as byte 0 chooses.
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
      // Find() finds it by its name, with the value of the first attribute
      // of that name.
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
      paused_ = false;  // The end of the empty element where it asked.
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

  std::uint32_t told = 0;              // How many calls it has received.
  std::size_t begun = 0;               // How many elements began.
  std::size_t tags = 0;                // How many tags, starts and ends.
  std::size_t textBytes = 0;           // How many bytes of text.
  bool stoppedParser = false;          // Whether it has stopped the parser.
  std::string events;                  // A record of the calls it received,
  std::vector<std::uint32_t> offsets;  // and where the parser was at each.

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
      // Tries to start the parser on another document, and to step it,
      // from inside. Neither may do anything.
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
  bool paused_ = false;      // It has asked for a pause in this step.
  std::string startedLast_;  // The element that began at the last tag, if one did.
};

// Records a small document's calls, to check that a parser still reads it
// correctly.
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

// Compare the two ways the chapter importer reads repaired XHTML. A
// worker cannot call the handler, even on malformed or oversized input.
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

// Parses the document with `parser`, the source returning `piece` bytes a
// call, the handler acting as `behaviour` specifies, and each step limited to
// `tagsPerStep` tags; in batches, if `batch` has room for them, with a pause
// asked for after every `pauseEvery` tags. Checks what must hold after each step
// and at the end.
Reading Read(XmlParser& parser, std::span<const std::uint8_t> document, std::size_t piece, unsigned behaviour,
             std::size_t tagsPerStep, std::span<std::uint8_t> batch = {}, std::size_t pauseEvery = 0) {
  bn::fuzz::PiecewiseSource source(document, piece);
  Listener listener(parser, behaviour < kStopAt.size() ? kStopAt[behaviour] : 0, behaviour == kMeddles, pauseEvery);

  Reading reading;
  bool more = parser.Begin(source, listener, tagsPerStep, bn::epub::XmlRepairs::kNone, batch) == XmlStatus::kOk;
  std::size_t steps = 0;
  bool stoppedForTags = false;  // The previous step reached the tag limit.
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

// What the limiter keeps of `document`, given `piece` bytes at a time, and
// how many tokens it shortened.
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

// The tags and entities that a document holds, each start tag with its
// attributes, and all of its text.
class Shape final : public bn::epub::XmlHandler {
 public:
  struct Tag {
    std::string name;  // With '(' for a start, ')' for an end and '&' for an entity in front.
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

// Checks the limiter by itself on `document` with the limit `most`, as the
// top of this file says.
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

// Checks that a document was read the same way twice, with different steps.
void CompareReadings(const Reading& one, const Reading& other) {
  if (one.stoppedBetweenSteps || other.stoppedBetweenSteps) {
    // The two parses were stopped after different amounts of the document.
  } else if (one.status != XmlStatus::kNoMemory && other.status != XmlStatus::kNoMemory) {
    BN_FUZZ_CHECK(other.status == one.status && other.finished == one.finished && other.errorCode == one.errorCode &&
                      other.events == one.events,
                  "the length of a step changed the calls the handler received, or how parsing ended");
    // A handler that stops the parser in a batch does so once expat is past
    // the place.
    BN_FUZZ_CHECK(one.stoppedByHandler || (other.line == one.line && other.byteOffset == one.byteOffset),
                  "the length of a step changed where parsing ended");
  } else {
    // Expat allocates at each pause, so near the end of its memory the two
    // parses can run out at different places, or only one of them can. Up
    // to there, the handler receives the same calls.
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

  // The parser's memory starts each time as it is on no device: full of
  // something else.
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

  // Whatever that document did to the parser, the parser reads the next
  // one correctly, if it has the memory to read anything.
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
