#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <string_view>

#include "core/slot_file.h"
#include "core/storage.h"
#include "settings/reader_settings.h"

// Reads and writes the settings file (kSettingsPath, books/card_paths.h), which
// is a slot file (core/slot_file.h). docs/settings.md, The file, has the layout
// of a slot.
//
// The file can contain any bytes. In a whole slot, a field with an invalid
// value reads as its default, and the other fields still apply.
//
// Put a new field in the zeros at the end of the slot, and let zero mean that
// the field has no value. Older firmware of the same version ignores the field,
// and writes zeros there. Do not raise kSettingsFormat for it, because a new
// version loses the settings on every card.

namespace bn::reader {

// The version of the format.
inline constexpr std::uint16_t kSettingsFormat = 2;
// The marks of a slot of the settings file.
inline constexpr core::SlotKind kSettingsKind = {.magic = {'B', 'N', 'S', 'T'}, .version = kSettingsFormat};

// Convert settings to a slot of the file, and back. LoadSettingsSlot() returns
// false if the slot is not whole, because its mark, its version, or its
// checksum is wrong.
void StoreSettingsSlot(const ReaderSettings& settings, std::uint32_t sequence, core::Slot out) noexcept;
[[nodiscard]] bool LoadSettingsSlot(core::ConstSlot in, ReaderSettings& settings, std::uint32_t& sequence) noexcept;

// The settings file. Each call does all its work at once, with a few accesses
// to the card. The object contains all the memory that it needs.
//
// Used by one task at a time.
class SettingsFile {
 public:
  explicit SettingsFile(core::Storage& storage) noexcept : file_(storage, kSettingsKind) {}

  SettingsFile(const SettingsFile&) = delete;
  SettingsFile& operator=(const SettingsFile&) = delete;
  ~SettingsFile() = default;

  // Returns the settings at `path`, from the newer whole slot. Fails with kNone
  // if there is no file or no whole slot, or with kStoreFailed.
  [[nodiscard]] std::expected<ReaderSettings, core::SlotStatus> Read(std::string_view path) noexcept;
  // Saves `settings` at `path`. The folder must exist. Returns kOk once the
  // settings are safely on the card.
  [[nodiscard]] core::SlotStatus Write(std::string_view path, const ReaderSettings& settings) noexcept;

  // Returns the storage error after kStoreFailed.
  core::StorageStatus StoreStatus() const noexcept { return file_.StoreStatus(); }

 private:
  std::array<std::uint8_t, core::kSlotBytes> slot_{};
  core::SlotFile file_;
};

}  // namespace bn::reader
