#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

#include "books/reading_stats.h"
#include "core/slot_file.h"
#include "core/storage.h"

namespace bn::reader {

// Reads and writes the files of the reading statistics: one for each book, the
// lifetime file, and the daily file (docs/reading-stats.md, Files on the card).
//
// It keeps no state between calls, so the shelf creates it for each call, in
// memory that it also uses for reading positions. `name` is the name of the
// open book's EPUB. Every function returns false if the card failed, or if the
// change is not possible. `stats` then keeps what is not saved, for the next
// Save().
class StatsStore final {
 public:
  explicit StatsStore(core::Storage& storage) noexcept : storage_(storage) {}
  // Adds the figures on the card to `stats`, unless it already has them.
  [[nodiscard]] bool Load(ReadingStats& stats, std::string_view name) noexcept;
  // Saves the figures that changed, if CheckpointDue() or `force` is true. With
  // `force`, they include the visit that is still open. If only the goal
  // changed, saves the daily file alone.
  [[nodiscard]] bool Save(ReadingStats& stats, std::string_view name, bool force, std::uint64_t now) noexcept;
  // Writes the goal to the card, and then sets it in `stats`.
  [[nodiscard]] bool SetGoal(ReadingStats& stats, std::uint8_t minutes) noexcept;
  // Resets the open book, or clears all history. After a failure to clear all
  // history, the reset may already have taken effect.
  [[nodiscard]] bool Reset(ReadingStats& stats, std::string_view name, ReadingStats::Scope scope,
                           std::uint64_t now) noexcept;

 private:
  void BeginRecord(std::uint32_t generation) noexcept;
  bool Commit(const core::SlotKind& kind, std::string_view path) noexcept;
  bool LoadLifetime(ReadingStats& stats) noexcept;
  bool RepairFinish(std::uint32_t generation) noexcept;
  bool SaveLifetime(ReadingStats& stats, std::string_view name, bool force, std::uint64_t now) noexcept;
  bool ResetLifetime(ReadingStats& stats) noexcept;
  bool WriteLifetime(const ReadingStats::Lifetime& totals, std::uint32_t generation, std::string_view finish = {},
                     std::uint32_t bytes = 0, std::uint32_t directory = 0) noexcept;
  bool LoadDaily(ReadingStats& stats) noexcept;
  bool SaveDaily(ReadingStats& stats) noexcept;
  bool WriteDaily(ReadingStats& stats, std::uint8_t goal) noexcept;
  bool LoadBook(ReadingStats& stats, std::string_view name) noexcept;
  bool SaveBook(ReadingStats& stats, std::string_view name, bool force, std::uint64_t now) noexcept;
  bool ResetBook(ReadingStats& stats, std::string_view name) noexcept;
  bool WriteBook(ReadingStats& stats, std::string_view name, const ReadingStats::Totals& totals) noexcept;

  core::Storage& storage_;
  std::optional<core::SlotFile> file_;
  std::array<std::uint8_t, core::kSlotBytes> slot_{};
};

}  // namespace bn::reader
