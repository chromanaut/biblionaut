#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "core/clock.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "layout/reading_choices.h"
#include "reader/device_settings.h"
#include "reader/reader_settings.h"
#include "reader/settings_keeper.h"

namespace bn::reader {

// One session follows the card across books and the library. It distinguishes
// a saved choice from what the current fonts, panel and startup options allow.
class SettingsSession {
 public:
  SettingsSession(core::Storage& storage, core::Clock& clock, core::TraceStream& stream) noexcept
      : keeper_(storage, clock, stream), device_(stream) {}

  DeviceSettings& Device() noexcept { return device_; }
  const DeviceSettings& Device() const noexcept { return device_; }
  // Reads this card and restores its device choices. Returns whether a record was found.
  bool Read() noexcept;
  void ForgetCard() noexcept;
  bool Known() const noexcept { return keeper_.Known() || device_.Chosen(); }
  std::string_view SavedBook() const noexcept {
    const auto& latest = keeper_.Latest();
    return latest ? latest->Book() : std::string_view{};
  }

  std::string_view SavedFamily() const noexcept {
    const auto& latest = keeper_.Latest();
    return latest ? latest->Family() : std::string_view{};
  }

  // Load the face before resolving the saved step against its available sizes.
  void ApplyText(layout::ReadingChoices& choices, std::uint16_t mostMargin) const noexcept;
  std::optional<std::uint16_t> SavedSize(std::span<const std::uint16_t> steps) noexcept;
  void GiveJustification(layout::Justification alignment) noexcept { alignment_ = alignment; }
  void UseGivenMargin() noexcept { marginGiven_ = true; }

  // An explicit choice may replace settings the reader could not load.
  void Chosen() noexcept { keeper_.Chosen(); }
  void ChooseJustification() noexcept {
    alignment_.reset();
    Chosen();
  }
  void ChooseFamily() noexcept {
    familyChosen_ = true;
    Chosen();
  }
  void ChooseSize() noexcept {
    limitedSize_.reset();
    Chosen();
  }
  void ChooseMargin(std::uint16_t margin) noexcept {
    marginGiven_ = false;
    margin_ = margin;
    Chosen();
  }

  // Saves the role of `choices` and `family` as the reader's typeface only
  // after ChooseFamily(); until then the saved ones stay.
  void SaveBook(std::string_view path, const layout::ReadingChoices& choices, std::span<const std::uint16_t> steps,
                std::uint16_t size, std::string_view family = {}) noexcept;
  // Library sleep can retry a failed write or save a shortcut without a viewer.
  void SavePending() noexcept;

 private:
  void Save(ReaderSettings& now) noexcept;

  SettingsKeeper keeper_;
  DeviceSettings device_;
  std::optional<std::uint8_t> limitedSize_;
  std::optional<std::uint16_t> margin_;
  std::optional<layout::Justification> alignment_;
  bool familyChosen_ = false;
  bool marginGiven_ = false;
};

}  // namespace bn::reader
