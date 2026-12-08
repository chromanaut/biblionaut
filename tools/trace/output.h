#pragma once

#include <iosfwd>
#include <string>
#include <vector>

#include "trace/decoder.h"

namespace bn::trace_tool {

// Readable text for an event, without a line ending: one line, except for a
// crash report, which is several.
std::string FormatEvent(const Event& event);

// Whether `address` is somewhere a program for `arch` can run from, which
// makes a value found on the stack a possible return address.
bool IsCodeAddress(core::CrashArch arch, std::uint32_t address) noexcept;

// The address a value found on the stack would return to, if it could be a
// return address, and 0 if not. On the ESP32-S3, a call through the register
// window stores the size of the call in the top two bits of the address it
// returns to, in place of the address's own top bits. For such a value, the
// function returns the address with the code's top bits (0x8200c373 becomes
// 0x4200c373).
std::uint32_t ReturnAddressOf(core::CrashArch arch, std::uint32_t value) noexcept;

// Collects events and writes them as a Chrome trace-event JSON file, which
// ui.perfetto.dev and chrome://tracing open as a timeline.
//
//   - each boot of the device is a process, each task a thread;
//   - spans are slices, instants are markers;
//   - log lines and plain console text are markers on their own tracks;
//   - each counter and gauge is a counter track.
class PerfettoWriter {
 public:
  void Add(const Event& event) { events_.push_back(event); }
  void Write(std::ostream& out) const;

 private:
  std::vector<Event> events_;
};

// Escapes text for use inside a JSON string.
std::string JsonEscape(std::string_view text);

}  // namespace bn::trace_tool
