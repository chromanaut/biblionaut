#include "parts/point_touch.h"

#include <driver/i2c_master.h>
#include <esp_err.h>

#include <array>
#include <cstddef>
#include <cstdint>

#include "esp32/bring_up.h"
#include "hw/touch_contact.h"

namespace bn::hw {

namespace {

constexpr std::uint8_t kReport = 0x02;
constexpr std::size_t kReportBytes = 5;
// A point's event: 1 is a lift.
constexpr unsigned kLifted = 1;

}  // namespace

bool PointTouch::Start(i2c_master_bus_handle_t bus, std::uint8_t address) noexcept {
  if (device_ != nullptr) {
    return true;
  }
  return bus != nullptr && AddI2cPart(bus, address, device_);
}

void PointTouch::Stop() noexcept {
  if (device_ != nullptr) {
    i2c_master_bus_rm_device(device_);
    device_ = nullptr;
  }
}

bool PointTouch::ReadRegister(std::uint8_t reg, std::uint8_t* bytes, std::size_t count) noexcept {
  return device_ != nullptr &&
         i2c_master_transmit_receive(device_, &reg, 1, bytes, count, kBoardI2cTimeoutMs) == ESP_OK;
}

TouchReading PointTouch::Read(std::uint16_t& x, std::uint16_t& y) noexcept {
  std::array<std::uint8_t, kReportBytes> report{};
  if (!ReadRegister(kReport, report.data(), report.size())) {
    return TouchReading::kNoAnswer;
  }
  const unsigned points = unsigned{report[0]} & 0x0FU;
  const unsigned event = unsigned{report[1]} >> 6U;
  if (points == 0 || points > 2 || event == kLifted) {
    return TouchReading::kUp;
  }
  x = static_cast<std::uint16_t>(((unsigned{report[1]} & 0x0FU) << 8U) | unsigned{report[2]});
  y = static_cast<std::uint16_t>(((unsigned{report[3]} & 0x0FU) << 8U) | unsigned{report[4]});
  return TouchReading::kDown;
}

}  // namespace bn::hw
