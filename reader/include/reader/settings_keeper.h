#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include "core/clock.h"
#include "core/light.h"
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
// It sets the front light from the settings when it reads them. The menu
// and the application report successful switches explicitly. A change to the
// light's level alone may mean that the device failed to drive it.
//
// It saves nothing until it has read the card, or the reader has chosen
// something in the menu. Otherwise a start with the card out would put the
// first book and size over the settings.
class SettingsKeeper {
 public:
  SettingsKeeper(core::Storage& storage, core::Clock& clock, core::TraceStream& stream) noexcept
      : storage_(storage), clock_(clock), stream_(stream), file_(storage) {}

  // The device's front light, or none. Read() restores its settings.
  // `light` must outlive the keeper.
  void UseLight(core::Light* light) noexcept { frontLight_ = light; }

  // Reads the settings. Returns nothing where the card has none, or where it
  // could not be read. Sets the front light as the settings it read keep it:
  // to their warmth and then to their position, or off where the reader left
  // it switched off, to come on again at that position.
  std::optional<ReaderSettings> Read() noexcept;
  // A different card may have been inserted. Keep the application's alignment override.
  void ForgetCard() noexcept;
  // The book in the settings read from this card or most recently requested for saving.
  std::string_view SavedBook() const noexcept { return latest_ ? latest_->Book() : std::string_view{}; }
  // Whether a save may replace what the card holds.
  bool Known() const noexcept { return known_; }

  // The reader has chosen something in the menu, which the settings then keep,
  // even over settings that could not be read. The sleep screen, the light and
  // its warmth, the vibration and the alignment have functions of their own,
  // below.
  void Chosen() noexcept { known_ = true; }
  // Keep a size step beyond the sizes of this device until the reader
  // chooses a size here.
  void KeepLimitedSize(std::uint8_t step) noexcept { limitedSize_ = step; }
  void ChooseSize() noexcept {
    limitedSize_.reset();
    known_ = true;
  }
  void ChooseSleepScreen(SleepScreen screen) noexcept;
  void ChooseMargin(std::uint16_t margin) noexcept {
    margin_ = margin;
    known_ = true;
  }
  // A slider set the light to `position`. At 0 the light is off, and above 0
  // it is on, which the settings keep once they keep a switch: until then the
  // position alone says how the light starts.
  void ChooseLight(std::uint8_t position) noexcept;
  // The menu or key switched the light to this level in thousandths.
  void LightSwitched(std::uint16_t level) noexcept;
  void ChooseWarmth(std::uint8_t warmth) noexcept;
  void ChooseVibration(bool on) noexcept;
  std::optional<std::uint8_t> LightChosen() const noexcept { return light_; }
  SleepScreen SleepScreenChosen() const noexcept { return sleepScreen_; }

  // The application gave the alignment for this run. The settings go on keeping
  // their own, or left where they have none, until the reader chooses one.
  void GiveJustification() noexcept { justificationGiven_ = true; }
  bool JustificationGiven() const noexcept { return justificationGiven_; }
  void ChooseJustification() noexcept;

  // Saves `now`, with the sleep screen, the light, its switch, its warmth and
  // the vibration that this keeps, and with the settings' own alignment where
  // the one in force was given for this run. Saves nothing while Known() is
  // false, or where nothing has changed since the settings were read or last
  // saved. After a save that fails, the next call tries again.
  void Save(ReaderSettings now) noexcept;
  // Before the library sleeps, save a switch made there or retry a failed
  // save with the same book and text settings. With no settings yet, wait
  // for a book to supply them.
  void SavePending() noexcept;

 private:
  // Sets the front light as the settings read keep it.
  void SetLightAsKept() noexcept;

  core::Storage& storage_;
  core::Clock& clock_;
  core::TraceStream& stream_;
  SettingsFile file_;
  // The last settings read or submitted for saving. After a failed write
  // they still hold what the library must retry, even on a first save.
  std::optional<ReaderSettings> latest_;
  std::optional<std::uint8_t> limitedSize_;
  // Keep the original margin when another device limits it or the
  // application supplies a temporary override.
  std::optional<std::uint16_t> margin_;
  // The light's position, its switch and its warmth, kept even on a device
  // without a light, or with a light of one color, for a card that moves
  // between devices.
  std::optional<std::uint8_t> light_;
  std::optional<bool> lightOn_;
  std::optional<std::uint8_t> warmth_;
  // Whether a touch buzzes the motor, kept even on a device without one.
  std::optional<bool> vibration_;
  SleepScreen sleepScreen_ = SleepScreen::kCover;
  core::Light* frontLight_ = nullptr;
  bool retry_ = false;
  bool known_ = false;
  bool justificationGiven_ = false;
  bool folderMade_ = false;  // The reader's folder has been made for the file.
};

}  // namespace bn::reader
