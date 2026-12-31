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

// How the book viewer lays out a book's text (docs/text-choices.md): the
// typeface, the size, the margin, and the alignment that the reader chose, the
// room that the lines above and below a page leave for the text, and the body
// class of the open book.
//
// It passes the choices to the desk's face setting, and the reader's own to the
// settings that the card keeps. It does not know which pages were laid out
// before a choice changed: each function that changes one reports whether they
// still stand, and the viewer discards them.
//
// Used by one task.
class TextChoices final {
 public:
  // The widest margin around the text, on a panel whose page is `width` by
  // `height`: a quarter of its narrower side, 120 pixels on an X4.
  static constexpr std::uint16_t MostMargin(std::uint16_t width, std::uint16_t height) noexcept {
    return static_cast<std::uint16_t>(std::min(width, height) / 4);
  }
  // The size of text without a saved size, in pixels: the nearest size that the
  // image has.
  static constexpr std::uint16_t kFirstSize = 30;

  // What a choice of the reader's changed.
  enum class Change : std::uint8_t {
    kNone,     // Nothing: pages stay as they are laid out.
    kLayout,   // How pages are laid out.
    kRefused,  // Nothing, because the fonts image has no face for the choice.
  };

  // `desk`, `settings`, `chrome`, and `stream` must outlast it. `margin` is the
  // default margin, in pixels, which PanelStarted() limits to MostMargin().
  TextChoices(ui::Desk& desk, SettingsSession& settings, PageChrome& chrome, core::TraceStream& stream,
              std::uint16_t margin) noexcept;
  TextChoices(const TextChoices&) = delete;
  TextChoices& operator=(const TextChoices&) = delete;
  ~TextChoices() = default;

  // The choices, with the size of a page's text. The page finder lays pages out
  // by them, and keeps the reference.
  const layout::ReadingChoices& Current() const noexcept { return choices_; }
  std::uint16_t Margin() const noexcept { return choices_.pageMargin; }
  // The margin of the menus, which the reader's choice does not move.
  std::uint16_t DefaultMargin() const noexcept { return defaultMargin_; }
  std::uint16_t MostMargin() const noexcept { return MostMargin(desk_.panel.PageWidth(), desk_.panel.PageHeight()); }

  // The panel has started, and has a size.
  void PanelStarted() noexcept { defaultMargin_ = std::min(defaultMargin_, MostMargin()); }
  // Returns to the defaults, before the settings of a card are read.
  void Reset() noexcept;
  // Uses `justification` until the reader chooses another in the menu.
  void Give(layout::Justification justification) noexcept;
  // Applies the settings read from the card, or the defaults where the card has
  // none. Uses the other kind of face where the image has none of the kind
  // chosen. Returns false if it has neither.
  bool UseSaved() noexcept;
  // Passes the choices to the face setting, with the page's text as high as the
  // lines above and below it leave room for. Returns false if the image has no
  // face to lay out text in. Call it after another screen has used the desk.
  bool Apply() noexcept;

  // The reader's choices in the menu. The panel must be at rest: a choice of
  // size, margin, or typeface releases the faces held.
  Change ChooseSize(std::uint16_t size) noexcept;
  Change ChooseMargin(std::uint16_t margin) noexcept;
  Change ChooseFamily(draw::FamilyId family) noexcept;
  Change ChooseJustification(layout::Justification justification) noexcept;

  // The body class: whether most of the book's text is in a serif or a sans
  // face, which decides the reader's typeface for each run. It can change while
  // the book is still being imported. The viewer then tries the new class on
  // the next page, and keeps it only where that page meets the one before.
  //
  // A book was opened, whose body class is `body`. Releases the faces held.
  void OpenBook(layout::BodyClass body) noexcept;
  // The class that text is laid out by now, and whether that is only a trial.
  layout::BodyClass Body() const noexcept { return desk_.setting.Choices().body; }
  bool TryingBody() const noexcept { return Body() != choices_.body; }
  // Lays text out by `body`, and keeps the class in Current(). Discard what was
  // laid out ahead before the call.
  void TryBody(layout::BodyClass body) noexcept;
  // Puts the class that was tried in Current(). Returns false if none was.
  bool KeepBody() noexcept;

 private:
  // Applies a choice that needs other faces, and logs it.
  Change ChooseFaces() noexcept;

  ui::Desk& desk_;
  SettingsSession& settings_;
  PageChrome& chrome_;
  core::TraceStream& stream_;
  std::uint16_t defaultMargin_;
  layout::ReadingChoices choices_;
};

}  // namespace bn::reader
