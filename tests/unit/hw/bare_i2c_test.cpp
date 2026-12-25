#include "parts/bare_i2c.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>

namespace {

using bn::hw::BareI2c;

constexpr std::uint8_t kExpander = 0x20;
constexpr std::uint8_t kOutputs = 0x02;

// A bus with an expander on it, down to the levels of its two lines. The
// expander takes what it is sent bit by bit, and changes a register at the
// acknowledgment of its byte, as a TCA9555 and a PCA9535 do.
class Bus final : public BareI2c::Pins {
 public:
  void SetData(bool high) noexcept override { Change(high, clock_); }
  void SetClock(bool high) noexcept override { Change(data_, high); }
  bool Data() noexcept override { return data_ && partData_ && !dataStuck; }
  bool Clock() noexcept override { return clock_ && !clockStuck; }
  void HalfBit() noexcept override { ++halfBits; }

  // Forgets the level that the last master left each line at, as another
  // takes both pins: each line is let go, the data line first.
  void Release() {
    SetData(true);
    SetClock(true);
  }

  std::array<std::uint8_t, 8> registers{};
  unsigned halfBits = 0;
  // Every line of the output register that rose.
  unsigned raised = 0;
  bool present = true;
  bool dataStuck = false;
  bool clockStuck = false;

 private:
  enum class Stage : std::uint8_t { kIdle, kAddress, kRegister, kWrite, kRead };

  void Change(bool data, bool clock) {
    const bool dataWas = Data();
    const bool clockWas = Clock();
    data_ = data;
    clock_ = clock;
    const bool dataIs = Data();
    const bool clockIs = Clock();
    if (clockWas && clockIs && dataWas && !dataIs) {
      // A start, which ends whatever the part was doing.
      stage_ = Stage::kAddress;
      bits_ = 0;
      shift_ = 0;
      ended_ = false;
      partData_ = true;
    } else if (clockWas && clockIs && !dataWas && dataIs) {
      stage_ = Stage::kIdle;  // A stop.
      partData_ = true;
    } else if (!clockWas && clockIs) {
      Rise(dataIs);
    } else if (clockWas && !clockIs) {
      Fall();
    }
  }

  void Rise(bool data) {
    if (stage_ == Stage::kIdle) {
      return;
    }
    ++bits_;
    if (stage_ != Stage::kRead && bits_ <= 8) {
      shift_ = (shift_ << 1U) | (data ? 1U : 0U);
    }
    if (stage_ == Stage::kRead && bits_ == 9 && data) {
      ended_ = true;  // Not acknowledged: the master wants no more.
    }
  }

  void Fall() {
    if (stage_ == Stage::kIdle || bits_ == 0) {
      return;
    }
    if (bits_ == 8) {
      // The acknowledgment is the part's, except of a byte that it sent.
      partData_ = stage_ == Stage::kRead || !TakeByte();
      return;
    }
    if (bits_ == 9) {
      bits_ = 0;
      shift_ = 0;
      partData_ = true;
      stage_ = next_;
      if (ended_) {
        stage_ = Stage::kIdle;
        ended_ = false;
      }
    }
    if (stage_ == Stage::kRead) {
      partData_ = ((unsigned{registers.at(register_)} >> (7U - bits_)) & 1U) != 0;
    }
  }

  // Takes the byte that has just been sent. Returns whether the part
  // acknowledges it.
  bool TakeByte() {
    const auto byte = static_cast<std::uint8_t>(shift_);
    switch (stage_) {
      case Stage::kAddress:
        next_ = (byte & 1U) != 0 ? Stage::kRead : Stage::kRegister;
        if (!present || (byte >> 1U) != kExpander) {
          stage_ = Stage::kIdle;
          return false;
        }
        return true;
      case Stage::kRegister:
        register_ = byte & 7U;
        next_ = Stage::kWrite;
        return true;
      case Stage::kWrite:
        if (register_ == kOutputs) {
          raised |= unsigned{byte} & ~unsigned{registers.at(kOutputs)};
        }
        registers.at(register_) = byte;
        register_ ^= 1U;  // The other register of its pair.
        next_ = Stage::kWrite;
        return true;
      case Stage::kIdle:
      case Stage::kRead:
        break;
    }
    return false;
  }

