#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "core/slot_file.h"
#include "core/storage.h"
#include "epub/bundle.h"

namespace bn::reader {

// Session activity and saved book totals. The viewer supplies times only at page
// transitions and on request. See docs/reading-stats.md.
class ReadingStats final {
 public:
  static constexpr std::uint64_t kMinimumUs = 2'000'000;
  static constexpr std::uint64_t kMaximumUs = 120'000'000;
  static constexpr std::size_t kRecentBooks = 4;
  static constexpr std::uint64_t kCheckpointUs = 180'000'000;

  // The shelf shares this space with the place file. Neither keeps an open
  // handle between calls.
  class File final {
   public:
    explicit File(core::Storage& storage) noexcept : storage_(storage) {}
    [[nodiscard]] bool Load(ReadingStats& stats, std::string_view name) noexcept;
    [[nodiscard]] bool Save(ReadingStats& stats, std::string_view name, bool force, std::uint64_t now) noexcept;

   private:
    core::Storage& storage_;
    core::SlotFile file_{storage_, {.magic = {'B', 'N', 'R', 'S'}, .version = 1}};
    std::array<std::uint8_t, core::kSlotBytes> slot_{};
  };

  struct Totals {
    std::uint64_t timeUs = 0;
    std::uint64_t pages = 0;
    std::uint64_t characters = 0;
    // Only pages followed by a single forward turn contribute to pace.
    std::uint64_t paceTimeUs = 0;
    std::uint64_t paceCharacters = 0;
  };
  struct Snapshot {
    Totals session;
    Totals book;
  };

  void OpenBook(std::string_view name, const epub::BundleBook& book) noexcept;
  bool CheckpointDue() const noexcept;
  void CloseBook(std::uint64_t now) noexcept;
  // Pause at the press. A canceled request or a redraw resumes the
  // same visit to the page, with the same time limit.
  void Pause(std::uint64_t now) noexcept;
  void Resume(std::uint64_t now) noexcept;
  void BeginPage(std::uint64_t now, std::uint32_t characters) noexcept;
  void EndPage(std::uint64_t now, bool forward = false) noexcept;
  // Include the current visit without committing it or guessing the next turn.
  Snapshot Read(std::uint64_t now) const noexcept;

 private:
  struct Book {
    std::uint64_t name = 0;
    std::uint32_t bytes = 0;
    std::uint32_t directory = 0;
    Totals totals;
    std::uint64_t savedUs = 0;
    std::uint64_t savedPaceUs = 0;
    std::uint64_t attemptedUs = 0;
    bool loaded = false;
  };
  struct Visit {
    std::uint32_t characters = 0;
    std::uint64_t elapsedUs = 0;
    std::optional<std::uint64_t> since;

    std::uint64_t Elapsed(std::uint64_t now) const noexcept;
    void AddTo(Totals& totals, std::uint64_t now, bool forward) const noexcept;
  };

  Totals session_;
  std::array<Book, kRecentBooks> books_{};
  bool open_ = false;
  std::optional<Visit> visit_;
};

}  // namespace bn::reader
