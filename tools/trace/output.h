#pragma once

#include <iosfwd>
#include <string>
#include <vector>

#include "trace/decoder.h"

namespace bn::trace_tool {

// Returns an event as text without a line ending: several lines for a crash
// report, and one line for any other event.
std::string FormatEvent(const Event& event);

// Returns whether a program for `arch` can run code at `address`. A value on
// the stack that passes this check may be a return address.
bool IsCodeAddress(core::CrashArch arch, std::uint32_t address) noexcept;

// Returns the address to which `value`, found on the stack, would return, or 0
// if it cannot be a return address. On the ESP32-S3, a windowed call replaces
// the top two bits of its return address with the size of the call. This
// function restores them (0x8200c373 becomes 0x4200c373).
std::uint32_t ReturnAddressOf(core::CrashArch arch, std::uint32_t value) noexcept;

// Collects events and writes them as a Chrome trace-event JSON file, which
// ui.perfetto.dev and chrome://tracing show as a timeline:
//
// - Each boot of the device is a process, and each task a thread.
// - Spans are slices, and instants are markers.
// - Log lines and plain console text are markers on separate tracks.
// - Each counter and gauge is a counter track.
class PerfettoWriter {
 public:
  void Add(const Event& event) { events_.push_back(event); }
  void Write(std::ostream& out) const;

 private:
  std::vector<Event> events_;
};

// Escapes text for a JSON string.
std::string JsonEscape(std::string_view text);

}  // namespace bn::trace_tool
