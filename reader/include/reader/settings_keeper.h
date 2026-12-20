#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include "core/clock.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "reader/settings_file.h"

namespace bn::reader {

// Keeps the reader's settings for the book viewer (reader/book_viewer.h), from
// one run to the next (docs/settings.md): reads them from the card, decides
// whether saving is safe and whether there is anything to save, and logs what
// it did. The viewer reads them and ReadingProgress coordinates saves.
//
// It holds the settings that nothing else in the viewer holds: what the screen
// shows while the device sleeps, the saved margin, the light levels and whether
// a touch buzzes the vibration motor. The viewer passes the size, the
// typeface, the alignment and the book in force to each save.
//
// It saves nothing until it has read the card, or the reader has chosen
// something in the menu. Otherwise a start with the card out would put the
// first book and size over the settings.
class SettingsKeeper {
 public:
  SettingsKeeper(core::Storage& storage, core::Clock& clock, core::TraceStream& stream) noexcept
      : storage_(storage), clock_(clock), stream_(stream), file_(storage) {}

  // Reads the settings. Returns nothing where the card has none, or where it
  // could not be read.
  std::optional<ReaderSettings> Read() noexcept;
  // A different card may have been inserted. Keep the application's alignment override.
  void ForgetCard() noexcept;
  // The path read from or last saved to this card.
  std::string_view SavedBook() const noexcept { return saved_ ? saved_->Book() : std::string_view{}; }
  // Whether a save may replace what the card holds.
  bool Known() const noexcept { return known_; }

  // The reader has chosen something in the menu, which the settings then keep,
  // even over settings that could not be read. The sleep screen, the light and
  // its warmth, the vibration and the alignment have functions of their own,
  // below.
  void Chosen() noexcept { known_ = true; }
  void ChooseSleepScreen(SleepScreen screen) noexcept;
  void ChooseMargin(std::uint16_t margin) noexcept {
    margin_ = margin;
    known_ = true;
  }
  void ChooseLight(std::uint8_t position) noexcept;
  void ChooseWarmth(std::uint8_t warmth) noexcept;
  void ChooseVibration(bool on) noexcept;
  std::optional<std::uint8_t> LightChosen() const noexcept { return light_; }
  SleepScreen SleepScreenChosen() const noexcept { return sleepScreen_; }

  // The application gave the alignment for this run. The settings go on keeping
  // their own, or left where they have none, until the reader chooses one.
  void GiveJustification() noexcept { justificationGiven_ = true; }
  bool JustificationGiven() const noexcept { return justificationGiven_; }
  void ChooseJustification() noexcept;

  // Saves `now`, with the sleep screen, the light, its warmth and the
  // vibration that this keeps, and with the settings' own alignment where the
  // one in force was given for this run. Saves nothing while Known() is false,
  // or where nothing has changed since the settings were read or last saved.
  // After a save that fails, the next call tries again.
  void Save(ReaderSettings now) noexcept;

 private:
  core::Storage& storage_;
  core::Clock& clock_;
  core::TraceStream& stream_;
  SettingsFile file_;
  // The settings as the card has them, once they have been read or saved.
  std::optional<ReaderSettings> saved_;
  // Keep the original margin when another device limits it or the
  // application supplies a temporary override.
  std::optional<std::uint16_t> margin_;
  // The light's position and warmth, kept even on a device without a light,
  // or with a light of one color, for a card that moves between devices.
  std::optional<std::uint8_t> light_;
  std::optional<std::uint8_t> warmth_;
  // Whether a touch buzzes the motor, kept even on a device without one.
  std::optional<bool> vibration_;
  SleepScreen sleepScreen_ = SleepScreen::kCover;
  bool known_ = false;
  bool justificationGiven_ = false;
  bool folderMade_ = false;  // The reader's folder has been made for the file.
};

}  // namespace bn::reader
