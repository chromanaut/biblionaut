#include "reader/reading_progress.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

#include "reader/settings_file.h"

namespace bn::reader {

namespace {

ReaderSettings CurrentSettings(const layout::FaceSetting& setting, const layout::ReadingChoices& choices,
                               const BookShelf& shelf) {
  // Keep the size's position among this image's steps so that a different
  // image can choose the corresponding size.
  ReaderSettings settings;
  const std::span<const std::uint16_t> steps = setting.Steps();
  const auto step = static_cast<std::size_t>(std::find(steps.begin(), steps.end(), setting.Size()) - steps.begin());
  settings.sizeStep = static_cast<std::uint8_t>(std::min<std::size_t>(step < steps.size() ? step : 0, 255));
  settings.kind = choices.kind;
  settings.justification = choices.justification;
  (void)settings.SetBook(shelf.EpubPath());
  return settings;
}

}  // namespace

void ReadingProgress::Keep(const DisplayedPage& displayed, const PageDrawer& drawer) noexcept {
  // The drawer needs to have reached the first block to know its position
  // in the source. A note has no position of its own.
  if (!displayed.HasText() || !drawer.SourceKnown() || !shelf_.Bundle().IsOpen()) {
    return;
  }
  shelf_.KeepPlace(displayed.Chapter(), displayed.Page().first, drawer.Source());
  saveAtUs_ = clock_.NowUs() + kSaveAfterUs;
}

void ReadingProgress::Save(const layout::FaceSetting& setting, const layout::ReadingChoices& choices) noexcept {
  shelf_.SavePlace();
  saveAtUs_.reset();
  if (shelf_.Name().empty()) {
    return;
  }
  keeper_.Save(CurrentSettings(setting, choices, shelf_));
}

}  // namespace bn::reader
