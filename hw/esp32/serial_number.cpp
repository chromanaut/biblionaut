#include <esp_efuse.h>
#include <esp_efuse_table.h>
#include <esp_err.h>

#include <array>
#include <cstdint>
#include <cstdio>

#include "hw/platform.h"

namespace bn::hw {

namespace {

// Six bytes in hexadecimal with colons between them, and the end of the string.
using SerialText = std::array<char, 18>;

SerialText ReadSerialNumber() noexcept {
  SerialText text{};
  std::array<std::uint8_t, 6> mac{};
  // esp_read_mac() reads the same fuses, but would add 1 KB of code and a table
  // in RAM. esp_efuse_mac_get_default() writes eight bytes on some chips, such
  // as the ESP32-S31.
  if (esp_efuse_read_field_blob(ESP_EFUSE_MAC, mac.data(), mac.size() * 8) == ESP_OK) {
    std::snprintf(text.data(), text.size(), "%02X:%02X:%02X:%02X:%02X:%02X", unsigned{mac[0]}, unsigned{mac[1]},
                  unsigned{mac[2]}, unsigned{mac[3]}, unsigned{mac[4]}, unsigned{mac[5]});
  }
  return text;
}

}  // namespace

const char* SerialNumber() noexcept {
  static const SerialText kText = ReadSerialNumber();
  return kText.data();
}

}  // namespace bn::hw
