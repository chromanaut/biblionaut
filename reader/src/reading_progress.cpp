#include "reader/reading_progress.h"

namespace bn::reader {

void ReadingProgress::Keep(const DisplayedPage& displayed, const PageDrawer& drawer) noexcept {
  // The drawer needs to have reached the first block to know its position
  // in the source. A note has no position of its own.
  if (!displayed.HasText() || !drawer.SourceKnown() || !shelf_.Bundle().IsOpen()) {
    return;
  }
  shelf_.KeepPlace(displayed.Page().Chapter(), displayed.Page().First(), drawer.Source());
  saveAtUs_ = clock_.NowUs() + kSaveAfterUs;
}

void ReadingProgress::Save(const layout::FaceSetting& setting, const layout::ReadingChoices& choices) noexcept {
  shelf_.SavePlace();
  saveAtUs_.reset();
  if (shelf_.Name().empty()) {
    return;
  }
  settings_.SaveBook(shelf_.EpubPath(), choices, setting.Steps(), setting.Size(),
                     setting.Catalog().Name(setting.Family()));
}

}  // namespace bn::reader
