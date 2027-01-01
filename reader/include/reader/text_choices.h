#pragma once

#include <algorithm>
#include <cstdint>

#include "core/trace_stream.h"
#include "draw/font.h"
#include "layout/reading_choices.h"
#include "reader/page_chrome.h"
#include "settings/settings_session.h"
#include "ui/desk.h"

namespace bn::reader {

// Holds the choices that determine the layout of a book's text. The reader
// chooses the typeface, the size, the margin, and the alignment. TextChoices
// adds the width and height of the page's text, and the open book's body class.
// docs/text-choices.md explains the design.
//
// It passes all of them to the desk's face setting. It also passes the reader's
// choices to the settings session, which saves them. If a function returns
// Change::kLayout, the caller must discard all the pages that the finder has
// laid out.
//
// Used by one task.
class TextChoices final {
 public:
  // Returns the widest margin for a page of `width` by `height` pixels: a
  // quarter of its shorter side.
  static constexpr std::uint16_t MostMargin(std::uint16_t width, std::uint16_t height) noexcept {
    return static_cast<std::uint16_t>(std::min(width, height) / 4);
  }
  // The text size, in pixels, if the settings have none. The face setting uses
  // the nearest size that the fonts image has.
  static constexpr std::uint16_t kFirstSize = 30;

  // The result of a choice in the menu.
  enum class Change : std::uint8_t {
    kNone,     // The layout stays the same.
    kLayout,   // The layout has changed.
    kRefused,  // The fonts image has no typeface for the choice.
  };

  // The referenced objects must outlast this object. `margin` is the default
  // margin, in pixels.
  TextChoices(ui::Desk& desk, SettingsSession& settings, PageChrome& chrome, core::TraceStream& stream,
              std::uint16_t margin) noexcept;
  TextChoices(const TextChoices&) = delete;
  TextChoices& operator=(const TextChoices&) = delete;
  ~TextChoices() = default;

  // Returns the choices, with the width and height of the page's text. The
  // reference stays valid, and the page finder keeps it.
  const layout::ReadingChoices& Current() const noexcept { return choices_; }
  std::uint16_t Margin() const noexcept { return choices_.pageMargin; }
  // Returns the margin of the menus, which does not depend on the reader's
  // choice.
  std::uint16_t DefaultMargin() const noexcept { return defaultMargin_; }
  std::uint16_t MostMargin() const noexcept { return MostMargin(desk_.panel.PageWidth(), desk_.panel.PageHeight()); }

  // Limits the default margin to MostMargin(). Call it when the panel has
  // started, because the panel does not report its size before then.
  void PanelStarted() noexcept { defaultMargin_ = std::min(defaultMargin_, MostMargin()); }
  // Restores the default kind of typeface, size, and margin. Call it before the
  // viewer reads the settings of a card.
  void Reset() noexcept;
  // Uses `justification` in place of the saved alignment, until the reader
  // chooses an alignment in the menu.
  void Give(layout::Justification justification) noexcept;
  // Applies the settings from the card. If the fonts image has no typeface of
  // the chosen kind, uses the other kind. Returns false if it has neither a
  // serif nor a sans.
  bool UseSaved() noexcept;
  // Calculates the width and height of the page's text, and passes the choices
  // to the face setting. Returns false if the fonts image has no typeface for
  // them. Also call it after another screen has used the desk.
  bool Apply() noexcept;

  // Apply a choice that the reader makes in the menu. The panel must be at
  // rest, because a new size, margin, or typeface releases the typefaces that
  // the fonts image holds.
  Change ChooseSize(std::uint16_t size) noexcept;
  Change ChooseMargin(std::uint16_t margin) noexcept;
  Change ChooseFamily(draw::FamilyId family) noexcept;
  Change ChooseJustification(layout::Justification justification) noexcept;

  // The functions below manage the body class: whether most of the book's text
  // is in a serif or a sans typeface. It can change while the importer reads
  // the book. docs/text-choices.md explains when the viewer keeps a new class.

  // Sets the class of a book that has opened. Releases the typefaces that the
  // fonts image holds.
  void OpenBook(layout::BodyClass body) noexcept;
  // Returns the class that the face setting uses, which can be a trial.
  layout::BodyClass Body() const noexcept { return desk_.setting.Choices().body; }
  bool TryingBody() const noexcept { return Body() != choices_.body; }
  // Passes `body` to the face setting, without changing Current(). Before this
  // call, discard the pages that the finder has laid out ahead.
  void TryBody(layout::BodyClass body) noexcept;
  // Copies the class of the trial to Current(). Returns false if there is no
  // trial.
  bool KeepBody() noexcept;

 private:
  // Releases the typefaces, applies the choices, and logs them.
  Change ChooseFaces() noexcept;

  ui::Desk& desk_;
  SettingsSession& settings_;
  PageChrome& chrome_;
  core::TraceStream& stream_;
  std::uint16_t defaultMargin_;
  layout::ReadingChoices choices_;
};

}  // namespace bn::reader
