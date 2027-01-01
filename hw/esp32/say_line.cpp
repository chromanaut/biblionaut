#include "esp32/say_line.h"

#include <esp_rom_sys.h>

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <string_view>

#include "core/trace.h"
#include "core/trace_stream.h"
#include "hw/platform.h"

namespace bn::hw {

bool SayLine(const char* format, ...) noexcept {
  std::array<char, core::kMaxTextLength + 1> line{};
  std::va_list arguments{};
  va_start(arguments, format);
  const int length = std::vsnprintf(line.data(), line.size(), format, arguments);
  va_end(arguments);
  if (length < 0) {
    return false;
  }
  // The application sets the tracer immediately before it starts the stream.
  core::Tracer* tracer = core::ActiveTracer();
  if (tracer == nullptr) {
    esp_rom_printf("%s\n", line.data());
    return true;
  }
  const std::string_view text(line.data(), std::min(static_cast<std::size_t>(length), core::kMaxTextLength));
  return core::SendTextLine(SystemSerial(), tracer->Now(), text);
}

}  // namespace bn::hw
