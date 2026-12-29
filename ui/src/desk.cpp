#include "ui/desk.h"

#include <algorithm>
#include <cstdint>
#include <string_view>

#include "core/log_line.h"
#include "draw/font.h"
#include "layout/reading_choices.h"

namespace bn::ui {

Desk::Desk(core::Display& panelDisplay, core::Clock& clock, core::ByteMap& fontBytes) noexcept
    : display(panelDisplay),
      fontMap(fontBytes),
      setting(fonts, measure),
      panel(panelDisplay, clock, fonts),
      drawer(setting, measure) {}

bool Desk::Start(core::TraceStream& stream, std::string_view who) noexcept {
  core::LogLine line;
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

bool Desk::ChooseFaces(std::uint16_t margin) noexcept {
  const auto within = [margin](std::int32_t side) {
    return static_cast<std::uint16_t>(std::max<std::int32_t>(side - (2 * margin), 1));
  };
  layout::ReadingChoices choices;
  choices.kind = draw::FaceRole::kSerif;
  choices.pageWidth = within(panel.PageWidth());
  choices.pageHeight = within(panel.PageHeight());
  choices.pageMargin = margin;
  if (setting.Choose(choices)) {
    return true;
  }
  choices.kind = draw::FaceRole::kSans;
  return setting.Choose(choices);
}

void Desk::Release() noexcept {
  panel.Clear();
  panel.UsePictureRows(nullptr);
  panel.UseOwnPictures({});
  fonts.ReleaseFaces();
  setting.Forget();
}

}  // namespace bn::ui
