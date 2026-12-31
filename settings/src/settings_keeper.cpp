#include "settings/settings_keeper.h"

#include <cstdint>
#include <expected>

#include "books/card_paths.h"
#include "core/log_line.h"
#include "core/slot_file.h"
#include "core/storage.h"
#include "layout/reading_choices.h"
#include "settings/reader_settings.h"
#include "settings/settings_file.h"

namespace bn::reader {

void SettingsKeeper::ForgetCard() noexcept {
  latest_.reset();
  retry_ = false;
  known_ = false;
  folderMade_ = false;
}

const ReaderSettings* SettingsKeeper::Read() noexcept {
  const std::expected<ReaderSettings, core::SlotStatus> read = file_.Read(kSettingsPath);
  core::LogLine line;
  if (!read) {
    if (read.error() != core::SlotStatus::kStoreFailed) {
      known_ = true;  // The card has no settings, so there are none to keep.
      return nullptr;
    }
    line.Text("book: the viewer could not read its settings (")
        .Text(core::StorageStatusName(file_.StoreStatus()))
        .Text(")");
    stream_.SendText(line.View());
    return nullptr;
  }
  known_ = true;
  latest_ = *read;
  retry_ = false;
  line.Text("book: its settings are read: ");
  if (read->bodySize.Valid()) {
    line.Number(read->bodySize.pixels).Text(" px at ").Number(read->bodySize.pixelsPerInch).Text(" ppi, ");
  }
  line.Text("the ")
      .Text(FaceKindName(read->kind))
      .Text(", ")
      .Text(layout::JustificationName(read->justification))
      .Text("; asleep, ")
      .Text(SleepScreenName(read->sleepScreen));
  if (read->margin) {
    line.Text("; margin ").Number(*read->margin).Text(" px");
  }
  if (read->light) {
    line.Text("; the light at ").Number(*read->light);
  }
  if (read->lightOn && !*read->lightOn) {
    line.Text(read->light ? ", switched off" : "; the light switched off");
  }
  if (read->warmth) {
    line.Text("; the light's warmth at ").Number(*read->warmth);
  }
  if (read->vibration) {
    line.Text(*read->vibration ? "; vibration on" : "; vibration off");
  }
  stream_.SendText(line.View());
  return &*latest_;
}

void SettingsKeeper::Save(const ReaderSettings& now) noexcept {
  if (!known_) {
    return;
  }
  if (!retry_ && latest_ && *latest_ == now) {
    return;
  }
  const std::uint64_t began = clock_.NowUs();
  if (!folderMade_) {
    const core::StorageStatus made = core::MakeDirectories(storage_, kReaderFolder);
    folderMade_ = made == core::StorageStatus::kOk || made == core::StorageStatus::kExists;
  }
  const core::SlotStatus status = file_.Write(kSettingsPath, now);
  core::LogLine line;
  latest_ = now;
  retry_ = status != core::SlotStatus::kOk;
  if (retry_) {
    folderMade_ = false;  // The next save makes the folder again, and then tries the file.
    line.Text("book: the viewer could not save its settings (")
        .Text(core::SlotStatusName(status))
        .Text(", ")
        .Text(core::StorageStatusName(file_.StoreStatus()))
        .Text(")");
    stream_.SendText(line.View());
    return;
  }
  line.Text("book: its settings are saved, in ").Number((clock_.NowUs() - began) / 1000).Text(" ms");
  stream_.SendText(line.View());
}

}  // namespace bn::reader
