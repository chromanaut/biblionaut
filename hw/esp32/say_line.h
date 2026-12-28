#pragma once

namespace bn::hw {

// Logs one line, formatted as printf() does and cut to core::kMaxTextLength
// bytes, from any task. `format` has no line ending.
//
// Once the application has started its diagnostic stream
// (core/trace_stream.h), the line goes out as a text frame of that stream, in
// one write, so it cannot land inside a frame that the loop is sending. The
// ROM's printf can, because it writes to the USB unit past the driver that
// the stream uses, and it also waits for the host. Until the stream starts,
// the line goes to the console through the ROM's printf, with a board's
// startup report.
//
// It never waits for the host in the stream. Returns false if the port had no
// room for the line, which is then lost.
bool SayLine(const char* format, ...) noexcept __attribute__((format(printf, 1, 2)));

}  // namespace bn::hw
