#include "draw/scale.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <random>
#include <span>
#include <vector>

#include "core/byte_source.h"
#include "draw/png.h"
#include "draw/row_sink.h"
#include "png_builder.h"

// These tests compare what `Scaler` makes with a plain computation of the same
// picture in floating point, one direction at a time. Each new pixel is either
// the average of the old pixels it covers, weighted by how much of each it
// covers, or a blend of the two old pixels nearest its middle. `Scaler` works
// in integers, in 256ths of a gray, so it may differ from the plain computation
// by one gray, and no more.

namespace {

using bn::draw::RowSink;
using bn::draw::Scaler;
using bn::draw::ScaleStatus;

using Bytes = std::vector<std::uint8_t>;

std::mt19937 Repeatable(std::uint32_t seed) { return std::mt19937(seed); }

// A picture of gray, row after row.
struct Picture {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  Bytes gray;

  std::uint8_t At(std::uint32_t x, std::uint32_t y) const { return gray[(std::size_t{y} * width) + x]; }
};

Picture RandomPicture(std::mt19937& random, std::uint32_t width, std::uint32_t height) {
  Picture picture{width, height, Bytes(std::size_t{width} * height)};
  std::uniform_int_distribution<int> byte(0, 255);
  for (auto& value : picture.gray) {
    value = static_cast<std::uint8_t>(byte(random));
  }
  return picture;
}

// Keeps the rows it receives, and checks that the rows arrive in order and
// whole.
class Rows final : public RowSink {
 public:
  void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override {
    EXPECT_EQ(y, count);
    EXPECT_EQ(gray.size(), width);
    pixels.insert(pixels.end(), gray.begin(), gray.end());
    ++count;
  }

