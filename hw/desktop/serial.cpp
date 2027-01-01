#include <cstdio>
#include <cstdlib>

#include "hw/platform.h"

namespace bn::hw {

namespace {

// Replaces the device's USB serial line: writes everything to the file that
// BN_SERIAL_OUT names, so that the tools that decode a device's capture can
// also decode a desktop run.
class FileSerial final : public core::ByteSink {
 public:
  FileSerial() noexcept {
    const char* path = std::getenv("BN_SERIAL_OUT");
    if (path != nullptr && *path != '\0') {
      file_ = std::fopen(path, "wb");
      if (file_ == nullptr) {
        std::fprintf(stderr,
                     "warning: cannot open BN_SERIAL_OUT file '%s', so the desktop discards the serial output\n", path);
      }
    }
  }

  FileSerial(const FileSerial&) = delete;
  FileSerial& operator=(const FileSerial&) = delete;

  ~FileSerial() {
    if (file_ != nullptr) {
      std::fclose(file_);
    }
  }

  [[nodiscard]] bool Write(std::span<const std::uint8_t> bytes) noexcept override {
    if (file_ == nullptr || bytes.empty()) {
      return true;  // Discard it, like a serial line without a listener.
    }
    const bool written = std::fwrite(bytes.data(), 1, bytes.size(), file_) == bytes.size();
    std::fflush(file_);
    return written;
  }

 private:
  std::FILE* file_ = nullptr;
};

}  // namespace

core::ByteSink& SystemSerial() noexcept {
  static FileSerial instance;
  return instance;
}

}  // namespace bn::hw
