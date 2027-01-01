#include "parts/spi_panel_link.h"

#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <ostream>
#include <span>
#include <vector>

#include "hw/busy_watch.h"
#include "hw/trace_ids.h"
#include "idf_model.h"

// Tests the SPI link that the drivers of the panels' controllers share.
// idf_model.h replaces ESP-IDF. The drivers' own tests check what they send
// over the link (ssd1677_test.cpp, x3_display_test.cpp, and
// eegoreada4_display_test.cpp).

namespace bn::hw {
namespace {

namespace idf = test::idf;

constexpr int kSelect = GPIO_NUM_1;
constexpr int kDataNotCommand = GPIO_NUM_2;
constexpr int kReset = GPIO_NUM_3;
constexpr int kBusy = GPIO_NUM_4;

constexpr int kClockHz = 20'000'000;
constexpr int kReadClockHz = 1'000'000;
constexpr std::size_t kMostTransferBytes = 100;
constexpr std::size_t kBufferBytes = 32;

constexpr SpiPanelWiring kWiring = {.host = SPI2_HOST,
                                    .select = GPIO_NUM_1,
                                    .dataNotCommand = GPIO_NUM_2,
                                    .reset = GPIO_NUM_3,
                                    .busy = GPIO_NUM_4,
                                    .clockHz = kClockHz,
                                    .mostTransferBytes = kMostTransferBytes};

// The memory that held the bytes of a transfer.
enum class From : std::uint8_t { kData, kBuffer, kTransaction };

void PrintTo(From from, std::ostream* out) {
  *out << (from == From::kData ? "data" : from == From::kBuffer ? "buffer" : "transaction");
}

struct Transfer {
  From from = From::kTransaction;
  std::size_t bytes = 0;
  bool operator==(const Transfer&) const = default;
};

void PrintTo(const Transfer& transfer, std::ostream* out) {
  *out << transfer.bytes << " bytes from the ";
  PrintTo(transfer.from, out);
}

struct Edge {
  int pin = 0;
  bool high = false;
  std::uint64_t atUs = 0;
};

class SpiPanelLinkTest : public ::testing::TestWithParam<SpiPanelLink::Busy> {
 protected:
  void SetUp() override {
    idf::Hw() = {};
    idf::Hw().pinLevel = [this](int pin) { return pin != kBusy || busyHigh; };
    idf::Hw().pinChanged = [this](int pin, bool high) {
      edges.push_back({.pin = pin, .high = high, .atUs = idf::NowUs()});
    };
    idf::Hw().spiSent = [this](std::span<const std::uint8_t> bytes) {
      EXPECT_FALSE(idf::Driven(kSelect));
      if (!idf::Driven(kDataNotCommand)) {
        commands.insert(commands.end(), bytes.begin(), bytes.end());
        return;
      }
      transfers.push_back({.from = Where(bytes.data()), .bytes = bytes.size()});
      sent.insert(sent.end(), bytes.begin(), bytes.end());
    };
    busyHigh = !WorkingLevel();
  }
  void TearDown() override { idf::Hw() = {}; }

 public:
  bool WorkingLevel() const { return GetParam() == SpiPanelLink::Busy::kHigh; }

  // Changes BUSY to `level`.
  void SetBusy(bool level) {
    busyHigh = level;
    idf::Interrupt(kBusy, level);
  }

  From Where(const std::uint8_t* byte) const {
    if (byte >= data.data() && byte < data.data() + data.size()) {
      return From::kData;
    }
    return byte >= buffer.data() && byte < buffer.data() + buffer.size() ? From::kBuffer : From::kTransaction;
  }

  void Attach() {
    ASSERT_TRUE(link.Attach());
    edges.clear();
  }

  // Returns how often the select line fell.
  std::ptrdiff_t Selections() const {
    return std::ranges::count_if(edges, [](const Edge& edge) { return edge.pin == kSelect && !edge.high; });
  }

  bool busyHigh = false;
  std::vector<Edge> edges;
  std::vector<std::uint8_t> commands;
  std::vector<Transfer> transfers;  // The transfers of data.
  std::vector<std::uint8_t> sent;   // The bytes of those transfers.

