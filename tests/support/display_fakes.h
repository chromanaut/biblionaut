#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#include "core/display.h"
#include "hw/plane_controller.h"

namespace bn::test {

// A picture whose packed bytes run from 0 to 255 and repeat. The width
// must be a whole number of bytes at the chosen depth.
inline auto EveryPackedByte(std::size_t width, std::uint32_t levels) {
  const auto bits = core::BitsPerPixel(levels);
  return [=](std::size_t x, std::size_t y) {
    const std::size_t offset = (y * width + x) * bits;
    const auto byte = static_cast<std::uint8_t>(offset / 8);
    return (std::uint32_t{byte} >> (8 - bits - (offset % 8))) & (levels - 1);
  };
}

// A panel that records the calls made to it. It is absent (Start() fails)
// unless the test makes it present, and busy only when the test makes it busy.
//
// It follows the rules that core/display.h states for the two planes. A fast
// refresh leaves unchanged the pixels that are white in both planes, and
// afterward the two planes have swapped roles. Switching the drive voltages off
// restores their original roles. So `shown` is what a real panel would show,
// and a test of code that drives a panel can simply check whether that is
// right. With four levels, it accepts the gray pass as core/display.h describes
// it, and `shownLevels` holds the levels that the panel shows.
class FakeDisplay final : public hw::PlaneController {
 public:
  enum class Op : std::uint8_t { kStart, kWrite, kRefresh, kPowerOff, kSleep, kGrayRefresh, kStop };

  struct Call {
    Op op;
    hw::DisplayPlane plane = hw::DisplayPlane::kNew;          // kWrite.
    std::uint16_t firstRow = 0;                               // kWrite.
    std::size_t rowCount = 0;                                 // kWrite.
    core::RefreshMode mode = core::RefreshMode::kFull;        // kRefresh.
    hw::AfterRefresh after = hw::AfterRefresh::kStayPowered;  // kRefresh, kGrayRefresh.
    hw::DisplayWindow window{};                               // kWrite through WriteWindow(); all 0 for WriteRows().
  };

  FakeDisplay() { Resize(size); }

  // Changes the panel's shape, and blanks it. Call it before Start().
  void Resize(core::DisplaySize newSize) {
    size = newSize;
    const std::size_t bytes = size.RowBytes() * size.height;
    memory[0].assign(bytes, 0xFF);
    memory[1].assign(bytes, 0xFF);
    shown.assign(bytes, 0xFF);
    shownLevels.assign(static_cast<std::size_t>(size.width) * size.height, static_cast<std::uint8_t>(levels - 1));
    newIs = 0;
  }

  core::DisplaySize Size() const noexcept override { return size; }
  core::PanelTurn ReadingTurn() const noexcept override { return turn; }
  std::uint32_t Levels() const noexcept override { return levels; }
  hw::PlaneKeeping PlanesKept() const noexcept override { return keeping; }

  [[nodiscard]] bool Start() noexcept override {
    calls.push_back({.op = Op::kStart});
    started = present;
    failed = false;
    busy = false;  // Starting a panel stops whatever it was doing.
    powered = false;
    if (present) {
      // Both planes blank, and in their original roles.
      memory[0].assign(memory[0].size(), 0xFF);
      memory[1].assign(memory[1].size(), 0xFF);
      newIs = 0;
    }
    return present;
  }

  [[nodiscard]] bool WriteRows(hw::DisplayPlane plane, std::uint16_t firstRow,
                               std::span<const std::uint8_t> rows) noexcept override {
    const std::size_t rowBytes = size.RowBytes();
    if (!started || busy || failWrites || rows.empty() || rows.size() % rowBytes != 0 ||
        firstRow + (rows.size() / rowBytes) > size.height) {
      ++refused;
      return false;
    }
    calls.push_back({.op = Op::kWrite, .plane = plane, .firstRow = firstRow, .rowCount = rows.size() / rowBytes});
    std::memcpy(Plane(plane).data() + (firstRow * rowBytes), rows.data(), rows.size());
    return true;
  }

