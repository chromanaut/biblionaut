#include "parts/tca9555.h"

#include <driver/i2c_master.h>
#include <esp_err.h>
#include <esp_rom_sys.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <array>
#include <cstddef>
#include <cstdint>

#include "esp32/bring_up.h"

namespace bn::hw {

namespace {

// The first register of each pair (tca9555.h).
constexpr std::uint8_t kInputs = 0x00;
constexpr std::uint8_t kOutputs = 0x02;
constexpr std::uint8_t kConfiguration = 0x06;

// How many times RestorePort() tries to write a port back.
constexpr int kRestoreTries = 3;

// The register of port `port` in the pair that starts at `first`.
constexpr std::uint8_t Register(std::uint8_t first, unsigned port) noexcept {
  return static_cast<std::uint8_t>(first + (port & 1U));
}

}  // namespace

Tca9555::Held::Held(Tca9555& expander) noexcept : expander_(expander) {
  static_cast<void>(xSemaphoreTake(expander_.lock_, portMAX_DELAY));
}

Tca9555::Held::~Held() { static_cast<void>(xSemaphoreGive(expander_.lock_)); }

bool Tca9555::Answers(i2c_master_bus_handle_t bus, std::uint8_t address) noexcept {
  std::array<std::uint8_t, 2> configuration{};
  return ReadI2cPart(bus, address, kConfiguration, configuration.data(), configuration.size());
}

bool Tca9555::Start(i2c_master_bus_handle_t bus, std::uint8_t address) noexcept {
  if (device_ != nullptr) {
    return true;
  }
  if (lock_ == nullptr) {
    lock_ = xSemaphoreCreateMutexStatic(&lockBuffer_);
  }
  if (lock_ == nullptr) {
    return false;
  }
  address_ = address;
  return AddI2cPart(bus, address, device_);
}

bool Tca9555::ReadRegisters(std::uint8_t reg, std::uint8_t* out, std::size_t count) noexcept {
  return device_ != nullptr && i2c_master_transmit_receive(device_, &reg, 1, out, count, kBoardI2cTimeoutMs) == ESP_OK;
}

bool Tca9555::WriteRegister(std::uint8_t reg, std::uint8_t value) noexcept {
  const std::array<std::uint8_t, 2> bytes = {reg, value};
  return device_ != nullptr && i2c_master_transmit(device_, bytes.data(), bytes.size(), kBoardI2cTimeoutMs) == ESP_OK;
}

bool Tca9555::Read(Registers& registers) noexcept {
  for (std::size_t pair = 0; pair < registers.size(); pair += 2) {
    if (!ReadRegisters(static_cast<std::uint8_t>(kInputs + pair), &registers[pair], 2)) {
      return false;
    }
  }
  return true;
}

bool Tca9555::Inputs(std::uint16_t& inputs) noexcept {
  std::array<std::uint8_t, 2> ports{};
  if (!ReadRegisters(kInputs, ports.data(), ports.size())) {
    return false;
  }
  inputs = static_cast<std::uint16_t>(unsigned{ports[0]} | (unsigned{ports[1]} << 8U));
  return true;
}

bool Tca9555::Inputs(unsigned port, std::uint8_t& inputs) noexcept {
  return ReadRegisters(Register(kInputs, port), &inputs, 1);
}

bool Tca9555::ReadPort(const Held& /*held*/, unsigned port, PortLines& lines) noexcept {
  return ReadRegisters(Register(kOutputs, port), &lines.outputs, 1) &&
         ReadRegisters(Register(kConfiguration, port), &lines.configuration, 1);
}

bool Tca9555::SetPort(const Held& held, unsigned port, unsigned mask, unsigned levels) noexcept {
  PortLines lines;
  if (!ReadPort(held, port, lines)) {
    return false;
  }
  const unsigned wanted = (unsigned{lines.outputs} & ~mask) | (levels & mask);
  return WriteRegister(Register(kOutputs, port), static_cast<std::uint8_t>(wanted)) &&
         ((unsigned{lines.configuration} & mask) == 0 ||
          WriteRegister(Register(kConfiguration, port),
                        static_cast<std::uint8_t>(unsigned{lines.configuration} & ~mask)));
}

bool Tca9555::RestorePort(const Held& held, unsigned port, PortLines lines) noexcept {
  for (int tried = 0; tried < kRestoreTries; ++tried) {
    PortLines now;
    if (WriteRegister(Register(kConfiguration, port), lines.configuration) &&
        WriteRegister(Register(kOutputs, port), lines.outputs) && ReadPort(held, port, now) &&
        now.outputs == lines.outputs && now.configuration == lines.configuration) {
      return true;
    }
  }
  return false;
}

bool Tca9555::Set(unsigned port, unsigned mask, unsigned levels) noexcept {
  if (device_ == nullptr) {
    return false;
  }
  const Held held(*this);
  return SetPort(held, port, mask, levels);
}

void Tca9555::Pulse(unsigned port, unsigned mask, int count, std::uint32_t halfMs) noexcept {
  for (int pulse = 0; pulse < count; ++pulse) {
    (void)Set(port, mask, mask);
    vTaskDelay(pdMS_TO_TICKS(halfMs));
    (void)Set(port, mask, 0);
    vTaskDelay(pdMS_TO_TICKS(halfMs));
  }
}

void Tca9555::Say(const char* board, const char* when, const Registers& registers) const noexcept {
  esp_rom_printf(
      "%s: expander at 0x%02X, %s: inputs %02X %02X, outputs %02X %02X, polarity %02X %02X, configuration %02X %02X\n",
      board, address_, when, registers[0], registers[1], registers[2], registers[3], registers[4], registers[5],
      registers[6], registers[7]);
}

}  // namespace bn::hw
