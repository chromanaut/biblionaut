#include <driver/usb_serial_jtag.h>
#include <esp_err.h>

#include "hw/platform.h"

namespace bn::hw {

namespace {

// Large enough for several of the largest frames, so that a burst of trace fits
// before the host reads it.
constexpr std::uint32_t kTxBufferSize = 2048;
constexpr std::uint32_t kRxBufferSize = 256;

// The chip's built-in USB Serial/JTAG port, through ESP-IDF's driver.
class UsbSerial final : public core::ByteSink {
 public:
  UsbSerial() noexcept {
    if (usb_serial_jtag_is_driver_installed()) {
      ready_ = true;
      return;
    }
    usb_serial_jtag_driver_config_t config = {};
    config.tx_buffer_size = kTxBufferSize;
    config.rx_buffer_size = kRxBufferSize;
    ready_ = usb_serial_jtag_driver_install(&config) == ESP_OK;
  }

  // The driver copies either all the bytes into its transmit buffer or none.
  // With a timeout of zero, it rejects the write if the buffer is full, which
  // also happens when no host reads.
  [[nodiscard]] bool Write(std::span<const std::uint8_t> bytes) noexcept override {
    if (!ready_) {
      return false;
    }
    if (bytes.empty()) {
      return true;
    }
    const int written = usb_serial_jtag_write_bytes(bytes.data(), bytes.size(), 0);
    return written == static_cast<int>(bytes.size());
  }

 private:
  bool ready_ = false;
};

}  // namespace

core::ByteSink& SystemSerial() noexcept {
  static UsbSerial instance;
  return instance;
}

}  // namespace bn::hw