  // Recorded in `calls` as a write of its rows, with `window` set.
  [[nodiscard]] bool WriteWindow(hw::DisplayPlane plane, hw::DisplayWindow window,
                                 std::span<const std::uint8_t> data) noexcept override {
    if (!started || busy || failWrites || !window.Fits(size, data.size())) {
      ++refused;
      return false;
    }
    calls.push_back(
        {.op = Op::kWrite, .plane = plane, .firstRow = window.firstRow, .rowCount = window.rows, .window = window});
    const std::size_t rowBytes = size.RowBytes();
    for (std::size_t row = 0; row < window.rows; ++row) {
      std::memcpy(Plane(plane).data() + ((window.firstRow + row) * rowBytes) + window.firstByte,
                  data.data() + (row * window.bytes), window.bytes);
    }
    return true;
  }

  // Not recorded in `calls`: reading changes nothing.
  [[nodiscard]] bool ReadRows(hw::DisplayPlane plane, std::uint16_t firstRow,
                              std::span<std::uint8_t> rows) noexcept override {
    const std::size_t rowBytes = size.RowBytes();
    if (!started || busy || !readable || rows.empty() || rows.size() % rowBytes != 0 ||
        firstRow + (rows.size() / rowBytes) > size.height) {
      return false;
    }
    ++reads;
    std::memcpy(rows.data(), Plane(plane).data() + (firstRow * rowBytes), rows.size());
    return true;
  }

  [[nodiscard]] bool StartRefresh(core::RefreshMode mode, hw::AfterRefresh after) noexcept override {
    if (!started || busy || beginsNoRefresh) {
      ++refused;
      return false;
    }
    calls.push_back({.op = Op::kRefresh, .mode = mode, .after = after});
    const std::vector<std::uint8_t>& newPlane = Plane(hw::DisplayPlane::kNew);
    const std::vector<std::uint8_t>& oldPlane = Plane(hw::DisplayPlane::kOld);
    oldAtRefresh.push_back(oldPlane);  // As it was when the refresh started.
    if (mode == core::RefreshMode::kFast) {
      for (std::size_t i = 0; i < shown.size(); ++i) {
        const unsigned leftAlone = static_cast<unsigned>(newPlane[i]) & oldPlane[i];  // Both white.
        shown[i] = static_cast<std::uint8_t>((shown[i] & leftAlone) | (newPlane[i] & ~leftAlone));
        ShowLevels(i, newPlane[i], static_cast<std::uint8_t>(~leftAlone));
      }
      if (keeping == hw::PlaneKeeping::kSwapping) {
        newIs = 1 - newIs;
      }
    } else {
      shown = newPlane;
      for (std::size_t i = 0; i < shown.size(); ++i) {
        ShowLevels(i, newPlane[i], 0xFF);
      }
    }
    if (keeping == hw::PlaneKeeping::kCopying) {
      Plane(hw::DisplayPlane::kOld) = Plane(hw::DisplayPlane::kNew);
    }
    powered = after == hw::AfterRefresh::kStayPowered;
    if (!powered && keeping == hw::PlaneKeeping::kSwapping) {
      newIs = 0;
    }
    busy = true;
    return true;
  }

  // Records the call in `calls`, and the planes as they were at the call in
  // `newAtGray` and `oldAtGray`.
  [[nodiscard]] bool StartGrayRefresh(hw::AfterRefresh after) noexcept override {
    if (levels != 4 || !started || busy || beginsNoRefresh) {
      ++refused;
      return false;
    }
    calls.push_back({.op = Op::kGrayRefresh, .after = after});
    const std::vector<std::uint8_t>& newPlane = Plane(hw::DisplayPlane::kNew);
    const std::vector<std::uint8_t>& oldPlane = Plane(hw::DisplayPlane::kOld);
    newAtGray.push_back(newPlane);
    oldAtGray.push_back(oldPlane);
    const std::size_t rowBytes = size.RowBytes();
    for (std::size_t y = 0; y < size.height; ++y) {
      for (std::size_t x = 0; x < size.width; ++x) {
        const std::size_t byte = (y * rowBytes) + (x / 8);
        const unsigned bit = 0x80U >> (x % 8);
        if ((oldPlane[byte] & bit) != 0) {
          std::uint8_t& level = shownLevels[(y * size.width) + x];
          level = static_cast<std::uint8_t>(std::min(3U, level + ((newPlane[byte] & bit) != 0 ? 1U : 2U)));
        }
      }
    }
    if (keeping == hw::PlaneKeeping::kCopying) {
      Plane(hw::DisplayPlane::kOld) = Plane(hw::DisplayPlane::kNew);
    }
    powered = after == hw::AfterRefresh::kStayPowered;
    if (!powered && keeping == hw::PlaneKeeping::kSwapping) {
      newIs = 0;
    }
    busy = true;
    return true;
  }