  alignas(4) std::array<std::uint8_t, 251> data = [] {
    std::array<std::uint8_t, 251> made{};
    for (std::size_t i = 0; i < made.size(); ++i) {
      made.at(i) = static_cast<std::uint8_t>(i);
    }
    return made;
  }();
  alignas(4) std::array<std::uint8_t, kBufferBytes> buffer{};
  SpiPanelLink link{kWiring, GetParam(), buffer};
};

TEST_P(SpiPanelLinkTest, SetsUpItsPinsOnceAndKeepsThemThroughLightSleep) {
  const std::size_t devices = idf::SpiDevices();
  int handlers = 0;
  idf::Hw().takesHandler = [&handlers](int pin) {
    handlers += pin == kBusy ? 1 : 0;
    return true;
  };
  ASSERT_TRUE(link.Attach());
  EXPECT_EQ(idf::SpiDevices(), devices + 1);
  for (const int pin : {kSelect, kDataNotCommand, kReset}) {
    EXPECT_TRUE(idf::IsOutput(pin)) << "GPIO" << pin;
    EXPECT_TRUE(idf::Driven(pin)) << "GPIO" << pin;
    EXPECT_TRUE(idf::KeptThroughSleep(pin)) << "GPIO" << pin;
  }
  EXPECT_FALSE(idf::IsOutput(kBusy));
  EXPECT_TRUE(link.Attach());
  EXPECT_EQ(idf::SpiDevices(), devices + 1);
  EXPECT_EQ(handlers, 1);
}

TEST_P(SpiPanelLinkTest, TriesAgainAfterAFailureWithoutJoiningTheBusTwice) {
  const std::size_t devices = idf::SpiDevices();
  bool takes = false;
  idf::Hw().takesHandler = [&takes](int pin) { return pin != kBusy || takes; };
  EXPECT_FALSE(link.Attach());
  EXPECT_FALSE(link.Attach());
  takes = true;
  EXPECT_TRUE(link.Attach());
  EXPECT_EQ(idf::SpiDevices(), devices + 1);
}

TEST_P(SpiPanelLinkTest, HoldsTheResetLineLowBetweenTwoRests) {
  // One pulse is shorter than a tick, and one lasts several ticks.
  for (const std::uint32_t lowUs : {2'000U, 30'000U}) {
    Attach();
    const std::uint64_t from = idf::NowUs();
    link.Reset(lowUs, 70);
    const std::uint64_t to = idf::NowUs();
    ASSERT_EQ(edges.size(), 2U);
    EXPECT_EQ(edges[0].pin, kReset);
    EXPECT_FALSE(edges[0].high);
    EXPECT_GE(edges[0].atUs - from, 20'000U);
    EXPECT_EQ(edges[1].pin, kReset);
    EXPECT_TRUE(edges[1].high);
    EXPECT_GE(edges[1].atUs - edges[0].atUs, lowUs);
    EXPECT_GE(to - edges[1].atUs, 70'000U);
  }
}

TEST_P(SpiPanelLinkTest, SendsDataInPlaceWhereDmaCanReadIt) {
  Attach();
  ASSERT_TRUE(link.Hold());
  EXPECT_TRUE(link.SendData(data));
  link.Release();
  // The link sends the largest transfers that the bus allows, then the
  // remaining whole words, and then the remaining bytes.
  EXPECT_EQ(transfers, (std::vector<Transfer>{{.from = From::kData, .bytes = 100},
                                              {.from = From::kData, .bytes = 100},
                                              {.from = From::kData, .bytes = 48},
                                              {.from = From::kTransaction, .bytes = 3}}));
  EXPECT_TRUE(std::ranges::equal(sent, data));
  EXPECT_EQ(Selections(), 1);
  EXPECT_TRUE(idf::Driven(kSelect));
  EXPECT_EQ(idf::SpiClockHz(), kClockHz);
}

TEST_P(SpiPanelLinkTest, CopiesDataThatDmaCannotReadThroughItsBuffer) {
  Attach();
  ASSERT_TRUE(link.Hold());
  const std::vector<Transfer> expected = {{.from = From::kBuffer, .bytes = 32},
                                          {.from = From::kBuffer, .bytes = 32},
                                          {.from = From::kBuffer, .bytes = 4},
                                          {.from = From::kTransaction, .bytes = 2}};
  // The address of this data is not a multiple of four.
  const auto shifted = std::span(data).subspan(1, 70);
  EXPECT_TRUE(link.SendData(shifted));
  EXPECT_EQ(transfers, expected);
  EXPECT_TRUE(std::ranges::equal(sent, shifted));

  // DMA cannot reach this data, as for a table in flash.
  transfers.clear();
  sent.clear();
  idf::Hw().dmaReaches = [this](const void* memory) {
    return Where(static_cast<const std::uint8_t*>(memory)) == From::kBuffer;
  };
  const auto table = std::span(data).first(70);
  EXPECT_TRUE(link.SendData(table));
  EXPECT_EQ(transfers, expected);
  EXPECT_TRUE(std::ranges::equal(sent, table));
  link.Release();
  EXPECT_EQ(Selections(), 2);
}

TEST_P(SpiPanelLinkTest, SendsARunThatTheCallerMakesPieceByPiece) {
  Attach();
  ASSERT_TRUE(link.Hold());
  // The caller makes the data in reverse order, in pieces of 30 bytes.
  std::vector<std::size_t> starts;
  EXPECT_TRUE(link.SendRun(data.size(), 30, [&](std::size_t at, std::span<std::uint8_t> piece) {
    starts.push_back(at);
    for (std::size_t i = 0; i < piece.size(); ++i) {
      piece[i] = data.at(data.size() - 1 - at - i);
    }
  }));
  link.Release();
  EXPECT_EQ(starts, (std::vector<std::size_t>{0, 30, 60, 90, 120, 150, 180, 210, 240}));
  EXPECT_TRUE(std::ranges::equal(sent, std::vector<std::uint8_t>(data.rbegin(), data.rend())));
  EXPECT_EQ(Selections(), 1);
}

TEST_P(SpiPanelLinkTest, SendsACommandWithItsParameters) {
  Attach();
  ASSERT_TRUE(link.Hold());
  EXPECT_TRUE(link.Command(0x44, std::uint8_t{1}, std::uint8_t{2}, std::uint8_t{3}));
  EXPECT_TRUE(link.Command(0x12));
  link.Release();
  EXPECT_EQ(commands, (std::vector<std::uint8_t>{0x44, 0x12}));
  EXPECT_EQ(sent, (std::vector<std::uint8_t>{1, 2, 3}));
  EXPECT_TRUE(idf::Driven(kSelect));
}

TEST_P(SpiPanelLinkTest, StopsAtATransferThatFailsAndDeselectsTheController) {
  Attach();
  ASSERT_TRUE(link.Hold());
  // Only one transfer fails, after `left` successful ones.
  int left = 0;
  idf::Hw().spiWorks = [&left] { return left-- != 0; };
  EXPECT_FALSE(link.Command(0x44, std::uint8_t{1}));
  EXPECT_TRUE(idf::Driven(kSelect));
  EXPECT_TRUE(sent.empty()) << "a parameter went out without its command";

  left = 1;
  EXPECT_FALSE(link.SendData(data));
  EXPECT_TRUE(idf::Driven(kSelect));
  EXPECT_EQ(transfers.size(), 1U);

  left = 2;
  int pieces = 0;
  EXPECT_FALSE(link.SendRun(120, 30, [&pieces](std::size_t /*at*/, std::span<std::uint8_t> piece) {
    ++pieces;
    std::ranges::fill(piece, std::uint8_t{0});
  }));
  EXPECT_TRUE(idf::Driven(kSelect));
  // Each piece takes two transfers.
  EXPECT_EQ(pieces, 2);

  ASSERT_TRUE(link.HoldToRead(kReadClockHz));
  // The command and the skipped byte succeed, and the first part of the answer
  // fails.
  std::array<std::uint8_t, 40> answer{};
  left = 2;
  EXPECT_FALSE(link.Receive(0x27, 1, answer));
  EXPECT_TRUE(idf::Driven(kSelect));
  link.Release();
}

TEST_P(SpiPanelLinkTest, ReadsAtItsOwnRateAndThenSendsAtTheOther) {
  Attach();
  const std::size_t devices = idf::SpiDevices();
  std::uint8_t next = 0;
  idf::Hw().spiRead = [&next](std::span<std::uint8_t> bytes) {
    EXPECT_FALSE(idf::Driven(kSelect));
    EXPECT_TRUE(idf::Driven(kDataNotCommand));
    EXPECT_EQ(idf::SpiClockHz(), kReadClockHz);
    // DMA writes whole words. Up to four bytes arrive inside the transaction.
    EXPECT_TRUE(bytes.size() <= 4 || bytes.size() % 4 == 0) << bytes.size() << " bytes";
    for (std::uint8_t& byte : bytes) {
      byte = next++;
    }
  };
  for (int round = 0; round < 2; ++round) {
    ASSERT_TRUE(link.HoldToRead(kReadClockHz));
    EXPECT_TRUE(link.Command(0x41, std::uint8_t{1}));
    EXPECT_EQ(idf::SpiClockHz(), kReadClockHz);
    edges.clear();
    next = 0;
    std::array<std::uint8_t, 71> answer{};
    EXPECT_TRUE(link.Receive(0x27, 2, answer));
    link.Release();
    EXPECT_EQ(Selections(), 1);
    for (std::size_t i = 0; i < answer.size(); ++i) {
      ASSERT_EQ(answer.at(i), i + 2) << "after the two bytes that mean nothing";
    }
  }
  EXPECT_EQ(idf::SpiDevices(), devices + 1);
  ASSERT_TRUE(link.Hold());
  EXPECT_TRUE(link.Command(0x24));
  link.Release();
  EXPECT_EQ(idf::SpiClockHz(), kClockHz);
}

TEST_P(SpiPanelLinkTest, ReportsTheEndOfASpellWhenBusyLeavesItsWorkingLevel) {
  Attach();
  EXPECT_FALSE(link.Working());
  const unsigned wakes = idf::LoopWakes();
  link.Watch().Expect(link.NewSpell(kSpanRefreshFast, 0, 1'000'000));
  SetBusy(WorkingLevel());
  EXPECT_TRUE(link.Working());
  EXPECT_EQ(link.Watch().Now(), BusyWatch::State::kExpecting);
  idf::After(5'000, [this] { SetBusy(!WorkingLevel()); });
  const std::uint64_t from = idf::NowUs();
  EXPECT_TRUE(link.AwaitSignal(100'000));
  EXPECT_LT(idf::NowUs() - from, 100'000U);
  EXPECT_FALSE(link.Working());
  EXPECT_EQ(link.Watch().Now(), BusyWatch::State::kNone);
  EXPECT_EQ(idf::LoopWakes(), wakes + 1);
}

TEST_P(SpiPanelLinkTest, IgnoresAnEdgeOfBusyThatNoSpellExpects) {
  Attach();
  const unsigned wakes = idf::LoopWakes();
  SetBusy(WorkingLevel());
  SetBusy(!WorkingLevel());
  EXPECT_FALSE(link.AwaitSignal(10'000));
  EXPECT_EQ(idf::LoopWakes(), wakes);
}

TEST_P(SpiPanelLinkTest, DiscardsTheSignalOfTheLastSpell) {
  Attach();
  link.Watch().Expect(link.NewSpell(kSpanRefreshFast, 0, 1'000'000));
  SetBusy(WorkingLevel());
  SetBusy(!WorkingLevel());
  // No caller waited for the end of that spell, so its signal remains.
  link.Watch().Expect(link.NewSpell(kSpanPanelPowerOff, 0, 1'000'000));
  EXPECT_FALSE(link.AwaitSignal(10'000));
  EXPECT_EQ(link.Watch().Now(), BusyWatch::State::kExpecting);
}

INSTANTIATE_TEST_SUITE_P(Levels, SpiPanelLinkTest,
                         ::testing::Values(SpiPanelLink::Busy::kLow, SpiPanelLink::Busy::kHigh), [](const auto& busy) {
                           return busy.param == SpiPanelLink::Busy::kLow ? "BusyLow" : "BusyHigh";
                         });

}  // namespace
}  // namespace bn::hw
