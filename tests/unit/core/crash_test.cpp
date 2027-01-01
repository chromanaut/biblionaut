#include "core/crash.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "core/checksum.h"
#include "core/endian.h"
#include "crash_fakes.h"

namespace {

using bn::core::CrashReport;
using bn::core::CrashText;
using bn::core::DecodeCrashReport;
using bn::core::EncodeCrashReport;
using bn::core::EncodedCrashReportSize;
using bn::core::SetCrashText;
using bn::test::SampleCrashReport;

std::vector<std::uint8_t> EncodeAll(const CrashReport& report) {
  std::vector<std::uint8_t> bytes(EncodedCrashReportSize(report));
  EXPECT_EQ(EncodeCrashReport(report, 0, bytes), bytes.size());
  return bytes;
}

// Updates the checksum at the end after a test has changed the bytes.
void FixChecksum(std::vector<std::uint8_t>& bytes) {
  const std::span<std::uint8_t> all(bytes);
  bn::core::StoreLe32(all.last<4>(), bn::core::Crc32(all.first(all.size() - 4)));
}

void ExpectSameReport(const CrashReport& a, const CrashReport& b) {
  EXPECT_EQ(a.timeUs, b.timeUs);
  EXPECT_EQ(a.bootsSince, b.bootsSince);
  EXPECT_EQ(a.stackAddress, b.stackAddress);
  EXPECT_EQ(a.stackSize, b.stackSize);
  EXPECT_EQ(a.arch, b.arch);
  EXPECT_EQ(a.registerCount, b.registerCount);
  EXPECT_EQ(a.traceCount, b.traceCount);
  EXPECT_EQ(CrashText(a.reason), CrashText(b.reason));
  EXPECT_EQ(CrashText(a.task), CrashText(b.task));
  EXPECT_EQ(CrashText(a.version), CrashText(b.version));
  EXPECT_EQ(CrashText(a.buildId), CrashText(b.buildId));
  EXPECT_EQ(a.registers, b.registers);
  EXPECT_EQ(a.stack, b.stack);
  for (std::size_t i = 0; i < a.trace.size(); ++i) {
    EXPECT_EQ(a.trace[i].startUs, b.trace[i].startUs) << i;
    EXPECT_EQ(a.trace[i].durationUs, b.trace[i].durationUs) << i;
    EXPECT_EQ(a.trace[i].arg, b.trace[i].arg) << i;
    EXPECT_EQ(a.trace[i].id, b.trace[i].id) << i;
    EXPECT_EQ(a.trace[i].task, b.trace[i].task) << i;
    EXPECT_EQ(a.trace[i].kind, b.trace[i].kind) << i;
  }
}

TEST(CrashReport, SurvivesEncodingAndDecoding) {
  const CrashReport report = SampleCrashReport();
  const std::vector<std::uint8_t> bytes = EncodeAll(report);
  EXPECT_EQ(bytes.size(), bn::core::kMaxEncodedCrashReportSize - (95 - 17) - (15 - 4) - (39 - 17) - (19 - 10));
  EXPECT_LE(bytes.size(), bn::core::kMaxEncodedCrashReportSize);

  CrashReport decoded{};
  ASSERT_TRUE(DecodeCrashReport(bytes, decoded));
  ExpectSameReport(report, decoded);
}

TEST(CrashReport, EncodesOnlyThePartsInUse) {
  CrashReport report{};
  report.arch = bn::core::CrashArch::kEsp32C3;
  report.bootsSince = 1;
  SetCrashText(report.reason, "abort");
  report.registerCount = 2;
  report.registers[0] = 0x42001234;
  report.registers[1] = 0x42005678;
  report.registers[2] = 0xDEADBEEF;  // Beyond the count, so not in the report.
  report.stackSize = 8;
  report.stack[8] = 0xEE;  // Beyond the stack size.

  const std::vector<std::uint8_t> bytes = EncodeAll(report);
  EXPECT_EQ(bytes.size(), 22u + (1 + 5) + 1 + 1 + 1 + 8 + 8 + 4);

  CrashReport decoded{};
  ASSERT_TRUE(DecodeCrashReport(bytes, decoded));
  EXPECT_EQ(decoded.registers[1], 0x42005678u);
  EXPECT_EQ(decoded.registers[2], 0u);
  EXPECT_EQ(decoded.stack[8], 0u);
  EXPECT_EQ(decoded.traceCount, 0u);
  EXPECT_EQ(CrashText(decoded.reason), "abort");
  EXPECT_EQ(CrashText(decoded.task), "");
}

TEST(CrashReport, CanBeEncodedInPiecesOfAnySize) {
  const CrashReport report = SampleCrashReport();
  const std::vector<std::uint8_t> whole = EncodeAll(report);

  for (const std::size_t pieceSize : {std::size_t{1}, std::size_t{7}, std::size_t{160}, std::size_t{4096}}) {
    std::vector<std::uint8_t> joined;
    std::vector<std::uint8_t> piece(pieceSize);
    while (true) {
      const std::size_t count = EncodeCrashReport(report, joined.size(), piece);
      if (count == 0) {
        break;
      }
      ASSERT_LE(count, pieceSize);
      joined.insert(joined.end(), piece.begin(), piece.begin() + static_cast<std::ptrdiff_t>(count));
    }
    EXPECT_EQ(joined, whole) << "piece size " << pieceSize;
  }
  std::array<std::uint8_t, 8> extra{};
  EXPECT_EQ(EncodeCrashReport(report, whole.size(), extra), 0u);
  EXPECT_EQ(EncodeCrashReport(report, whole.size() + 100, extra), 0u);
}

TEST(CrashReport, EncodesExactlyItsStatedSizeForAnyContents) {
  // EncodedCrashReportSize() computes the size from the counts, apart from the
  // code that writes the bytes. If the two disagreed, a report sent in pieces
  // would be cut short or would never end.
  for (const std::size_t stackSize : {std::size_t{0}, std::size_t{1}, std::size_t{640}, std::size_t{1024}}) {
    for (const std::size_t traceCount : {std::size_t{0}, std::size_t{13}, std::size_t{32}}) {
      for (const char* reason : {"", "x", "assert failed: Tick app.cpp:83 (count > 0)"}) {
        CrashReport report = SampleCrashReport();
        report.stackSize = static_cast<std::uint16_t>(stackSize);
        report.traceCount = static_cast<std::uint8_t>(traceCount);
        report.registerCount = static_cast<std::uint8_t>(traceCount);  // 0, 13, and 32 are valid register counts too.
        SetCrashText(report.reason, reason);

        const std::size_t stated = EncodedCrashReportSize(report);
        std::vector<std::uint8_t> roomy(stated + 64, 0xEE);
        ASSERT_EQ(EncodeCrashReport(report, 0, roomy), stated);
        EXPECT_EQ(roomy[stated], 0xEE);
        roomy.resize(stated);
        CrashReport decoded{};
        EXPECT_TRUE(DecodeCrashReport(roomy, decoded)) << stackSize << " " << traceCount << " " << reason;
      }
    }
  }
}

TEST(CrashReport, EncodesTheSameBytesInAnyWindowAsInTheWhole) {
  // A piece that ends before the checksum skips computing it. A window that
  // covers any of the checksum's four bytes must hold the right values.
  CrashReport report = SampleCrashReport();
  report.stackSize = 40;
  report.traceCount = 2;
  const std::vector<std::uint8_t> whole = EncodeAll(report);

  for (std::size_t offset = whole.size() - 12; offset < whole.size(); ++offset) {
    for (std::size_t size = 1; size <= 16; ++size) {
      std::vector<std::uint8_t> window(size);
      const std::size_t expected = std::min(size, whole.size() - offset);
      ASSERT_EQ(EncodeCrashReport(report, offset, window), expected) << offset << "+" << size;
      window.resize(expected);
      const std::vector<std::uint8_t> same(whole.begin() + static_cast<std::ptrdiff_t>(offset),
                                           whole.begin() + static_cast<std::ptrdiff_t>(offset + expected));
      EXPECT_EQ(window, same) << offset << "+" << size;
    }
  }
  EXPECT_EQ(EncodeCrashReport(report, 0, {}), 0u);
}

TEST(CrashReport, LimitsCountsBeyondItsArraysWhenEncoding) {
  // A report that survived a restart may hold counts larger than its arrays.
  // The encoder must not read past the arrays.
  CrashReport report = SampleCrashReport();
  report.registerCount = 200;
  report.stackSize = 60'000;
  report.traceCount = 255;

  const std::vector<std::uint8_t> bytes = EncodeAll(report);
  EXPECT_LE(bytes.size(), bn::core::kMaxEncodedCrashReportSize);
  CrashReport decoded{};
  ASSERT_TRUE(DecodeCrashReport(bytes, decoded));
  EXPECT_EQ(decoded.registerCount, bn::core::kCrashMaxRegisters);
  EXPECT_EQ(decoded.stackSize, bn::core::kCrashMaxStackBytes);
  EXPECT_EQ(decoded.traceCount, bn::core::kCrashMaxTraceRecords);
}

TEST(CrashReport, RejectsDamagedOrIncompleteBytes) {
  const std::vector<std::uint8_t> good = EncodeAll(SampleCrashReport());
  CrashReport decoded{};

  EXPECT_FALSE(DecodeCrashReport({}, decoded));
  EXPECT_FALSE(DecodeCrashReport(std::span(good).first(3), decoded));
  EXPECT_FALSE(DecodeCrashReport(std::span(good).first(good.size() - 1), decoded));

  for (const std::size_t at : {std::size_t{0}, std::size_t{30}, good.size() / 2, good.size() - 1}) {
    std::vector<std::uint8_t> damaged = good;
    damaged[at] ^= 0x40U;
    EXPECT_FALSE(DecodeCrashReport(damaged, decoded)) << "byte " << at;
  }

  std::vector<std::uint8_t> longer = good;
  longer.push_back(0);
  EXPECT_FALSE(DecodeCrashReport(longer, decoded));
}

TEST(CrashReport, RejectsWrongContentWithAValidChecksum) {
  const std::vector<std::uint8_t> good = EncodeAll(SampleCrashReport());
  CrashReport decoded{};

  std::vector<std::uint8_t> otherFormat = good;
  otherFormat[0] = bn::core::kCrashFormat + 1;
  FixChecksum(otherFormat);
  EXPECT_FALSE(DecodeCrashReport(otherFormat, decoded));

  std::vector<std::uint8_t> tooManyRegisters = good;
  tooManyRegisters[2] = bn::core::kCrashMaxRegisters + 1;
  FixChecksum(tooManyRegisters);
  EXPECT_FALSE(DecodeCrashReport(tooManyRegisters, decoded));

  // A report that claims more trace records than its bytes hold.
  std::vector<std::uint8_t> shortOfTrace = good;
  shortOfTrace.erase(shortOfTrace.end() - 20, shortOfTrace.end() - 4);
  FixChecksum(shortOfTrace);
  EXPECT_FALSE(DecodeCrashReport(shortOfTrace, decoded));

  // A text longer than its field.
  std::vector<std::uint8_t> longTask = good;
  const std::size_t taskLengthAt = 22 + 1 + std::strlen("Load access fault");
  ASSERT_EQ(longTask[taskLengthAt], 4u);
  longTask[taskLengthAt] = 16;
  FixChecksum(longTask);
  EXPECT_FALSE(DecodeCrashReport(longTask, decoded));
}

TEST(CrashText, IsTruncatedToFitAndAlwaysTerminated) {
  std::array<char, 8> field{};
  field.fill('x');
  SetCrashText(field, "abc");
  EXPECT_EQ(CrashText(field), "abc");
  EXPECT_EQ(field[7], '\0');  // SetCrashText() clears the rest of the field.

  SetCrashText(field, "0123456789");
  EXPECT_EQ(CrashText(field), "0123456");
  EXPECT_EQ(field[7], '\0');

  SetCrashText(field, "");
  EXPECT_EQ(CrashText(field), "");

  // If a field has lost its terminator, CrashText() leaves out the last byte,
  // so that the text fits into a field with a terminator.
  field.fill('y');
  EXPECT_EQ(CrashText(field), "yyyyyyy");

  SetCrashText(std::span<char>(), "ignored");
  EXPECT_EQ(CrashText(std::span<const char>()), "");
}

}  // namespace
