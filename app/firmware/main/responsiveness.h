#pragma once

#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>

#include "checks/timed_input.h"
#include "reader/app.h"
#include "reader/shell.h"

namespace bn::firmware {

// Test firmware only. The timer owns input generation, the main task owns
// the scenario, the reader and all trace output.
class Responsiveness {
 public:
  bool Prepare() noexcept;
  core::Input& Input() noexcept { return input_; }
  bool Attach(reader::App& app, reader::Shell* shell) noexcept;
  bool ApplyPressure(reader::App& app) noexcept;
  bool Finished(reader::App& app) noexcept;

 private:
  static void Sample(void* argument) noexcept;
  bool Arm(std::string_view buttons, std::uint32_t delayUs, std::uint32_t intervalUs = 40'000) noexcept;

  enum class Phase : std::uint8_t { kCover, kText, kReady, kSequence, kFollow, kResult };
  Phase phase_ = Phase::kCover;
  checks::TimedInput input_;
  esp_timer_handle_t timer_ = nullptr;
  TaskHandle_t loop_ = nullptr;
  reader::Shell* shell_ = nullptr;
  std::string_view scenario_;
  std::string_view sequence_;
  std::uint32_t delayUs_ = 0;
  bool sixPages_ = false;
  bool waiting_ = false;
  bool cold_ = false;
  bool pressure_ = false;
  enum class Layout : std::uint8_t { kNormal, kAfterFrame, kAfterRefresh };
  Layout layout_ = Layout::kNormal;
  static constexpr std::size_t kHeld = 24;
  std::array<std::unique_ptr<std::uint8_t[]>, kHeld> held_;
  std::uint64_t started_ = 0;
  std::size_t before_ = 0;
};

}  // namespace bn::firmware
