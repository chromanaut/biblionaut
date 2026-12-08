#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bn::trace_tool {

// The USB serial devices that a device could be attached as, sorted. They
// are of the kind that the ESP32-C3's own USB port is (CDC ACM): on macOS
// and Linux, the paths that match SerialDevicePatterns(); on Windows, the
// COM ports that use Windows' own driver for that kind (usbser), as "COM5".
std::vector<std::string> FindSerialDevices();

#ifndef _WIN32
// Where USB serial devices appear: /dev/cu.usbmodem* on macOS, /dev/ttyACM*
// on Linux.
std::span<const std::string_view> SerialDevicePatterns() noexcept;

// The paths matching any of `patterns` (shell wildcards), sorted.
std::vector<std::string> FindDevices(std::span<const std::string_view> patterns);
#endif

// Chooses the device to read when the user named none: the only candidate.
// Returns an empty string and sets `error` if there is none or more than one.
std::string ChooseDevice(const std::vector<std::string>& candidates, std::string& error);

// Where the stream's bytes come from: a capture file, standard input, or a
// serial device such as /dev/cu.usbmodem101, or COM5 on Windows. A serial
// device is switched to raw mode so that every byte arrives unchanged.
// input_posix.cpp reads them on macOS and Linux, input_windows.cpp on
// Windows.
class Input {
 public:
  Input();
  ~Input();

  Input(const Input&) = delete;
  Input& operator=(const Input&) = delete;

  // Opens `path`; "-" means standard input. Returns false and sets `error`
  // if it cannot.
  bool Open(const std::string& path, std::string& error);

  // True for a serial device or other terminal: a source that has no end and
  // is read until the user stops.
  bool IsLive() const noexcept { return live_; }

  // Restarts the device on the other end of a serial line by pulsing its
  // reset line. Returns false if the line's control signals cannot be
  // driven, in which case nothing was done. Whatever the device still had
  // to send from before the restart arrives first; see BootFilter.
  bool ResetDevice();

  enum class Result : std::uint8_t {
    kData,     // `count` bytes were read.
    kTimeout,  // Nothing arrived within the time allowed.
    kEnd,      // The input has ended or failed.
  };

  // Waits up to `timeoutMs` for bytes and reads what is available.
  Result Read(std::span<std::uint8_t> buffer, int timeoutMs, std::size_t& count);

 private:
  struct Source;  // Each operating system defines its own.
  std::unique_ptr<Source> source_;
  bool live_ = false;
};

}  // namespace bn::trace_tool
