// The fuzz target for the JPEG reader as it reads a file at any place
// (draw/jpeg.h), which is how it reads every scan of a progressive picture.
//
// The input:
//
//   byte 0   bits 0 and 1: the reduction to request: 1, 2, 4 or 8
//            bit 2: the target reads a progressive picture by its first
//              scan alone
//            bit 3: the room for rows is a byte less than RowBytesFor()
//              returns
//            bits 4 to 6: the room for scans: ample for 0, a byte less
//              than ScanBytesFor() returns for 1, and for 2 to 7 that
//              much and 0, 1,500, 3,000, 4,500, 6,000 or 7,500 bytes more
//   the rest a JPEG file, or bytes that look like one
//
// The target reads the file from a store with the choices of the first
// byte, and with ample room. What must hold, whatever the bytes are:
//
//   - no step reads more from the file than MostFilePerStep(), or produces
//     more than one row, or decodes more than kScanBlocksPerStep blocks of
//     the scans of a progressive picture: between one group of rows and the
//     next, there are at least as many steps as the blocks of the scans that
//     the reader decodes for those rows need;
//   - rows arrive in order, each as wide as the picture at the size it is
//     decoded to, no more of them than it is high, and a picture is
//     complete only with all of them;
//   - once it has stopped, it stays stopped;
//   - the JPEG reader reports no room only where the rows have less than
//     RowBytesFor(), where the scans have less than ScanBytesFor(), or where
//     it left a scan out;
//   - the JPEG reader decodes at most kMostScans scans, and with ample room
//     leaves out only the scans past that many;
//   - a picture that is not progressive, and a progressive one read by its
//     first scan, are read from a file as they are from a source: the same
//     end and the same rows;
//   - a progressive picture read whole has no room with a byte less for
//     its scans than ScanBytesFor(). With any room from there up, it is read
//     whole, by a scan at least, unless the JPEG reader has to leave out the
//     scan of Y's averages, and then it has no room; with the scans that it
//     decodes with ample room, it has the same rows;
//   - a progressive picture read whole at a reduction, by every scan that
//     holds Y, is read whole at an eighth, where the JPEG reader decodes
//     fewer of its scans, and ends the same way at another reduction that is
//     not an eighth;
//   - the rows of a progressive picture read whole are those of a baseline
//     picture with the same coefficients. The target decodes the picture a
//     second way: every scan over the whole picture, one after another, as
//     T.81's Annex G describes them, into Y's coefficients. It writes them
//     as a baseline picture of gray, and has the JPEG reader read that.
//     The second way gives up on a file that is unusual in any way, among
//     them one whose scans do not give each coefficient its first bits once
//     and then its lower bits one at a time in order, as T.81 requires. The
//     target then does not compare.
//
// The target stops a reading after kMostSteps steps, and does not decode
// a picture of more than kMostBlocks blocks a second way.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "draw/jpeg.h"
#include "draw/row_sink.h"
#include "fuzz_support.h"

namespace {

using bn::draw::JpegHeader;
using bn::draw::JpegReader;
using bn::draw::JpegReduction;
using bn::draw::JpegScans;
using bn::draw::JpegStatus;

using Bytes = std::vector<std::uint8_t>;

// The target stops a reading after this many steps: a few KB of coded data
// can stand for megabytes of rows.
constexpr std::size_t kMostSteps = 4096;
// The most room for rows that the target provides.
constexpr std::uint64_t kMostRoom = 4194304;
// The most blocks of a picture that the target decodes a second way.
constexpr std::size_t kMostBlocks = 4096;
constexpr std::size_t kAmpleScanBytes = 131072;
constexpr std::array<JpegReduction, 4> kReductions = {JpegReduction::kNone, JpegReduction::kHalf,
                                                      JpegReduction::kQuarter, JpegReduction::kEighth};

class Rows final : public bn::draw::RowSink {
 public:
  explicit Rows(const JpegReader& reader) : reader_(reader) {}

  void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override {
    BN_FUZZ_CHECK(reader_.HeaderKnown(), "a row was given before the header was known");
    BN_FUZZ_CHECK(y == count, "a row was given out of its order");
    BN_FUZZ_CHECK(y < reader_.Height(), "more rows were given than the picture has");
    BN_FUZZ_CHECK(gray.size() == reader_.Width(), "a row was given that is not as wide as the picture is read");
    pixels.insert(pixels.end(), gray.begin(), gray.end());
    ++count;
  }

  std::uint32_t count = 0;
  Bytes pixels;

 private:
  const JpegReader& reader_;
};

// Counts the steps in which the JPEG reader decodes a group of rows of a
// progressive picture that it reads by every scan, and checks that they are
// enough for the blocks of the scans that it decodes in them.
class DecodingSteps {
 public:
  explicit DecodingSteps(const JpegReader& reader) : reader_(reader) {}

