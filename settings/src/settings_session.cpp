#include "settings/settings_session.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string_view>

#include "layout/reading_choices.h"
#include "settings/reader_settings.h"

namespace bn::reader {

void SettingsSession::ForgetCard() noexcept {
  familyChosen_ = false;
  keeper_.ForgetCard();
  device_.ForgetCard();
  preferred_ = {};
  margin_.reset();
  // The application supplied the margin and alignment for the whole run.
}

bool SettingsSession::Read() noexcept {
  const ReaderSettings* kept = keeper_.Read();
  if (kept) {
    preferred_ = kept->bodySize;
    familyChosen_ = false;
    margin_ = kept->margin;
    device_.Restore(*kept);
  }
  return kept != nullptr;
}

void SettingsSession::ApplyText(layout::ReadingChoices& choices, std::uint16_t mostMargin) const noexcept {
  const auto& kept = keeper_.Latest();
  choices.justification = alignment_.value_or(kept ? kept->justification : layout::Justification::kRagged);
  if (kept) {
    choices.kind = kept->kind;
  }
  if (const auto pixels = preferred_.AtDensity(density_); pixels != 0) {
    choices.size = pixels;
  }
  if (!marginGiven_ && margin_) {
    choices.pageMargin = std::min(*margin_, mostMargin);
  }
}

void SettingsSession::SaveBook(std::string_view path, const layout::ReadingChoices& choices,
                               std::string_view family) noexcept {
  ReaderSettings now;
  // Until the reader chooses a typeface, the settings keep the saved role and
  // name, or no name. Opening a book or changing another setting must neither
  // replace a missing family with this image's fallback nor save the image's
  // default as the reader's choice.
  now.kind = choices.kind;
  if (familyChosen_) {
    (void)now.SetFamily(family);
  } else if (const auto& latest = keeper_.Latest(); latest) {
    now.kind = latest->kind;
    (void)now.SetFamily(latest->Family());
  }
  familyChosen_ = false;
  now.justification = choices.justification;
  (void)now.SetBook(path);
  Save(now);
}

void SettingsSession::Save(ReaderSettings& now) noexcept {
  if (device_.Chosen()) {
    keeper_.Chosen();
  }
  if (alignment_) {
    const auto& latest = keeper_.Latest();
    now.justification = latest ? latest->justification : layout::Justification::kRagged;
  }
  now.bodySize = preferred_;
  now.margin = margin_;
  device_.Collect(now);
  keeper_.Save(now);
}

void SettingsSession::SaveAsleepInLibrary(std::string_view part) noexcept {
  const auto& latest = keeper_.Latest();
  if (!latest || latest->Book().empty()) {
    SavePending();
    return;
  }
  ReaderSettings now = *latest;
  now.inLibrary = true;
  now.SetPart(part);
  Save(now);
}

void SettingsSession::SavePending() noexcept {
  if (const auto& latest = keeper_.Latest()) {
    ReaderSettings now = *latest;
    Save(now);
  } else if (device_.Chosen()) {
    ReaderSettings now;
    Save(now);
  }
}

}  // namespace bn::reader
