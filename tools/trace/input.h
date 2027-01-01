#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bn::trace_tool {

// Returns the serial ports that could belong to a device that runs Biblionaut,
// sorted. These are devices of the USB class of the ESP32-C3's own USB port
// (CDC ACM). On macOS and Linux, they are the paths that match
// SerialDevicePatterns(). On Windows, they are the COM ports that use Windows'
// driver for that class (usbser), such as "COM5".
std::vector<std::string> FindSerialDevices();

#ifndef _WIN32
// Returns the patterns of the paths of USB serial devices: /dev/cu.usbmodem* on
// macOS, and /dev/ttyACM* on Linux.
std::span<const std::string_view> SerialDevicePatterns() noexcept;

// Returns the paths that match any of `patterns` (shell wildcards), sorted.
std::vector<std::string> FindDevices(std::span<const std::string_view> patterns);
#endif

// Chooses the device to read if the user named none. Returns an empty string
// and sets `error` unless there is exactly one candidate.
std::string ChooseDevice(const std::vector<std::string>& candidates, std::string& error);

// The source of the stream: a capture file, standard input, or a serial device,
// such as /dev/cu.usbmodem101 or COM5. It switches a serial device to raw mode,
// so that every byte arrives unchanged. input_posix.cpp implements it on macOS
// and Linux, and input_windows.cpp on Windows.
class Input {
 public:
  Input();
  ~Input();

  Input(const Input&) = delete;
  Input& operator=(const Input&) = delete;

  // Opens `path`, or standard input for "-". Returns false and sets `error` if
  // it cannot.
  bool Open(const std::string& path, std::string& error);

  // Returns whether the source is a serial device or another terminal, which
  // has no end.
  bool IsLive() const noexcept { return live_; }

  // Restarts the device on a serial line by pulsing its reset line. Returns
  // false if it cannot drive the line's control signals. The bytes that the
  // device had buffered before the restart arrive first (BootFilter).
  bool ResetDevice();

  enum class Result : std::uint8_t {
    kData,     // Read() stored `count` bytes.
    kTimeout,  // Nothing arrived within the time allowed.
    kEnd,      // The input has ended or failed.
  };

  // Waits up to `timeoutMs` for bytes, and reads those that are available.
  Result Read(std::span<std::uint8_t> buffer, int timeoutMs, std::size_t& count);

 private:
  struct Source;  // Each operating system has its own definition.
  std::unique_ptr<Source> source_;
  bool live_ = false;
};

}  // namespace bn::trace_tool