  std::uint32_t width = 0;
  std::uint32_t count = 0;
  Bytes pixels;
};

// Returns `picture` scaled to `width` by `height`. The test passes `Scaler` the
// rows one at a time, and collects the new rows after each, as a picture
// reader would. With `pieces`, it passes each row in pieces of the lengths that
// `pieces` returns.
Picture Scale(const Picture& picture, std::uint32_t width, std::uint32_t height,
              const std::function<std::uint32_t()>& pieces = {}) {
  std::vector<std::uint32_t> sums(Scaler::SumsFor(width), 0xA5A5A5A5U);
  Bytes row(width, 0xA5);
  Scaler scaler(sums, row);
  Rows rows;
  rows.width = width;
  EXPECT_EQ(scaler.Begin(picture.width, picture.height, width, height, rows), ScaleStatus::kOk);
  for (std::uint32_t y = 0; y < picture.height; ++y) {
    const std::uint32_t before = rows.count;
    const auto old = std::span(picture.gray).subspan(std::size_t{y} * picture.width, picture.width);
    if (pieces) {
      for (std::uint32_t x = 0; x < picture.width;) {
        EXPECT_FALSE(scaler.Step()) << "a new row was ready before the old row was whole";
        const std::uint32_t count = std::min(pieces(), picture.width - x);
        scaler.RowPiece(y, x, old.subspan(x, count));
        x += count;
      }
    } else {
      scaler.Row(y, old);
    }
    EXPECT_EQ(rows.count, before) << "the scaler output a row while it accepted one";
    while (true) {
      const std::uint32_t given = rows.count;
      if (!scaler.Step()) {
        EXPECT_EQ(rows.count, given);
        break;
      }
      EXPECT_EQ(rows.count, given + 1) << "a step did not output exactly one row";
    }
  }
  EXPECT_EQ(scaler.Status(), ScaleStatus::kOk);
  EXPECT_TRUE(scaler.Finished());
  EXPECT_EQ(rows.count, height);
  return Picture{width, height, rows.pixels};
}

// One direction of the plain computation: `old` values resized to `size`
// values.
std::vector<double> PlainLine(const std::vector<double>& old, std::uint32_t size) {
  const auto count = static_cast<std::uint32_t>(old.size());
  std::vector<double> out(size);
  for (std::uint32_t at = 0; at < size; ++at) {
    if (size == count) {
      out[at] = old[at];
    } else if (size < count) {
      // The new one covers [at * count / size, (at + 1) * count / size) of the old.
      const double start = static_cast<double>(at) * count / size;
      const double end = static_cast<double>(at + 1) * count / size;
      double sum = 0;
      for (auto i = static_cast<std::uint32_t>(std::floor(start)); i < count && i < end; ++i) {
        sum += old[i] * (std::min<double>(i + 1, end) - std::max<double>(i, start));
      }
      out[at] = sum / (end - start);
    } else {
      const double middle = ((at + 0.5) * count / size) - 0.5;
      if (middle <= 0) {
        out[at] = old[0];
      } else if (middle >= count - 1) {
        out[at] = old[count - 1];
      } else {
        const auto before = static_cast<std::uint32_t>(std::floor(middle));
        const double weight = middle - before;
        out[at] = (old[before] * (1 - weight)) + (old[before + 1] * weight);
      }
    }
  }
  return out;
}

std::vector<double> PlainScale(const Picture& picture, std::uint32_t width, std::uint32_t height) {
  // Across first, then down.
  std::vector<std::vector<double>> across;
  for (std::uint32_t y = 0; y < picture.height; ++y) {
    std::vector<double> row(picture.width);
    for (std::uint32_t x = 0; x < picture.width; ++x) {
      row[x] = picture.At(x, y);
    }
    across.push_back(PlainLine(row, width));
  }
  std::vector<double> out(std::size_t{width} * height);
  for (std::uint32_t x = 0; x < width; ++x) {
    std::vector<double> column(picture.height);
    for (std::uint32_t y = 0; y < picture.height; ++y) {
      column[y] = across[y][x];
    }
    const std::vector<double> down = PlainLine(column, height);
    for (std::uint32_t y = 0; y < height; ++y) {
      out[(std::size_t{y} * width) + x] = down[y];
    }
  }
  return out;
}

// The largest distance of any pixel from the plain computation, in grays.
double FurthestFromPlain(const Picture& scaled, const std::vector<double>& plain) {
  double furthest = 0;
  for (std::size_t at = 0; at < plain.size(); ++at) {
    furthest = std::max(furthest, std::abs(scaled.gray[at] - plain[at]));
  }
  return furthest;
}

TEST(Scaler, CopiesAPictureOfTheSameSizeAsItIs) {
  std::mt19937 random = Repeatable(1);
  const Picture picture = RandomPicture(random, 37, 23);
  EXPECT_EQ(Scale(picture, 37, 23).gray, picture.gray);
}

TEST(Scaler, KeepsAPictureOfOneGrayThatGrayAtAnySize) {
  for (const std::uint8_t gray :
       {std::uint8_t{0}, std::uint8_t{1}, std::uint8_t{128}, std::uint8_t{254}, std::uint8_t{255}}) {
    const Picture picture{13, 7, Bytes(91, gray)};
    for (const auto& [width, height] : std::vector<std::pair<std::uint32_t, std::uint32_t>>{
             {1, 1}, {5, 3}, {13, 7}, {14, 8}, {100, 2}, {2, 100}, {480, 800}}) {
      const Picture scaled = Scale(picture, width, height);
      EXPECT_TRUE(std::all_of(scaled.gray.begin(), scaled.gray.end(), [&](std::uint8_t v) { return v == gray; }))
          << int{gray} << " at " << width << "x" << height;
    }
  }
}

TEST(Scaler, AveragesWhatEachNewPixelCoversWhenDownscaling) {
  // Halved: each new pixel is the average of a square of four.
  const Picture square{4, 2, {0, 100, 200, 255, 50, 150, 40, 60}};
  EXPECT_EQ(Scale(square, 2, 1).gray, (Bytes{75, 139}));  // 300 / 4 and 555 / 4, rounded.
  // Three into two: the first new pixel covers the first old one and half
  // of the second.
  const Picture three{3, 1, {0, 255, 30}};
  EXPECT_EQ(Scale(three, 2, 1).gray, (Bytes{85, 105}));  // 127.5 / 1.5 and 157.5 / 1.5.
}

TEST(Scaler, KeepsALineOnePixelWideWhenDownscaling) {
  // A black line down a white picture, scaled to a tenth of its width: the line
  // is still there, and it is the only thing that is not white.
  Picture picture{100, 20, Bytes(2000, 255)};
  for (std::uint32_t y = 0; y < 20; ++y) {
    picture.gray[(std::size_t{y} * 100) + 57] = 0;
  }
  const Picture scaled = Scale(picture, 10, 2);
  for (std::uint32_t y = 0; y < 2; ++y) {
    for (std::uint32_t x = 0; x < 10; ++x) {
      EXPECT_EQ(scaled.At(x, y), x == 5 ? 230 : 255) << x << " " << y;  // 255 * 9 / 10, rounded.
    }
  }
}

TEST(Scaler, BlendsTheTwoNearestPixelsWhenUpscaling) {
  // Two pixels made four: the new middles lie at -1/4, 1/4, 3/4 and 5/4 of the
  // old pixels.
  const Picture two{2, 1, {0, 255}};
  EXPECT_EQ(Scale(two, 4, 1).gray, (Bytes{0, 64, 191, 255}));
  // The same down a column.
  const Picture column{1, 2, {0, 255}};
  EXPECT_EQ(Scale(column, 1, 4).gray, (Bytes{0, 64, 191, 255}));
}

TEST(Scaler, StaysWithinAGrayOfThePlainComputation) {
  std::mt19937 random = Repeatable(2);
  std::uniform_int_distribution<std::uint32_t> side(1, 60);
  double furthest = 0;
  for (int trial = 0; trial < 300; ++trial) {
    const Picture picture = RandomPicture(random, side(random), side(random));
    const std::uint32_t width = side(random);
    const std::uint32_t height = side(random);
    const Picture scaled = Scale(picture, width, height);
    const double distance = FurthestFromPlain(scaled, PlainScale(picture, width, height));
    EXPECT_LE(distance, 1.0) << picture.width << "x" << picture.height << " to " << width << "x" << height;
    furthest = std::max(furthest, distance);
  }
  // And not by luck: the test sees the rounding come near half a gray.
  EXPECT_GT(furthest, 0.5);
}

// One direction of the computation in exact fractions: for each new pixel, the
// old pixels it uses and the weight of each, over one denominator.
struct ExactLine {
  std::vector<std::vector<std::pair<std::uint32_t, std::uint64_t>>> parts;
  std::uint64_t denominator = 1;
};

ExactLine Exact(std::uint32_t count, std::uint32_t size) {
  ExactLine line;
  line.parts.resize(size);
  if (size == count) {
    for (std::uint32_t at = 0; at < size; ++at) {
      line.parts[at] = {{at, 1}};
    }
  } else if (size < count) {
    // A new pixel covers [at * count, (at + 1) * count) and an old one
    // [i * size, (i + 1) * size).
    line.denominator = count;
    for (std::uint32_t at = 0; at < size; ++at) {
      const std::uint64_t start = std::uint64_t{at} * count;
      const std::uint64_t end = start + count;
      for (std::uint64_t i = start / size; i < count && i * size < end; ++i) {
        const std::uint64_t overlap = std::min(end, (i + 1) * size) - std::max(start, i * size);
        line.parts[at].emplace_back(static_cast<std::uint32_t>(i), overlap);
      }
    }
  } else {
    // The middle at ((2 at + 1) count - size) / (2 size).
    line.denominator = 2ULL * size;
    for (std::uint32_t at = 0; at < size; ++at) {
      const std::int64_t middle = ((2LL * at + 1) * count) - size;
      if (middle <= 0) {
        line.parts[at] = {{0, line.denominator}};
      } else if (middle >= static_cast<std::int64_t>((count - 1) * line.denominator)) {
        line.parts[at] = {{count - 1, line.denominator}};
      } else {
        const auto before = static_cast<std::uint32_t>(middle / static_cast<std::int64_t>(line.denominator));
        const auto rest = static_cast<std::uint64_t>(middle) % line.denominator;
        line.parts[at] = {{before, line.denominator - rest}, {before + 1, rest}};
      }
    }
  }
  return line;
}

// Computes, from the exact fractions, the integers that the scaler's header
// describes: a pixel resized to the new width, rounded to 256ths of a gray,
// and a blend's weight, rounded to 4096ths of the way, each rounded half up.
std::uint64_t RoundedHalfUp(std::uint64_t numerator, std::uint64_t denominator) {
  return ((2 * numerator) + denominator) / (2 * denominator);
}

// What one direction makes of `values` (in `unit`ths of a gray) at new
// pixel `at`, in `unit`ths of a gray times `scale`, before it is rounded.
struct Made {
  std::uint64_t numerator;
  std::uint64_t denominator;
};

Made MadeAt(const ExactLine& line, std::uint32_t count, std::uint32_t size, std::uint32_t at,
            const std::vector<std::uint64_t>& values) {
  const auto& parts = line.parts[at];
  if (size == count || parts.size() == 1) {
    return {values[parts[0].first], 1};
  }
  if (size < count) {
    std::uint64_t sum = 0;
    for (const auto& [i, overlap] : parts) {
      sum += values[i] * overlap;
    }
    return {sum, line.denominator};
  }
  // A blend: its weight is rounded to 4096ths first.
  const std::uint64_t weight = RoundedHalfUp(parts[1].second * 4096, line.denominator);
  return {(values[parts[0].first] * (4096 - weight)) + (values[parts[1].first] * weight), 4096};
}

TEST(Scaler, MatchesTheIntegerRoundingsItsHeaderStates) {
  // Every new pixel equals the result of the stated roundings, computed another
  // way: from exact fractions, rounded where the header states.
  std::mt19937 random = Repeatable(5);
  std::uniform_int_distribution<std::uint32_t> side(1, 90);
  for (int trial = 0; trial < 400; ++trial) {
    const Picture picture = RandomPicture(random, side(random), side(random));
    const std::uint32_t width = side(random);
    const std::uint32_t height = side(random);
    const Picture scaled = Scale(picture, width, height);
    const ExactLine across = Exact(picture.width, width);
    const ExactLine downward = Exact(picture.height, height);
    // Across: each old row resized to the new width, in 256ths of a gray.
    std::vector<std::vector<std::uint64_t>> rows;
    for (std::uint32_t y = 0; y < picture.height; ++y) {
      std::vector<std::uint64_t> old(picture.width);
      for (std::uint32_t x = 0; x < picture.width; ++x) {
        old[x] = picture.At(x, y);
      }
      std::vector<std::uint64_t> row(width);
      for (std::uint32_t x = 0; x < width; ++x) {
        const Made made = MadeAt(across, picture.width, width, x, old);
        row[x] = RoundedHalfUp(made.numerator * 256, made.denominator);
      }
      rows.push_back(row);
    }
    // Down: each column resized to the new height, rounded to a gray.
    for (std::uint32_t x = 0; x < width; ++x) {
      std::vector<std::uint64_t> column(picture.height);
      for (std::uint32_t y = 0; y < picture.height; ++y) {
        column[y] = rows[y][x];
      }
      for (std::uint32_t y = 0; y < height; ++y) {
        const Made made = MadeAt(downward, picture.height, height, y, column);
        const std::uint64_t gray = RoundedHalfUp(made.numerator, made.denominator * 256);
        ASSERT_EQ(scaled.At(x, y), gray) << picture.width << "x" << picture.height << " to " << width << "x" << height
                                         << " at " << x << "," << y;
      }
    }
  }
}

TEST(Scaler, ScalesAPageSizedPictureWithinAGray) {
  // Sizes that a book's pictures meet: a wide picture scaled onto the panel,
  // and a small one enlarged, at odd ratios.
  std::mt19937 random = Repeatable(3);
  for (const auto& [from, to] :
       std::vector<std::pair<std::pair<std::uint32_t, std::uint32_t>, std::pair<std::uint32_t, std::uint32_t>>>{
           {{1400, 440}, {480, 151}}, {{85, 75}, {197, 174}}, {{600, 900}, {480, 720}}, {{333, 17}, {101, 61}}}) {
    const Picture picture = RandomPicture(random, from.first, from.second);
    const Picture scaled = Scale(picture, to.first, to.second);
    EXPECT_LE(FurthestFromPlain(scaled, PlainScale(picture, to.first, to.second)), 1.0)
        << from.first << "x" << from.second;
  }
}

TEST(Scaler, KeepsItsSumsWithinThirtyTwoBitsAtTheLargestSides) {
  // The widest old row, all white, scaled to one pixel: the sum is as large as
  // it can be.
  const Picture wide{Scaler::kMaxSide, 1, Bytes(Scaler::kMaxSide, 255)};
  EXPECT_EQ(Scale(wide, 1, 1).gray, (Bytes{255}));
  // The tallest picture scaled to one row.
  const Picture tall{1, Scaler::kMaxSide, Bytes(Scaler::kMaxSide, 255)};
  EXPECT_EQ(Scale(tall, 1, 1).gray, (Bytes{255}));
  // And the other way: one pixel scaled to the largest width.
  const Picture one{1, 1, {200}};
  const Picture large = Scale(one, Scaler::kMaxSide, 2);
  EXPECT_TRUE(std::all_of(large.gray.begin(), large.gray.end(), [](std::uint8_t v) { return v == 200; }));
}

TEST(Scaler, RejectsASideOfZeroOrTooLong) {
  std::vector<std::uint32_t> sums(Scaler::SumsFor(70000));
  Bytes row(70000);
  Scaler scaler(sums, row);
  Rows rows;
  EXPECT_EQ(scaler.Begin(0, 1, 1, 1, rows), ScaleStatus::kBadSize);
  EXPECT_EQ(scaler.Begin(1, 0, 1, 1, rows), ScaleStatus::kBadSize);
  EXPECT_EQ(scaler.Begin(1, 1, 0, 1, rows), ScaleStatus::kBadSize);
  EXPECT_EQ(scaler.Begin(1, 1, 1, 0, rows), ScaleStatus::kBadSize);
  EXPECT_EQ(scaler.Begin(Scaler::kMaxSide + 1, 1, 1, 1, rows), ScaleStatus::kBadSize);
  EXPECT_EQ(scaler.Begin(1, 1, Scaler::kMaxSide + 1, 1, rows), ScaleStatus::kBadSize);
  EXPECT_EQ(scaler.Begin(1, 1, 1, 1, rows), ScaleStatus::kOk);
  // After a rejection, it accepts no rows and returns none.
  EXPECT_EQ(scaler.Begin(5, 5, 0, 5, rows), ScaleStatus::kBadSize);
  const std::array<std::uint8_t, 5> gray{};
  scaler.Row(0, gray);
  EXPECT_FALSE(scaler.Step());
  EXPECT_EQ(rows.count, 0U);
}

TEST(Scaler, ReportsTooLittleMemoryForTheNewWidth) {
  std::vector<std::uint32_t> sums(Scaler::SumsFor(100) - 1);
  Bytes row(100);
  Scaler scaler(sums, row);
  Rows rows;
  EXPECT_EQ(scaler.Begin(10, 10, 100, 10, rows), ScaleStatus::kNoRoom);
  std::vector<std::uint32_t> enough(Scaler::SumsFor(100));
  Bytes shortRow(99);
  Scaler other(enough, shortRow);
  EXPECT_EQ(other.Begin(10, 10, 100, 10, rows), ScaleStatus::kNoRoom);
  EXPECT_EQ(other.Begin(10, 10, 99, 10, rows), ScaleStatus::kOk);
}

TEST(Scaler, MakesTheSamePictureFromRowsThatArriveInPieces) {
  std::mt19937 random = Repeatable(9);
  std::uniform_int_distribution<int> byte(0, 255);
  std::uniform_int_distribution<std::uint32_t> side(1, 90);
  for (int round = 0; round < 400; ++round) {
    const std::uint32_t oldWidth = side(random);
    const std::uint32_t oldHeight = side(random);
    const std::uint32_t width = side(random);
    const std::uint32_t height = side(random);
    Picture picture{oldWidth, oldHeight, Bytes(std::size_t{oldWidth} * oldHeight)};
    for (auto& value : picture.gray) {
      value = static_cast<std::uint8_t>(byte(random));
    }
    // Of one pixel, of up to a few, and of up to a whole row.
    std::uniform_int_distribution<std::uint32_t> length(1, round % 3 == 0 ? 1 : round % 3 == 1 ? 5 : 90);
    EXPECT_EQ(Scale(picture, width, height, [&] { return length(random); }).gray, Scale(picture, width, height).gray)
        << oldWidth << "x" << oldHeight << " to " << width << "x" << height;
  }
}

TEST(Scaler, RejectsARowOutOfTurn) {
  const auto refused = [](auto&& give) {
    std::vector<std::uint32_t> sums(Scaler::SumsFor(8));
    Bytes row(8);
    Scaler scaler(sums, row);
    Rows rows;
    rows.width = 8;
    EXPECT_EQ(scaler.Begin(4, 3, 8, 6, rows), ScaleStatus::kOk);
    give(scaler);
    EXPECT_EQ(scaler.Status(), ScaleStatus::kOutOfTurn);
    // And accepts nothing more.
    const std::array<std::uint8_t, 4> gray{};
    scaler.Row(scaler.RowsTaken(), gray);
    EXPECT_FALSE(scaler.Step());
    EXPECT_FALSE(scaler.Finished());
  };
  const std::array<std::uint8_t, 4> gray{};
  const std::array<std::uint8_t, 5> wide{};
  refused([&](Scaler& scaler) { scaler.Row(1, gray); });  // Not the next.
  refused([&](Scaler& scaler) { scaler.Row(0, wide); });  // Not as wide.
  const std::span<const std::uint8_t> part = std::span(gray).first(3);
  refused([&](Scaler& scaler) { scaler.RowPiece(0, 1, part); });                      // Not the row's first.
  refused([&](Scaler& scaler) { scaler.RowPiece(0, 0, std::span(gray).first(0)); });  // Nothing in it.
  refused([&](Scaler& scaler) { scaler.RowPiece(0, 0, wide); });                      // Past the row's end.
  for (const std::uint32_t next : {2U, 3U, 4U}) {
    refused([&](Scaler& scaler) {
      scaler.RowPiece(0, 0, part);
      EXPECT_EQ(scaler.Status(), ScaleStatus::kOk);
      EXPECT_EQ(scaler.RowsTaken(), 0U);
      scaler.RowPiece(0, next, std::span(gray).first(next == 3 ? 2 : 1));  // A pixel again, too many, one missing.
    });
  }
  refused([&](Scaler& scaler) {  // A row while another is in pieces.
    scaler.RowPiece(0, 0, part);
    scaler.Row(0, gray);
  });
  refused([&](Scaler& scaler) {  // The next row before the last piece of this one.
    scaler.RowPiece(0, 0, part);
    scaler.RowPiece(1, 0, part);
  });
  refused([&](Scaler& scaler) {  // New rows still waiting to be given out.
    scaler.Row(0, gray);
    scaler.Row(1, gray);
  });
  refused([&](Scaler& scaler) {  // Past the last.
    for (std::uint32_t y = 0; y < 4; ++y) {
      scaler.Row(y, gray);
      while (scaler.Step()) {
      }
    }
  });
}

TEST(Scaler, AcceptsARowWhenDownscalingOnlyAfterOutputtingTheReadyRow) {
  // When the scaler makes a picture smaller, a finished new row also waits to
  // be taken out; the next old row would add into the row after it.
  std::vector<std::uint32_t> sums(Scaler::SumsFor(2));
  Bytes row(2);
  Scaler scaler(sums, row);
  Rows rows;
  rows.width = 2;
  ASSERT_EQ(scaler.Begin(4, 4, 2, 2, rows), ScaleStatus::kOk);
  const std::array<std::uint8_t, 4> gray{};
  scaler.Row(0, gray);
  EXPECT_FALSE(scaler.Ready());
  scaler.Row(1, gray);
  EXPECT_TRUE(scaler.Ready());
  scaler.Row(2, gray);
  EXPECT_EQ(scaler.Status(), ScaleStatus::kOutOfTurn);
}

TEST(Scaler, ScalesTheRowsAPngReaderPassesIt) {
  // A picture reader passes its rows straight to the scaler.
  std::mt19937 random = Repeatable(4);
  bn::test::PngPicture png;
  png.width = 120;
  png.height = 40;
  png.depth = 8;
  png.colour = 0;
  png.rows.resize(std::size_t{120} * 40);
  std::uniform_int_distribution<int> byte(0, 255);
  for (auto& value : png.rows) {
    value = static_cast<std::uint8_t>(byte(random));
  }
  const std::array<std::uint8_t, 1> none = {0};
  const Bytes file = bn::test::PngFor(png, none);
  std::vector<std::uint8_t> window(bn::draw::PngReader::kWindowBytes);
  Bytes pngRows(bn::draw::PngReader::RowBytesFor({120, 40, 8, bn::draw::PngColour::kGray, false}));
  bn::draw::PngReader reader(window, pngRows);
  std::vector<std::uint32_t> sums(Scaler::SumsFor(48));
  Bytes row(48);
  Scaler scaler(sums, row);
  Rows rows;
  rows.width = 48;
  ASSERT_EQ(scaler.Begin(120, 40, 48, 16, rows), ScaleStatus::kOk);
  bn::core::MemoryByteSource source(file);
  reader.Begin(source, &scaler);
  // After each `PngReader` step, the test collects the new rows that the step
  // made ready, including after the last step.
  bool more = true;
  while (more) {
    more = reader.Step();
    while (scaler.Step()) {
    }
  }
  EXPECT_EQ(reader.Status(), bn::draw::PngStatus::kOk);
  EXPECT_TRUE(scaler.Finished());
  const Picture picture{120, 40, png.rows};
  EXPECT_EQ(rows.pixels, Scale(picture, 48, 16).gray);
}

}  // namespace