  // After a step that produced this many rows, one or none.
  void Add(std::uint32_t rows) {
    if (rows != 0) {
      rows_ += rows;
      return;
    }
    EndGroup();
    ++steps_;
  }
  // The reader finishes a group of rows before it begins the next.
  void EndGroup() {
    if (rows_ == 0) {
      return;
    }
    const JpegHeader& header = reader_.Header();
    if (header.progressive && reader_.Scans() == JpegScans::kAll) {
      const std::size_t rowsOfABlock = 8 / std::size_t{std::to_underlying(reader_.Reduction())};
      const std::size_t down = (rows_ + rowsOfABlock - 1) / rowsOfABlock;
      const std::size_t across = (header.width + std::size_t{7}) / 8;
      BN_FUZZ_CHECK(steps_ * JpegReader::kScanBlocksPerStep >= across * down * reader_.ScansRecorded(),
                    "a step decoded more blocks of its scans than a step may");
    }
    rows_ = 0;
    steps_ = 0;
  }

 private:
  const JpegReader& reader_;
  std::size_t steps_ = 0;  // The steps without a row since the last group,
  std::size_t rows_ = 0;   // and the rows that followed them.
};

struct Reading {
  JpegStatus status = JpegStatus::kOk;
  bool headerKnown = false;
  JpegHeader header;
  std::uint32_t rows = 0;
  Bytes gray;
  std::uint32_t decoded = 0;
  std::uint32_t leftOut = 0;
  bool leftOff = false;
};

// How a reading is done: from a store, or from a source if `fromSource`.
struct How {
  JpegReduction reduction = JpegReduction::kNone;
  JpegScans scans = JpegScans::kAll;
  std::uint64_t rowBytes = 0;
  std::size_t scanBytes = kAmpleScanBytes;
  bool fromSource = false;
};

Reading Read(std::span<const std::uint8_t> file, const How& how) {
  Bytes rows(static_cast<std::size_t>(how.rowBytes), 0xA5);
  Bytes scanMemory(how.scanBytes, 0x5A);
  JpegReader reader(rows, scanMemory);
  bn::fuzz::CountedStore store(file);
  bn::fuzz::PiecewiseSource source(file, 4096);
  Rows sink(reader);
  if (how.fromSource) {
    reader.Begin(source, &sink, how.reduction);
  } else {
    reader.Begin(store, &sink, how.reduction, how.scans);
  }
  Reading reading;
  DecodingSteps decoding(reader);
  for (std::size_t steps = 0;; ++steps) {
    const std::size_t before = store.Taken();
    const std::uint32_t given = sink.count;
    const bool more = reader.Step();
    BN_FUZZ_CHECK(store.Taken() - before <= JpegReader::MostFilePerStep(),
                  "a step read more from its file than a step may");
    BN_FUZZ_CHECK(sink.count - given <= 1, "a step gave more than one row");
    decoding.Add(sink.count - given);
    if (!more) {
      decoding.EndGroup();
      break;
    }
    if (steps == kMostSteps) {
      reading.leftOff = true;
      break;
    }
  }
  reading.status = reader.Status();
  reading.headerKnown = reader.HeaderKnown();
  reading.header = reader.Header();
  reading.rows = reader.RowsGiven();
  reading.gray = std::move(sink.pixels);
  reading.decoded = reader.ScansRecorded();
  reading.leftOut = reader.ScansLeftOut();
  BN_FUZZ_CHECK(reading.rows == sink.count, "the count of rows given is not the rows given");
  BN_FUZZ_CHECK(reading.decoded <= JpegReader::kMostScans, "more scans were decoded than the reader's limit");
  if (reading.leftOff) {
    return reading;
  }
  BN_FUZZ_CHECK(!reader.Step() && reader.Status() == reading.status, "a reading that had stopped went on");
  if (reading.headerKnown && reading.status != JpegStatus::kUnsupported) {
    const JpegScans scans = how.fromSource ? JpegScans::kFirst : how.scans;
    const JpegReduction taken = JpegReader::ReductionTaken(reading.header, how.reduction, scans);
    const auto by = std::uint32_t{std::to_underlying(taken)};
    BN_FUZZ_CHECK(reader.Reduction() == taken, "a picture was read at a reduction other than the one it should be");
    BN_FUZZ_CHECK(reader.Width() == (reading.header.width + by - 1) / by &&
                      reader.Height() == (reading.header.height + by - 1) / by,
                  "a picture's sides as read are not its own divided by the reduction");
    BN_FUZZ_CHECK(reading.status != JpegStatus::kOk || reading.rows == reader.Height(),
                  "a picture was called whole without all its rows");
    const bool everyScan = reading.header.progressive && scans == JpegScans::kAll;
    BN_FUZZ_CHECK(reading.status != JpegStatus::kNoRoom ||
                      JpegReader::RowBytesFor(reading.header, how.reduction, scans) > how.rowBytes ||
                      (everyScan && (JpegReader::ScanBytesFor(reading.header) > how.scanBytes || reading.leftOut > 0)),
                  "no room was said where there was room, and with no scan left out");
    BN_FUZZ_CHECK(everyScan || (reading.decoded == 0 && reading.leftOut == 0),
                  "scans were recorded of a picture that is not read by every scan");
    BN_FUZZ_CHECK(!everyScan || reading.status != JpegStatus::kOk || reading.decoded > 0,
                  "a progressive picture was read whole from no scan");
  } else {
    BN_FUZZ_CHECK(reading.rows == 0 && reading.status != JpegStatus::kOk && reading.status != JpegStatus::kNoRoom,
                  "a picture without a header it reads was read");
  }
  return reading;
}

// ---- The second way ----

// Y's coefficients, in the order they are coded, and its steps.
struct Coefficients {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint32_t across = 0;  // Y's own blocks.
  std::uint32_t down = 0;
  std::uint32_t gridAcross = 0;  // The blocks out to whole units.
  std::vector<std::array<std::int32_t, 64>> blocks;
  std::array<std::uint16_t, 64> steps{};
  std::uint32_t scans = 0;  // How many scans hold Y.

