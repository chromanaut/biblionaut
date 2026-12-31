#include "reader/text_choices.h"

#include <algorithm>
#include <cstdint>

#include "core/log_line.h"
#include "settings/reader_settings.h"

namespace bn::reader {

TextChoices::TextChoices(ui::Desk& desk, SettingsSession& settings, PageChrome& chrome, core::TraceStream& stream,
                         std::uint16_t margin) noexcept
    : desk_(desk), settings_(settings), chrome_(chrome), stream_(stream), defaultMargin_(margin) {
  choices_.justification = layout::Justification::kRagged;
  choices_.pageMargin = margin;
}

void TextChoices::Reset() noexcept {
  choices_.kind = draw::FaceRole::kSerif;
  choices_.size = kFirstSize;
  choices_.pageMargin = defaultMargin_;
}

void TextChoices::Give(layout::Justification justification) noexcept {
  choices_.justification = justification;
  settings_.GiveJustification(justification);
}

bool TextChoices::UseSaved() noexcept {
  settings_.ApplyText(choices_, MostMargin());
  choices_.family = desk_.setting.Catalog().Preferred(choices_.kind, settings_.SavedFamily()).number;
  if (Apply()) {
    return true;
  }
  choices_.family = 0;
  choices_.kind = choices_.kind == draw::FaceRole::kSerif ? draw::FaceRole::kSans : draw::FaceRole::kSerif;
  return Apply();
}

bool TextChoices::Apply() noexcept {
  const std::int32_t panelHeight = desk_.panel.PageHeight();
  const std::int32_t width = desk_.panel.PageWidth() - (2 * Margin());
  const std::int32_t height = panelHeight - (2 * Margin());
  choices_.pageWidth = static_cast<std::uint16_t>(std::max<std::int32_t>(width, 1));
  choices_.pageHeight = static_cast<std::uint16_t>(std::max<std::int32_t>(height, 1));
  if (!desk_.setting.Choose(choices_)) {
    return false;
  }
  // The lines above and below the text are in the faces just chosen.
  const std::int32_t room = chrome_.TakeRoom(height, panelHeight);
  choices_.pageHeight = static_cast<std::uint16_t>(std::max<std::int32_t>(height - (2 * room), 1));
  return desk_.setting.Choose(choices_);
}

TextChoices::Change TextChoices::ChooseSize(std::uint16_t size) noexcept {
  choices_.size = size;
  const Change change = size == desk_.setting.Size() ? Change::kNone : ChooseFaces();
  settings_.ChooseSize(size);
  return change;
}

TextChoices::Change TextChoices::ChooseMargin(std::uint16_t margin) noexcept {
  settings_.ChooseMargin(margin);
  if (margin == Margin()) {
    return Change::kNone;
  }
  choices_.pageMargin = margin;
  return ChooseFaces();
}

TextChoices::Change TextChoices::ChooseFamily(draw::FamilyId family) noexcept {
  const draw::FamilyId was = desk_.setting.Family();
  choices_.kind = family.kind;
  choices_.family = family.number;
  const Change change = family == was ? Change::kNone : ChooseFaces();
  if (change == Change::kRefused) {
    choices_.kind = was.kind;
    choices_.family = was.number;
    static_cast<void>(Apply());
    stream_.SendText("book: the fonts image lacks the selected family");
    return change;
  }
  settings_.ChooseFamily();
  return change;
}

TextChoices::Change TextChoices::ChooseJustification(layout::Justification justification) noexcept {
  settings_.ChooseJustification();
  if (justification == choices_.justification) {
    return Change::kNone;
  }
  // The faces stay the same, so the image keeps those it holds.
  choices_.justification = justification;
  static_cast<void>(Apply());
  core::LogLine line;
  line.Text("book: lines justified: ").Text(layout::JustificationName(justification));
  stream_.SendText(line.View());
  return Change::kLayout;
}

TextChoices::Change TextChoices::ChooseFaces() noexcept {
  // Every face held is of the previous size or typeface. A page set in a
  // runtime face can still have glyph handles into the previous size's tables,
  // so the panel drops its list before the source reuses their slots.
  if (desk_.setting.BodySizes().Valid()) {
    desk_.panel.Clear();
  }
  desk_.fonts.ReleaseFaces();
  if (!Apply()) {
    return Change::kRefused;
  }
  core::LogLine line;
  line.Text("book: laid out in the ")
      .Text(FaceKindName(choices_.kind))
      .Text(" at ")
      .Number(desk_.setting.Size())
      .Text(" px");
  stream_.SendText(line.View());
  return Change::kLayout;
}

void TextChoices::OpenBook(layout::BodyClass body) noexcept {
  choices_.body = body;
  desk_.fonts.ReleaseFaces();
  static_cast<void>(Apply());
}

void TextChoices::TryBody(layout::BodyClass body) noexcept {
  // Only the typeface of each run changes. The size, the margins, and the room
  // for the lines above and below the text stay the same.
  layout::ReadingChoices trial = choices_;
  trial.body = body;
  static_cast<void>(desk_.setting.Choose(trial));
}

bool TextChoices::KeepBody() noexcept {
  if (!TryingBody()) {
    return false;
  }
  choices_.body = Body();
  core::LogLine line;
  line.Text("book: its body ")
      .Text(layout::BodyClassName(choices_.body))
      .Text(": the viewer lays its text out by that");
  stream_.SendText(line.View());
  return true;
}

}  // namespace bn::reader
