#include "reader/settings_keeper.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>

#include "core/slot_file.h"
#include "core/storage.h"
#include "layout/reading_choices.h"
#include "reader/book_menu.h"
#include "reader/card_paths.h"
#include "reader/log_line.h"
#include "reader/settings_file.h"

namespace bn::reader {

void SettingsKeeper::ForgetCard() noexcept {
  saved_.reset();
  margin_.reset();
  light_.reset();
  warmth_.reset();
  vibration_.reset();
  sleepScreen_ = SleepScreen::kCover;
  known_ = false;
  folderMade_ = false;
}

std::optional<ReaderSettings> SettingsKeeper::Read() noexcept {
  const std::expected<ReaderSettings, core::SlotStatus> read = file_.Read(kSettingsPath);
  LogLine line;
  if (!read) {
    if (read.error() != core::SlotStatus::kStoreFailed) {
      known_ = true;  // The card has no settings, so there are none to keep.
      return std::nullopt;
    }
    line.Text("book: the viewer could not read its settings (")
        .Text(core::StorageStatusName(file_.StoreStatus()))
        .Text(")");
    stream_.SendText(line.View());
    return std::nullopt;
  }
  known_ = true;
  saved_ = *read;
  sleepScreen_ = read->sleepScreen;
  margin_ = read->margin;
  light_ = read->light;
  warmth_ = read->warmth;
  vibration_ = read->vibration;
  line.Text("book: its settings are read: size ")
      .Number(std::size_t{read->sizeStep} + 1)
      .Text(" of the image's, the ")
      .Text(BookMenu::KindName(read->kind))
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
  if (read->warmth) {
    line.Text("; the light's warmth at ").Number(*read->warmth);
  }
  if (read->vibration) {
    line.Text(*read->vibration ? "; vibration on" : "; vibration off");
  }
  stream_.SendText(line.View());
  return *read;
}

void SettingsKeeper::ChooseSleepScreen(SleepScreen screen) noexcept {
  sleepScreen_ = screen;
  known_ = true;
}

void SettingsKeeper::ChooseLight(std::uint8_t position) noexcept {
  light_ = position;
  known_ = true;
}

void SettingsKeeper::ChooseWarmth(std::uint8_t warmth) noexcept {
  warmth_ = warmth;
  known_ = true;
}

void SettingsKeeper::ChooseVibration(bool on) noexcept {
  vibration_ = on;
  known_ = true;
}

void SettingsKeeper::ChooseJustification() noexcept {
  justificationGiven_ = false;
  known_ = true;
}

void SettingsKeeper::Save(ReaderSettings now) noexcept {
  if (!known_) {
    return;
  }
  if (justificationGiven_) {
    now.justification = saved_ ? saved_->justification : layout::Justification::kRagged;
  }
  now.sleepScreen = sleepScreen_;
  now.margin = margin_;
  now.light = light_;
  now.warmth = warmth_;
  now.vibration = vibration_;
  if (saved_ && *saved_ == now) {
    return;
  }
  const std::uint64_t began = clock_.NowUs();
  if (!folderMade_) {
    const core::StorageStatus made = core::MakeDirectories(storage_, kReaderFolder);
    folderMade_ = made == core::StorageStatus::kOk || made == core::StorageStatus::kExists;
  }
  const core::SlotStatus status = file_.Write(kSettingsPath, now);
  LogLine line;
  if (status != core::SlotStatus::kOk) {
    folderMade_ = false;  // The next save makes the folder again, and then tries the file.
    line.Text("book: the viewer could not save its settings (")
        .Text(core::SlotStatusName(status))
        .Text(", ")
        .Text(core::StorageStatusName(file_.StoreStatus()))
        .Text(")");
    stream_.SendText(line.View());
    return;
  }
  saved_ = now;
  line.Text("book: its settings are saved, in ").Number((clock_.NowUs() - began) / 1000).Text(" ms");
  stream_.SendText(line.View());
}

}  // namespace bn::reader
