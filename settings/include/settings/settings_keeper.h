#pragma once

#include <optional>

#include "core/clock.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "settings/reader_settings.h"
#include "settings/settings_file.h"

namespace bn::reader {

// Reads and writes complete records. Keeps the latest record for comparison
// and for retries, including a failed first save. See docs/settings.md.
class SettingsKeeper {
 public:
  SettingsKeeper(core::Storage& storage, core::Clock& clock, core::TraceStream& stream) noexcept
      : storage_(storage), clock_(clock), stream_(stream), file_(storage) {}

  // The result points into the keeper until the next read, save or card change.
  const ReaderSettings* Read() noexcept;
  void ForgetCard() noexcept;
  const std::optional<ReaderSettings>& Latest() const noexcept { return latest_; }
  // An unreadable card stays protected until the reader makes a choice.
  bool Known() const noexcept { return known_; }
  void Chosen() noexcept { known_ = true; }
  void Save(const ReaderSettings& now) noexcept;

 private:
  core::Storage& storage_;
  core::Clock& clock_;
  core::TraceStream& stream_;
  SettingsFile file_;
  // The last settings read or submitted for saving. After a failed write
  // they still hold what the library must retry, even on a first save.
  std::optional<ReaderSettings> latest_;
  bool retry_ = false;
  bool known_ = false;
  bool folderMade_ = false;  // The reader's folder has been made for the file.
};

}  // namespace bn::reader
