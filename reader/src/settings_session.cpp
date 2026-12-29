#include "reader/settings_session.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "layout/reading_choices.h"
#include "reader/reader_settings.h"

namespace bn::reader {

void SettingsSession::ForgetCard() noexcept {
  familyChosen_ = false;
  keeper_.ForgetCard();
  device_.ForgetCard();
  limitedSize_.reset();
  margin_.reset();
  // The application supplied the margin and alignment for the whole run.
}

bool SettingsSession::Read() noexcept {
  const ReaderSettings* kept = keeper_.Read();
  if (kept) {
    limitedSize_.reset();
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
  if (!marginGiven_ && margin_) {
    choices.pageMargin = std::min(*margin_, mostMargin);
  }
}

std::optional<std::uint16_t> SettingsSession::SavedSize(std::span<const std::uint16_t> steps) noexcept {
  const auto& kept = keeper_.Latest();
  if (!kept || steps.empty()) {
    return std::nullopt;
  }
  if (kept->sizeStep >= steps.size()) {
    limitedSize_ = kept->sizeStep;
    return steps.back();
  }
  return steps[kept->sizeStep];
}

std::uint8_t SettingsSession::StepOf(std::span<const std::uint16_t> steps, std::uint16_t size) noexcept {
  const auto step = static_cast<std::size_t>(std::find(steps.begin(), steps.end(), size) - steps.begin());
  return static_cast<std::uint8_t>(std::min<std::size_t>(step < steps.size() ? step : 0, 255));
}

void SettingsSession::SaveBook(std::string_view path, const layout::ReadingChoices& choices,
                               std::span<const std::uint16_t> steps, std::uint16_t size,
                               std::string_view family) noexcept {
  ReaderSettings now;
  now.sizeStep = StepOf(steps, size);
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
  if (limitedSize_) {
    now.sizeStep = *limitedSize_;
  }
  if (alignment_) {
    const auto& latest = keeper_.Latest();
    now.justification = latest ? latest->justification : layout::Justification::kRagged;
  }
  now.margin = margin_;
  device_.Collect(now);
  keeper_.Save(now);
}

void SettingsSession::SavePending() noexcept {
  if (const auto& latest = keeper_.Latest()) {
    ReaderSettings now = *latest;
    Save(now);
  } else if (device_.Chosen()) {
    ReaderSettings now;
    now.sizeStep = startStep_;
    Save(now);
  }
}

}  // namespace bn::reader
