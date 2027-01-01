#pragma once

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "app/app.h"
#include "core/byte_map.h"
#include "core/endian.h"
#include "core/frame.h"
#include "core/haptics.h"
#include "core/job.h"
#include "core/light.h"
#include "core/start.h"
#include "core/trace_stream.h"
#include "crash_fakes.h"
#include "display_fakes.h"
#include "hw/plane_panel.h"
#include "input_fakes.h"
#include "memory_fakes.h"
#include "power_fakes.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "trace_fakes.h"

namespace bn::test {

// The application, over a fake of everything that it needs from a device. Also
// reads the stream that the application sends. `panel` is hw::PlanePanel over a
// fake controller, so a test that includes this header must link the hardware
// layer.
struct AppFixture {
  AppFixture() = default;
  explicit AppFixture(core::JobExecutor& executor) : jobs(&executor) {}
  explicit AppFixture(core::Light& lamp) : light(&lamp) {}
  explicit AppFixture(core::Haptics& motor) : haptics(&motor) {}
  // Simulates a device whose heap allocates `psram` bytes of PSRAM for an
  // ordinary request. `buttons` is whether it has a row of buttons below the
  // page.
  explicit AppFixture(std::size_t psram, bool buttons = false) : heapPsramBytes(psram), buttonRow(buttons) {}

  static constexpr const char* kDeviceName = "Test device";
  static constexpr const char* kSerialNumber = "00:00:5E:00:53:01";
  std::size_t heapPsramBytes = 0;  // None, as on an X4.
  bool buttonRow = false;
  core::Light* light = nullptr;
  core::Haptics* haptics = nullptr;
  core::JobExecutor* jobs = nullptr;
  test::FakeClock clock;
  test::FakeSync sync;
  test::FakeSink sink;
  test::FakeMemoryProbe memory;
  test::FakeCrashStore crash;
  test::FakeDisplay display;  // Absent unless a test sets `present`.
  hw::PlanePanel panel{display, clock};
  test::FakeInput input;
  test::FakeStorage storage;  // A card with nothing on it.
  core::MemoryByteMap fonts;  // No fonts image unless a test provides one.
  test::FakePower power;      // Cannot sleep unless a test sets `canSleep`.
  reader::App app{reader::Services{.clock = clock,
                                   .traceSync = sync,
                                   .serial = sink,
                                   .memory = memory,
                                   .crash = crash,
                                   .display = panel,
                                   .input = input,
                                   .storage = storage,
                                   .fonts = fonts,
                                   .power = power,
                                   .light = light,
                                   .haptics = haptics,
                                   .jobs = jobs,
                                   .buttonRow = buttonRow,
                                   .deviceName = kDeviceName,
                                   .serialNumber = kSerialNumber,
                                   .startCause = core::StartCause::kWatchdog,
                                   .heapPsramBytes = heapPsramBytes}};

  // Returns the bytes of every crash frame sent so far, joined. Checks that
  // each piece begins where the previous piece ends.
  std::vector<std::uint8_t> CrashBytes() const {
    std::vector<std::uint8_t> joined;
    for (const StreamItem& item : ItemsOfType(core::FrameType::kCrash)) {
      const std::span<const std::uint8_t> payload(item.payload);
      EXPECT_GT(payload.size(), 4u);
      if (payload.size() <= 4) {
        continue;
      }
      EXPECT_EQ(core::LoadLe16(payload.subspan(0).first<2>()), joined.size());
      joined.insert(joined.end(), payload.begin() + 4, payload.end());
    }
    return joined;
  }

  // Returns the text of every metrics frame sent so far, joined with spaces.
  std::string Metrics() const {
    std::string all;
    for (const StreamItem& item : ItemsOfType(core::FrameType::kMetrics)) {
      all += (all.empty() ? "" : " ") + item.Text();
    }
    return all;
  }

  std::vector<StreamItem> Items() const { return test::ParseStream(sink.received); }

  // Returns every line of text sent so far that begins with `prefix`.
  std::vector<std::string> Texts(std::string_view prefix) const {
    std::vector<std::string> found;
    for (const StreamItem& item : ItemsOfType(core::FrameType::kText)) {
      if (std::string text = item.Text(); text.starts_with(prefix)) {
        found.push_back(std::move(text));
      }
    }
    return found;
  }

  std::vector<StreamItem> ItemsOfType(core::FrameType type) const {
    std::vector<StreamItem> matching;
    for (StreamItem& item : Items()) {
      if (item.isFrame && item.type == type) {
        matching.push_back(std::move(item));
      }
    }
    return matching;
  }

  // Returns the ID and the argument of every trace record sent so far.
  std::vector<std::pair<std::uint16_t, std::uint32_t>> TraceRecords() const {
    std::vector<std::pair<std::uint16_t, std::uint32_t>> records;
    for (const StreamItem& item : ItemsOfType(core::FrameType::kTrace)) {
      const std::span<const std::uint8_t> payload(item.payload);
      for (std::size_t at = 4; at + core::kWireRecordSize <= payload.size(); at += core::kWireRecordSize) {
        records.emplace_back(core::LoadLe16(payload.subspan(at + 12).first<2>()),
                             core::LoadLe32(payload.subspan(at + 8).first<4>()));
      }
    }
    return records;
  }

  // Advances the clock in steps of `step`, and calls Tick() after each step.
  void RunFor(std::uint64_t microseconds, std::uint64_t step = 50'000) {
    for (std::uint64_t elapsed = 0; elapsed < microseconds; elapsed += step) {
      clock.now += step;
      app.Tick();
    }
  }
};

}  // namespace bn::test