  bool data_ = true;
  bool clock_ = true;
  bool partData_ = true;
  Stage stage_ = Stage::kIdle;
  Stage next_ = Stage::kIdle;
  unsigned bits_ = 0;
  unsigned shift_ = 0;
  unsigned register_ = 0;
  bool ended_ = false;
};

TEST(BareI2c, WritesAndReadsARegister) {
  Bus bus;
  BareI2c wires(bus);
  ASSERT_TRUE(wires.Write(kExpander, 0x06, 0xA5));
  EXPECT_EQ(bus.registers[0x06], 0xA5);
  std::uint8_t value = 0;
  ASSERT_TRUE(wires.Read(kExpander, 0x06, value));
  EXPECT_EQ(value, 0xA5);
  bus.registers[0x01] = 0x3C;
  ASSERT_TRUE(wires.Read(kExpander, 0x01, value));
  EXPECT_EQ(value, 0x3C);
  EXPECT_FALSE(wires.Write(0x21, 0x06, 0x00));
  EXPECT_EQ(bus.registers[0x06], 0xA5);
}

TEST(BareI2c, LowersItsLinesAndLeavesThePortsOthers) {
  Bus bus;
  bus.registers[kOutputs] = 0xB7;
  EXPECT_TRUE(BareI2c(bus).LowerLines(kExpander, kOutputs, 0x07));
  EXPECT_EQ(bus.registers[kOutputs], 0xB0);
  EXPECT_TRUE(BareI2c(bus).LowerLines(kExpander, kOutputs, 0xFF));
  EXPECT_EQ(bus.registers[kOutputs], 0x00);
  EXPECT_EQ(bus.raised, 0U);
}

// The level changes that another master made before the crash stopped it.
class Interrupted final : public BareI2c::Pins {
 public:
  Interrupted(Bus& bus, unsigned changes) : bus_(bus), left_(changes) {}
  void SetData(bool high) noexcept override {
    if (Goes()) {
      bus_.SetData(high);
    }
  }
  void SetClock(bool high) noexcept override {
    if (Goes()) {
      bus_.SetClock(high);
    }
  }
  bool Data() noexcept override { return left_ == 0 || bus_.Data(); }
  bool Clock() noexcept override { return left_ == 0 || bus_.Clock(); }
  void HalfBit() noexcept override {}
  bool Stopped() const { return left_ == 0; }

 private:
  bool Goes() {
    if (left_ == 0) {
      return false;
    }
    --left_;
    return true;
  }

  Bus& bus_;
  unsigned left_;
};

TEST(BareI2c, LowersItsLinesWhereverTheCrashStoppedATransfer) {
  // A write of the output register, a write of another, and a read whose
  // byte holds the data line low.
  for (const unsigned transfer : {0U, 1U, 2U}) {
    for (unsigned changes = 0;; ++changes) {
      Bus bus;
      bus.registers[kOutputs] = 0xA7;
      bus.registers[0x00] = 0x00;
      Interrupted other(bus, changes);
      BareI2c before(other);
      std::uint8_t value = 0;
      if (transfer == 0) {
        (void)before.Write(kExpander, kOutputs, 0xA0);
      } else if (transfer == 1) {
        (void)before.Write(kExpander, 0x06, 0x00);
      } else {
        (void)before.Read(kExpander, 0x00, value);
      }
      const bool whole = !other.Stopped();
      bus.raised = 0;
      bus.Release();
      ASSERT_TRUE(BareI2c(bus).LowerLines(kExpander, kOutputs, 0x07)) << transfer << " after " << changes;
      ASSERT_EQ(bus.registers[kOutputs], 0xA0) << transfer << " after " << changes;
      ASSERT_EQ(bus.raised, 0U) << transfer << " after " << changes;
      if (whole) {
        ASSERT_GT(changes, 50U);
        break;
      }
    }
  }
}

TEST(BareI2c, EndsInTimeWhenNothingAnswersOrALineIsHeldLow) {
  for (const unsigned fault : {0U, 1U, 2U, 3U}) {
    Bus bus;
    bus.registers[kOutputs] = 0x07;
    bus.present = fault != 0;
    bus.dataStuck = fault == 1 || fault == 3;
    bus.clockStuck = fault == 2 || fault == 3;
    EXPECT_FALSE(BareI2c(bus).LowerLines(kExpander, kOutputs, 0x07)) << fault;
    EXPECT_LE(bus.halfBits, static_cast<unsigned>(BareI2c::kMostHalfBits)) << fault;
  }
}

}  // namespace
