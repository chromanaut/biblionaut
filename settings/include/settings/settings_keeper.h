#pragma once

#include <optional>

#include "core/clock.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "settings/reader_settings.h"
#include "settings/settings_file.h"

namespace bn::reader {

// Saves the reader's settings, and protects those on the card
// (docs/settings.md).
//
// Call Read() first. If the card failed to read the settings, Save() does
// nothing until Chosen(), so that the defaults do not replace them. Save() also
// does nothing if the card already has the same record.
class SettingsKeeper {
 public:
  SettingsKeeper(core::Storage& storage, core::Clock& clock, core::TraceStream& stream) noexcept
      : storage_(storage), clock_(clock), stream_(stream), file_(storage) {}

  // Returns the settings on the card, or null if there are none or the card
  // failed. The pointer is valid until the next Read(), Save(), or
  // ForgetCard().
  const ReaderSettings* Read() noexcept;
  // Call this when the reader may have changed the card.
  void ForgetCard() noexcept;
  // Returns the settings of the last successful read or of the last write, even
  // if that write failed.
  const std::optional<ReaderSettings>& Latest() const noexcept { return latest_; }
  // Returns whether Save() may replace the settings on the card.
  bool Known() const noexcept { return known_; }
  // Call this when the reader makes a choice. Save() may then replace settings
  // that the card failed to read.
  void Chosen() noexcept { known_ = true; }
  void Save(const ReaderSettings& now) noexcept;

 private:
  core::Storage& storage_;
  core::Clock& clock_;
  core::TraceStream& stream_;
  SettingsFile file_;
  std::optional<ReaderSettings> latest_;
  bool retry_ = false;  // Whether the last write failed.
  bool known_ = false;
  bool folderMade_ = false;  // Whether the folder of the file exists.
};

}  // namespace bn::reader