  std::array<std::int32_t, 64>& At(std::uint32_t x, std::uint32_t y) {
    return blocks[(std::size_t{y} * gridAcross) + x];
  }
};

// A table of Huffman codes, decoded a bit at a time (T.81 F.2.2.3).
struct Codes {
  bool defined = false;
  std::array<std::uint8_t, 17> counts{};
  std::array<std::uint8_t, 256> values{};
};

// The bits of one scan's data, between its header and the next marker that
// is not a restart marker.
class ScanBits {
 public:
  ScanBits(std::span<const std::uint8_t> file, std::size_t at) : file_(file), at_(at) {}

  // The next bit, or nothing where the data ends.
  std::optional<unsigned> Bit() {
    if (left_ == 0) {
      if (at_ >= file_.size()) {
        return std::nullopt;
      }
      byte_ = file_[at_++];
      if (byte_ == 0xFF) {
        if (at_ >= file_.size() || file_[at_] != 0x00) {
          return std::nullopt;
        }
        ++at_;
      }
      left_ = 8;
    }
    --left_;
    return (byte_ >> left_) & 1U;
  }
  std::optional<std::uint32_t> Number(unsigned count) {
    std::uint32_t number = 0;
    for (unsigned i = 0; i < count; ++i) {
      const std::optional<unsigned> bit = Bit();
      if (!bit) {
        return std::nullopt;
      }
      number = (number << 1U) | *bit;
    }
    return number;
  }
  // A number of `count` bits as T.81 F.2.2.1 extends it.
  std::optional<std::int32_t> Value(unsigned count) {
    const std::optional<std::uint32_t> number = Number(count);
    if (!number) {
      return std::nullopt;
    }
    const auto value = static_cast<std::int32_t>(*number);
    return count != 0 && *number < (1U << (count - 1U)) ? value - static_cast<std::int32_t>((1U << count) - 1U) : value;
  }
  std::optional<unsigned> Symbol(const Codes& codes) {
    std::uint32_t code = 0;
    std::uint32_t first = 0;
    std::size_t index = 0;
    for (std::size_t length = 1; length <= 16; ++length) {
      const std::optional<unsigned> bit = Bit();
      if (!bit) {
        return std::nullopt;
      }
      code = (code << 1U) | *bit;
      if (code - first < codes.counts[length]) {
        return codes.values[index + (code - first)];
      }
      index += codes.counts[length];
      first = (first + codes.counts[length]) << 1U;
    }
    return std::nullopt;
  }
  // Restart marker `number`, after the bits that pad out the byte and up to
  // 16 fill bytes, the most that the reader takes for fill bytes.
  bool Restart(unsigned number) {
    left_ = 0;
    for (unsigned fill = 0; at_ + 2 < file_.size() && file_[at_] == 0xFF && file_[at_ + 1] == 0xFF; ++fill) {
      if (fill == 16) {
        return false;
      }
      ++at_;
    }
    if (at_ + 2 > file_.size() || file_[at_] != 0xFF || file_[at_ + 1] != 0xD0 + number) {
      return false;
    }
    at_ += 2;
    return true;
  }

 private:
  std::span<const std::uint8_t> file_;
  std::size_t at_;
  unsigned byte_ = 0;
  unsigned left_ = 0;
};

class SecondWay {
 public:
  explicit SecondWay(std::span<const std::uint8_t> file) : file_(file) {}

