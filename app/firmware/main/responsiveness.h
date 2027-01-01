#pragma once

#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>

#include "app/app.h"
#include "app/screen_switcher.h"
#include "checks/timed_input.h"

namespace bn::firmware {

// The responsiveness workload: opens a sample book, presses buttons as the
// computer requests, and reports when it is done (docs/x4-responsiveness.md, What
// runs on the device). If a function returns false, except Finished(), do not
// continue with the workload.
//
// The timer's task calls Sample(), which delivers the presses on time even during
// a long turn of the loop. The loop's task calls everything else.
class Responsiveness {
 public:
  // Reads the request from the computer, and prepares the card for it. Call it
  // before the application exists.
  bool Prepare() noexcept;
  // The input to give the application in place of the buttons.
  core::Input& Input() noexcept { return input_; }
  // Opens the sample book in `switcher`, and starts the timer.
  bool Attach(reader::App& app, reader::ScreenSwitcher* switcher) noexcept;
  // Fills the heap with small blocks if the request includes `pressure`. Call it
  // after App::Start().
  bool ApplyPressure(reader::App& app) noexcept;
  // Runs the next step of the scenario. Call it after each turn of the loop.
  // Returns true once the workload has finished or failed.
  bool Finished(reader::App& app) noexcept;

 private:
  static void Sample(void* argument) noexcept;
  bool Arm(std::string_view buttons, std::uint32_t delayUs, std::uint32_t intervalUs = 40'000) noexcept;

  enum class Phase : std::uint8_t { kCover, kText, kReady, kSequence, kFollow, kResult };
  Phase phase_ = Phase::kCover;
  checks::TimedInput input_;
  esp_timer_handle_t timer_ = nullptr;
  TaskHandle_t loop_ = nullptr;
  reader::ScreenSwitcher* switcher_ = nullptr;
  std::string_view scenario_;
  std::string_view sequence_;
  std::uint32_t delayUs_ = 0;
  unsigned textPages_ = 0;
  bool waiting_ = false;
  bool cold_ = false;
  bool pressure_ = false;
  static constexpr std::size_t kHeld = 24;
  std::array<std::unique_ptr<std::uint8_t[]>, kHeld> held_;
  std::uint64_t started_ = 0;
  std::size_t before_ = 0;
};

}  // namespace bn::firmware
