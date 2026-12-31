#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

#include "core/slot_file.h"
#include "core/storage.h"
#include "reader/reading_stats.h"

namespace bn::reader {

// One card workspace for book, lifetime and calendar records. The shelf
// reuses its memory for reading positions between calls.
class StatsStore final {
 public:
  explicit StatsStore(core::Storage& storage) noexcept : storage_(storage) {}
  [[nodiscard]] bool Load(ReadingStats& stats, std::string_view name) noexcept;
  [[nodiscard]] bool Save(ReadingStats& stats, std::string_view name, bool force, std::uint64_t now) noexcept;
  [[nodiscard]] bool SetGoal(ReadingStats& stats, std::uint8_t minutes) noexcept;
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