  // Y's coefficients, or nothing if the file is unusual in any way.
  std::optional<Coefficients> Read() {
    if (file_.size() < 4 || file_[0] != 0xFF || file_[1] != 0xD8) {
      return std::nullopt;
    }
    at_ = 2;
    while (at_ + 4 <= file_.size()) {
      if (file_[at_] != 0xFF) {
        return std::nullopt;
      }
      const std::uint8_t marker = file_[at_ + 1];
      if (marker == 0xFF) {
        ++at_;  // A fill byte.
        continue;
      }
      if (marker == 0xD9) {
        break;
      }
      const std::size_t length = (std::size_t{file_[at_ + 2]} << 8U) | file_[at_ + 3];
      if (length < 2 || at_ + 2 + length > file_.size()) {
        return std::nullopt;
      }
      const std::span<const std::uint8_t> body = file_.subspan(at_ + 4, length - 2);
      at_ += 2 + length;
      bool sound = true;
      if (marker == 0xC2) {
        sound = Frame(body);
      } else if (marker == 0xC4) {
        sound = Tables(body);
      } else if (marker == 0xDB) {
        sound = Steps(body);
      } else if (marker == 0xDD) {
        sound = body.size() == 2;
        restart_ = sound ? (std::uint32_t{body[0]} << 8U) | body[1] : 0;
      } else if (marker == 0xDA) {
        sound = Scan(body);
      } else if (marker < 0xE0) {
        sound = false;  // Another kind of frame, or a marker that needs more care than this takes.
      }
      if (!sound) {
        return std::nullopt;
      }
    }
    // The reader gives no rows without a scan of the first bits of Y's
    // averages.
    if (!framed_ || picture_.scans == 0 || bitsKnown_[0] < 0) {
      return std::nullopt;
    }
    return picture_;
  }

 private:
  struct Component {
    std::uint8_t id = 0;
    std::uint8_t across = 1;
    std::uint8_t down = 1;
    std::uint8_t steps = 0;
  };

  bool Frame(std::span<const std::uint8_t> body) {
    if (framed_ || body.size() < 6 || body[0] != 8) {
      return false;
    }
    picture_.height = (std::uint32_t{body[1]} << 8U) | body[2];
    picture_.width = (std::uint32_t{body[3]} << 8U) | body[4];
    const std::size_t count = body[5];
    if ((count != 1 && count != 3) || body.size() != 6 + (3 * count) || picture_.width == 0 || picture_.height == 0) {
      return false;
    }
    for (std::size_t i = 0; i < count; ++i) {
      Component c;
      c.id = body[6 + (3 * i)];
      c.across = body[7 + (3 * i)] >> 4U;
      c.down = body[7 + (3 * i)] & 15U;
      c.steps = body[8 + (3 * i)];
      if (c.across < 1 || c.across > 4 || c.down < 1 || c.down > 4 || c.steps > 3) {
        return false;
      }
      for (const Component& other : components_) {
        if (other.id == c.id) {
          return false;
        }
      }
      components_.push_back(c);
    }
    if (count == 1) {
      components_[0].across = 1;
      components_[0].down = 1;
    }
    for (const Component& c : components_) {
      if (c.across > components_[0].across || c.down > components_[0].down) {
        return false;
      }
    }
    picture_.across = (picture_.width + 7) / 8;
    picture_.down = (picture_.height + 7) / 8;
    unitsAcross_ = (picture_.width + (8U * components_[0].across) - 1) / (8U * components_[0].across);
    unitsDown_ = (picture_.height + (8U * components_[0].down) - 1) / (8U * components_[0].down);
    picture_.gridAcross = unitsAcross_ * components_[0].across;
    const std::size_t blocks = std::size_t{picture_.gridAcross} * unitsDown_ * components_[0].down;
    if (blocks > kMostBlocks) {
      return false;
    }
    picture_.blocks.assign(blocks, {});
    framed_ = true;
    return true;
  }

  bool Tables(std::span<const std::uint8_t> body) {
    while (!body.empty()) {
      if (body.size() < 17 || (body[0] >> 4U) > 1 || (body[0] & 15U) > 3) {
        return false;
      }
      Codes& codes = codes_[((body[0] >> 4U) * 4U) + (body[0] & 15U)];
      codes = Codes{};
      std::size_t total = 0;
      // The codes of each length follow one another (T.81 C.2), and none is
      // all ones.
      std::uint32_t code = 0;
      for (std::size_t length = 1; length <= 16; ++length) {
        codes.counts[length] = body[length];
        total += body[length];
        code += body[length];
        if (body[length] != 0 && code >= (1U << length)) {
          return false;
        }
        code <<= 1U;
      }
      if (total > 256 || body.size() < 17 + total) {
        return false;
      }
      std::copy_n(body.begin() + 17, total, codes.values.begin());
      codes.defined = true;
      body = body.subspan(17 + total);
    }
    return true;
  }

  bool Steps(std::span<const std::uint8_t> body) {
    while (!body.empty()) {
      const bool wide = (body[0] >> 4U) == 1;
      const std::size_t bytes = wide ? 128 : 64;
      if ((body[0] >> 4U) > 1 || (body[0] & 15U) > 3 || body.size() < 1 + bytes) {
        return false;
      }
      std::array<std::uint16_t, 64>& steps = steps_[body[0] & 15U];
      for (std::size_t k = 0; k < 64; ++k) {
        steps[k] = wide ? static_cast<std::uint16_t>((std::uint32_t{body[1 + (2 * k)]} << 8U) | body[2 + (2 * k)])
                        : body[1 + k];
      }
      stepsDefined_[body[0] & 15U] = true;
      body = body.subspan(1 + bytes);
    }
    return true;
  }

