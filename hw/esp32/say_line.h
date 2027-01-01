#pragma once

namespace bn::hw {

// Logs one line from any task. It formats the line as printf() does, and cuts
// it to core::kMaxTextLength bytes. End `format` without a newline.
//
// Once the application has started its diagnostic stream (core/trace_stream.h),
// SayLine() sends the line as a text frame of the stream, in one write, and
// does not wait for the host. Returns false if the port had no room for the
// line, which is then lost. Before that, it prints the line with the ROM's
// printf.
//
// Do not use the ROM's printf once the stream has started. It bypasses the
// stream's driver, so its text can land inside another frame, and it waits for
// the host.
bool SayLine(const char* format, ...) noexcept __attribute__((format(printf, 1, 2)));

}  // namespace bn::hw
