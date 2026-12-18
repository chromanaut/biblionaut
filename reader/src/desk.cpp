#include "reader/desk.h"

#include <string_view>

#include "reader/log_line.h"

namespace bn::reader {

Desk::Desk(core::Display& panelDisplay, core::Clock& clock, core::ByteMap& fontBytes) noexcept
    : display(panelDisplay),
      fontMap(fontBytes),
      setting(fonts, measure),
      panel(panelDisplay, clock, fonts),
      drawer(setting, measure) {}

bool Desk::Start(core::TraceStream& stream, std::string_view who) noexcept {
  LogLine line;
  line.Text(who);
  const draw::FontStatus status = fonts.Open(fontMap);
  if (status != draw::FontStatus::kOk) {
    line.Text(": the fonts image is not valid (").Text(draw::FontStatusName(status)).Text(").");
    stream.SendText(line.View());
    return false;
  }
  if (!panel.Start()) {
    line.Text(": the panel did not start, or the viewer cannot allocate the memory for a page");
    stream.SendText(line.View());
    return false;
  }
  return true;
}

void Desk::Release() noexcept {
  panel.Clear();
  panel.UsePictureRows(nullptr);
  panel.UseOwnPictures({});
  fonts.ReleaseFaces();
  setting.Forget();
}

}  // namespace bn::reader