  // Decodes the scan whose header is `body`, if it holds Y, and passes over
  // its data.
  bool Scan(std::span<const std::uint8_t> body) {
    if (!framed_ || body.empty() || body[0] < 1 || body[0] > components_.size() ||
        body.size() != 4 + (2 * std::size_t{body[0]})) {
      return false;
    }
    const std::size_t count = body[0];
    std::vector<std::size_t> chosen;
    std::vector<std::uint8_t> tables;
    for (std::size_t i = 0; i < count; ++i) {
      std::size_t found = components_.size();
      for (std::size_t c = 0; c < components_.size(); ++c) {
        if (components_[c].id == body[1 + (2 * i)]) {
          found = c;
        }
      }
      if (found == components_.size() || std::ranges::find(chosen, found) != chosen.end() ||
          (body[2 + (2 * i)] >> 4U) > 3 || (body[2 + (2 * i)] & 15U) > 3) {
        return false;
      }
      chosen.push_back(found);
      tables.push_back(body[2 + (2 * i)]);
    }
    const unsigned start = body[1 + (2 * count)];
    const unsigned end = body[2 + (2 * count)];
    const unsigned high = body[3 + (2 * count)] >> 4U;
    const unsigned low = body[3 + (2 * count)] & 15U;
    if (start > end || end > 63 || (start == 0 && end != 0) || (start > 0 && count != 1) || high > 13 || low > 13) {
      return false;
    }
    const std::size_t data = at_;
    // To the next marker that is not a restart marker.
    while (at_ < file_.size()) {
      const bool pair = file_[at_] == 0xFF && at_ + 1 < file_.size();
      if (file_[at_] != 0xFF || (pair && file_[at_ + 1] == 0xFF)) {
        ++at_;  // A byte of data, or a fill byte.
      } else if (pair && (file_[at_ + 1] == 0x00 || (file_[at_ + 1] & 0xF8U) == 0xD0)) {
        at_ += 2;
      } else {
        break;
      }
    }
    if (std::ranges::find(chosen, std::size_t{0}) == chosen.end()) {
      return true;
    }
    if (++picture_.scans > JpegReader::kMostScans || !stepsDefined_[components_[0].steps]) {
      return false;
    }
    // Each coefficient gets its first bits once, and then each lower bit in
    // its turn (T.81 G.1.1.1.2).
    for (unsigned k = start; k <= end; ++k) {
      if (high == 0 ? bitsKnown_[k] >= 0 : (static_cast<int>(high) != bitsKnown_[k] || low + 1 != high)) {
        return false;
      }
      bitsKnown_[k] = static_cast<int>(low);
    }
    if (picture_.scans == 1) {
      picture_.steps = steps_[components_[0].steps];
    }
    ScanBits bits(file_, data);
    return start == 0 ? Averages(bits, chosen, tables, high, low) : Others(bits, tables[0], start, end, high, low);
  }

  // At a block or unit where a restart is due: the marker. False if it is
  // not there.
  bool AtRestart(ScanBits& bits, std::uint32_t done, unsigned& next) const {
    if (restart_ == 0 || done == 0 || done % restart_ != 0) {
      return true;
    }
    const bool found = bits.Restart(next);
    next = (next + 1U) & 7U;
    return found;
  }

  bool Averages(ScanBits& bits, const std::vector<std::size_t>& chosen, const std::vector<std::uint8_t>& tables,
                unsigned high, unsigned low) {
    const bool together = chosen.size() > 1;
    for (std::size_t i = 0; i < chosen.size() && high == 0; ++i) {
      if (!codes_[tables[i] >> 4U].defined) {
        return false;
      }
    }
    std::vector<std::int32_t> last(chosen.size(), 0);
    const std::uint32_t across = together ? unitsAcross_ : picture_.across;
    const std::uint32_t down = together ? unitsDown_ : picture_.down;
    unsigned next = 0;
    for (std::uint32_t unit = 0; unit < across * down; ++unit) {
      if (!AtRestart(bits, unit, next)) {
        return false;
      }
      if (restart_ != 0 && unit % restart_ == 0) {
        std::ranges::fill(last, 0);
      }
      for (std::size_t i = 0; i < chosen.size(); ++i) {
        const Component& c = components_[chosen[i]];
        const std::uint32_t wide = together ? c.across : 1;
        const std::uint32_t tall = together ? c.down : 1;
        for (std::uint32_t y = 0; y < tall; ++y) {
          for (std::uint32_t x = 0; x < wide; ++x) {
            std::int32_t* average = chosen[i] == 0
                                        ? picture_.At(((unit % across) * wide) + x, ((unit / across) * tall) + y).data()
                                        : nullptr;
            if (high != 0) {
              const std::optional<unsigned> bit = bits.Bit();
              if (!bit) {
                return false;
              }
              if (average != nullptr && *bit != 0) {
                *average = static_cast<std::int32_t>(static_cast<std::uint32_t>(*average) | (1U << low));
              }
              continue;
            }
            const std::optional<unsigned> size = bits.Symbol(codes_[tables[i] >> 4U]);
            if (!size || *size > 11) {
              return false;
            }
            const std::optional<std::int32_t> difference = bits.Value(*size);
            if (!difference) {
              return false;
            }
            last[i] += *difference;
            if (std::abs(last[i]) > 2047) {
              return false;
            }
            if (average != nullptr) {
              *average = last[i] * static_cast<std::int32_t>(1U << low);
            }
          }
        }
      }
    }
    return true;
  }