  bool Busy() noexcept override { return busy; }
  bool Failed() const noexcept override { return failed; }

  [[nodiscard]] bool PowerOff() noexcept override {
    if (!started || busy) {
      ++refused;
      return false;
    }
    calls.push_back({.op = Op::kPowerOff});
    busy = powered;  // Switching off takes time; with nothing to switch off, it takes none.
    if (powered && keeping == hw::PlaneKeeping::kSwapping) {
      newIs = 0;
    }
    powered = false;
    return true;
  }

  [[nodiscard]] bool Sleep() noexcept override {
    if (busy) {
      ++refused;
      return false;
    }
    calls.push_back({.op = Op::kSleep});
    if (failSleep) {
      return false;
    }
    started = false;
    powered = false;
    return true;
  }

  void Stop() noexcept override {
    if (!started) {
      return;
    }
    calls.push_back({.op = Op::kStop});
    // A reset ends whatever the controller was doing, with the voltages off.
    busy = false;
    started = false;
    powered = false;
  }

  // The level shown at a pixel of the panel.
  std::uint8_t LevelAt(std::size_t x, std::size_t y) const { return shownLevels[(y * size.width) + x]; }

  // The memory of the plane that has that role now.
  std::vector<std::uint8_t>& Plane(hw::DisplayPlane plane) noexcept {
    return memory[plane == hw::DisplayPlane::kNew ? newIs : 1 - newIs];
  }

  std::size_t Count(Op op) const {
    std::size_t count = 0;
    for (const Call& call : calls) {
      count += call.op == op ? 1 : 0;
    }
    return count;
  }

  core::DisplaySize size{.width = 800, .height = 480};
  bool present = false;
  core::PanelTurn turn = core::PanelTurn::kNone;  // How the panel is turned for reading.
  std::uint32_t levels = 2;                       // Set before Resize(); 4 allows the gray pass.
  // How it keeps its planes: swapping as the X4's does, or copying as the
  // X3's does (core/display.h).
  hw::PlaneKeeping keeping = hw::PlaneKeeping::kSwapping;
  bool started = false;
  bool powered = false;  // The drive voltages are on.
  bool busy = false;
  bool failed = false;
  bool failSleep = false;
  bool failWrites = false;
  // The controller acts on no command to refresh, and its driver reports that.
  bool beginsNoRefresh = false;
  bool readable = true;  // ReadRows() works.
  int reads = 0;         // Bands read back.
  int refused = 0;
  std::vector<Call> calls;
  std::array<std::vector<std::uint8_t>, 2> memory;      // The controller's two memories,
  std::size_t newIs = 0;                                // and which of them is the new-image plane.
  std::vector<std::uint8_t> shown;                      // What the panel shows.
  std::vector<std::vector<std::uint8_t>> oldAtRefresh;  // The old-image plane at each refresh.
  std::vector<std::uint8_t> shownLevels;                // One byte per pixel, from 0 for black.
  std::vector<std::vector<std::uint8_t>> newAtGray;     // The planes at each gray pass.
  std::vector<std::vector<std::uint8_t>> oldAtGray;

 private:
  // Sets the levels of the pixels of byte `i` that `driven` marks to black or
  // white, as `rows` holds them.
  void ShowLevels(std::size_t i, std::uint8_t rows, std::uint8_t driven) {
    const std::size_t rowBytes = size.RowBytes();
    const std::size_t y = i / rowBytes;
    for (unsigned bit = 0; bit < 8; ++bit) {
      const std::size_t x = ((i % rowBytes) * 8) + bit;
      const unsigned mask = 0x80U >> bit;
      if (x < size.width && (driven & mask) != 0) {
        shownLevels[(y * size.width) + x] = (rows & mask) != 0 ? static_cast<std::uint8_t>(levels - 1) : 0;
      }
    }
  }
};

}  // namespace bn::test