  bool Others(ScanBits& bits, std::uint8_t tables, unsigned start, unsigned end, unsigned high, unsigned low) {
    const Codes& codes = codes_[4U + (tables & 15U)];
    if (!codes.defined) {
      return false;
    }
    const auto one = static_cast<std::int32_t>(1U << low);
    std::uint32_t run = 0;  // Blocks that have no further coefficient in the scan, this one included.
    unsigned next = 0;
    for (std::uint32_t at = 0; at < picture_.across * picture_.down; ++at) {
      if (!AtRestart(bits, at, next)) {
        return false;
      }
      if (restart_ != 0 && at % restart_ == 0) {
        run = 0;
      }
      std::array<std::int32_t, 64>& block = picture_.At(at % picture_.across, at / picture_.across);
      // One more bit of a coefficient that has a value.
      const auto correct = [&](std::int32_t& value) {
        const std::optional<unsigned> bit = bits.Bit();
        if (!bit) {
          return false;
        }
        if (*bit != 0 && (static_cast<std::uint32_t>(std::abs(value)) & (1U << low)) == 0) {
          value += value > 0 ? one : -one;
        }
        return true;
      };
      unsigned k = start;
      while (run == 0 && k <= end) {
        const std::optional<unsigned> symbol = bits.Symbol(codes);
        if (!symbol) {
          return false;
        }
        unsigned zeros = *symbol >> 4U;
        const unsigned size = *symbol & 15U;
        std::int32_t value = 0;
        if (size == 0 && zeros < 15) {
          const std::optional<std::uint32_t> more = bits.Number(zeros);
          if (!more) {
            return false;
          }
          run = (1U << zeros) + *more;
          break;
        }
        if (size != 0) {
          if (high != 0 && size != 1) {
            return false;
          }
          const std::optional<std::int32_t> read = bits.Value(size);
          if (!read || size > 10) {
            return false;
          }
          value = *read * one;
        }
        if (high == 0) {
          // The first bits: `zeros` coefficients, and then this one.
          k += zeros;
          if (size == 0) {
            ++k;  // Sixteen of them.
            continue;
          }
          if (k > end) {
            return false;
          }
          block[k++] = value;
          continue;
        }
        // A scan that refines: `zeros` coefficients that have no value,
        // with a bit for each one on the way that has, and then this one.
        for (; k <= end; ++k) {
          if (block[k] != 0) {
            if (!correct(block[k])) {
              return false;
            }
          } else if (zeros == 0) {
            break;
          } else {
            --zeros;
          }
        }
        if (value != 0) {
          if (k > end) {
            return false;
          }
          block[k] = value;
        }
        ++k;
      }
      if (run > 0) {
        for (; high != 0 && k <= end; ++k) {
          if (block[k] != 0 && !correct(block[k])) {
            return false;
          }
        }
        --run;
      }
    }
    return true;
  }

  std::span<const std::uint8_t> file_;
  std::size_t at_ = 0;
  bool framed_ = false;
  Coefficients picture_;
  std::vector<Component> components_;
  std::uint32_t unitsAcross_ = 0;
  std::uint32_t unitsDown_ = 0;
  std::uint32_t restart_ = 0;
  std::array<Codes, 8> codes_{};
  // The lowest bit that the scans so far give of each of Y's coefficients,
  // or -1 for none.
  std::array<int, 64> bitsKnown_ = [] {
    std::array<int, 64> none{};
    none.fill(-1);
    return none;
  }();
  std::array<std::array<std::uint16_t, 64>, 4> steps_{};
  std::array<bool, 4> stepsDefined_{};
};

// Writes bits of coded data, with a 0 after each byte 0xFF.
class BitsOut {
 public:
  explicit BitsOut(Bytes& out) : out_(out) {}

  void Put(std::uint32_t value, unsigned count) {
    for (unsigned i = count; i > 0; --i) {
      byte_ = (byte_ << 1U) | ((value >> (i - 1U)) & 1U);
      if (++used_ == 8) {
        out_.push_back(static_cast<std::uint8_t>(byte_));
        if (byte_ == 0xFF) {
          out_.push_back(0);
        }
        byte_ = 0;
        used_ = 0;
      }
    }
  }
  // A symbol in a table whose first 128 symbols have the codes of 8 bits
  // from 0, and the other 128 the codes of 9 bits from 256.
  void Symbol(unsigned symbol) {
    if (symbol < 128) {
      Put(symbol, 8);
    } else {
      Put(256U + (symbol - 128U), 9);
    }
  }
  // A value as its size's symbol, with `zeros` in the symbol's high half,
  // and then its bits (T.81 F.1.2.1).
  void Value(unsigned zeros, std::int32_t value, unsigned size) {
    Symbol((zeros << 4U) | size);
    Put(static_cast<std::uint32_t>(value < 0 ? value - 1 : value) & ((1U << size) - 1U), size);
  }
  void Pad() {
    while (used_ != 0) {
      Put(1, 1);
    }
  }

 private:
  Bytes& out_;
  std::uint32_t byte_ = 0;
  unsigned used_ = 0;
};

unsigned SizeOf(std::int32_t value) {
  unsigned size = 0;
  for (auto left = static_cast<std::uint32_t>(std::abs(value)); left != 0; left >>= 1U) {
    ++size;
  }
  return size;
}

// A baseline picture of gray with Y's coefficients, or nothing if a
// coefficient is larger than a baseline picture can hold.
std::optional<Bytes> BaselineTwin(Coefficients& picture) {
  Bytes out = {0xFF, 0xD8};
  const auto segment = [&out](std::uint8_t marker, const Bytes& body) {
    out.push_back(0xFF);
    out.push_back(marker);
    out.push_back(static_cast<std::uint8_t>((body.size() + 2) >> 8U));
    out.push_back(static_cast<std::uint8_t>(body.size() + 2));
    out.insert(out.end(), body.begin(), body.end());
  };
  Bytes steps = {0x10};
  for (const std::uint16_t step : picture.steps) {
    steps.push_back(static_cast<std::uint8_t>(step >> 8U));
    steps.push_back(static_cast<std::uint8_t>(step));
  }
  segment(0xDB, steps);
  segment(0xC1,
          {8, static_cast<std::uint8_t>(picture.height >> 8U), static_cast<std::uint8_t>(picture.height),
           static_cast<std::uint8_t>(picture.width >> 8U), static_cast<std::uint8_t>(picture.width), 1, 1, 0x11, 0});
  for (const std::uint8_t table : {std::uint8_t{0x00}, std::uint8_t{0x10}}) {
    Bytes codes = {table, 0, 0, 0, 0, 0, 0, 0, 128, 128, 0, 0, 0, 0, 0, 0, 0};
    for (unsigned symbol = 0; symbol < 256; ++symbol) {
      codes.push_back(static_cast<std::uint8_t>(symbol));
    }
    segment(0xC4, codes);
  }
  segment(0xDA, {1, 1, 0x00, 0, 63, 0});
  BitsOut bits(out);
  std::int32_t last = 0;
  for (std::uint32_t y = 0; y < picture.down; ++y) {
    for (std::uint32_t x = 0; x < picture.across; ++x) {
      const std::array<std::int32_t, 64>& block = picture.At(x, y);
      const std::int32_t difference = block[0] - last;
      last = block[0];
      // In a valid 8-bit picture, every block's average fits in 11 bits.
      // JpegReader clamps much larger averages, but at different points for
      // baseline and progressive pictures, so their rows would not match.
      if (SizeOf(block[0]) > 11 || SizeOf(difference) > 11) {
        return std::nullopt;
      }
      bits.Value(0, difference, SizeOf(difference));
      unsigned zeros = 0;
      for (std::size_t k = 1; k < 64; ++k) {
        if (block[k] == 0) {
          ++zeros;
          continue;
        }
        if (SizeOf(block[k]) > 10) {
          return std::nullopt;
        }
        for (; zeros > 15; zeros -= 16) {
          bits.Symbol(0xF0);
        }
        bits.Value(zeros, block[k], SizeOf(block[k]));
        zeros = 0;
      }
      if (zeros > 0) {
        bits.Symbol(0x00);
      }
    }
  }
  bits.Pad();
  out.push_back(0xFF);
  out.push_back(0xD9);
  return out;
}

std::uint64_t RoomFor(const Reading& reading, JpegReduction reduction, JpegScans scans) {
  return reading.headerKnown ? JpegReader::RowBytesFor(reading.header, reduction, scans) : 0;
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const unsigned first = input.Byte();
  const std::span<const std::uint8_t> file = input.Rest();
  const JpegReduction reduction = kReductions[first & 3U];
  const JpegScans scans = (first & 4U) != 0 ? JpegScans::kFirst : JpegScans::kAll;
  const bool shortRows = (first & 8U) != 0;
  const unsigned scanChoice = (first >> 4U) & 7U;

  // The header, as a source gives it.
  const Reading peek = Read(file, {.fromSource = true});
  const std::uint64_t needed = RoomFor(peek, reduction, scans);
  if (needed > kMostRoom || RoomFor(peek, JpegReduction::kNone, scans) > kMostRoom) {
    return 0;
  }
  const bool everyScan = peek.headerKnown && peek.header.progressive && scans == JpegScans::kAll;

  // With ample room.
  const Reading ample = Read(file, {.reduction = reduction, .scans = scans, .rowBytes = needed});
  BN_FUZZ_CHECK(ample.leftOut == 0 || ample.decoded == JpegReader::kMostScans,
                "with ample room a scan was left out before the reader's limit");
  if (!everyScan) {
    // As a source gives it.
    const Reading plain = Read(file, {.reduction = reduction, .rowBytes = needed, .fromSource = true});
    BN_FUZZ_CHECK(ample.leftOff || plain.leftOff || (ample.status == plain.status && ample.gray == plain.gray),
                  "a picture read by its first scan was read otherwise from a file than from a source");
    return 0;
  }

  // With the room that the first byte chooses, of a picture that the JPEG
  // reader decodes.
  const std::uint64_t least = JpegReader::ScanBytesFor(peek.header);
  if (least > 0 && (shortRows || scanChoice != 0)) {
    const std::size_t scanBytes = scanChoice == 0
                                      ? kAmpleScanBytes
                                      : static_cast<std::size_t>(least - 1 + (std::uint64_t{scanChoice - 1U} * 1500U));
    const std::uint64_t rowBytes = shortRows && needed > 0 ? needed - 1 : needed;
    const Reading chosen = Read(file, {.reduction = reduction, .rowBytes = rowBytes, .scanBytes = scanBytes});
    if (ample.status == JpegStatus::kOk && !ample.leftOff && !chosen.leftOff) {
      if (shortRows || scanChoice == 1) {
        BN_FUZZ_CHECK(chosen.status == JpegStatus::kNoRoom, "a picture was read with less than the room it needs");
      } else if (chosen.status == JpegStatus::kNoRoom) {
        BN_FUZZ_CHECK(chosen.leftOut > 0 && chosen.rows == 0,
                      "a picture had no room for its scans though the reader left none out");
      } else {
        BN_FUZZ_CHECK(chosen.status == JpegStatus::kOk && chosen.decoded >= 1,
                      "a picture read whole was not read whole with less room for its scans");
        BN_FUZZ_CHECK(chosen.decoded + chosen.leftOut == ample.decoded + ample.leftOut,
                      "with less room for scans the reader counted other scans");
        BN_FUZZ_CHECK(chosen.decoded != ample.decoded || chosen.gray == ample.gray,
                      "the same scans decoded with less room gave other rows");
      }
    }
  }
  if (ample.leftOff) {
    return 0;
  }

  // At other reductions.
  if (ample.status == JpegStatus::kOk && ample.leftOut == 0 && reduction != JpegReduction::kEighth) {
    const Reading eighth = Read(file, {.reduction = JpegReduction::kEighth,
                                       .rowBytes = RoomFor(peek, JpegReduction::kEighth, JpegScans::kAll)});
    BN_FUZZ_CHECK(eighth.leftOff || eighth.status == JpegStatus::kOk,
                  "a picture read whole was not read whole at an eighth");
  }
  if (reduction != JpegReduction::kEighth) {
    const JpegReduction other = reduction == JpegReduction::kNone ? JpegReduction::kQuarter : JpegReduction::kNone;
    const Reading again = Read(file, {.reduction = other, .rowBytes = RoomFor(peek, other, JpegScans::kAll)});
    BN_FUZZ_CHECK(again.leftOff || again.status == ample.status, "read at another reduction a picture ended otherwise");
  }

  // The second way: as a baseline picture with the same coefficients. In a
  // file that it reads whole, the reader finds every scan's data whole and
  // valid too.
  if (ample.leftOff || ample.leftOut != 0) {
    return 0;
  }
  std::optional<Coefficients> second = SecondWay(file).Read();
  if (!second) {
    return 0;
  }
  BN_FUZZ_CHECK(ample.status != JpegStatus::kBadData && ample.status != JpegStatus::kTruncated,
                "the reader found a scan's data invalid or cut short that the second way reads whole");
  if (ample.status != JpegStatus::kOk) {
    return 0;
  }
  const std::optional<Bytes> twin = BaselineTwin(*second);
  if (!twin) {
    return 0;
  }
  const Reading header = Read(*twin, {.fromSource = true});
  BN_FUZZ_CHECK(
      header.headerKnown && header.header.width == peek.header.width && header.header.height == peek.header.height,
      "the baseline picture made the second way has another size");
  const Reading plain = Read(
      *twin, {.reduction = reduction, .rowBytes = RoomFor(header, reduction, JpegScans::kFirst), .fromSource = true});
  BN_FUZZ_CHECK(plain.status == JpegStatus::kOk, "the baseline picture made the second way was not read whole");
  BN_FUZZ_CHECK(reduction == JpegReduction::kEighth || second->scans == ample.decoded,
                "the reader decoded other scans than the second way");
  BN_FUZZ_CHECK(plain.gray == ample.gray,
                "a progressive picture's rows are not those of the baseline picture with its coefficients");
  return 0;
}
