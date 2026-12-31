#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "core/byte_map.h"
#include "draw/face_plan.h"
#include "draw/font.h"

namespace bn::draw {

// After the installed image a directory locates each file and plan in
// whole flash pages. The final MiB belongs only to the glyph store.
class BuiltinFace {
  struct Location {
    std::uint16_t first;
    std::uint16_t pages;
  };

 public:
  static constexpr std::size_t kMiB = std::size_t{1024} * 1024;
  static constexpr std::size_t kPageBytes = 65536;
  static constexpr std::size_t kImageLimit = 80 * kPageBytes;
  // Optional read-only script faces in the padding before book storage.
  // Offsets are fixed so an older image without them is still readable.
  static constexpr std::size_t kScriptsAt = 12 * kPageBytes;
  static constexpr std::uint32_t kScriptMagic = 0x01554942U;
  static constexpr std::size_t kScriptHeader = 12;
  // A v7 pack can lend its unused UI padding to the current book.
  // Check the actual image length before enabling any writes.
  static constexpr std::size_t kSourcesAt = 2 * kMiB;
  static constexpr std::size_t kSourceBytes = kImageLimit - kSourcesAt;
  static bool CanStoreSources(core::ByteMap& partition) noexcept;
  static constexpr std::size_t kFirstPage = kImageLimit / kPageBytes + 1;
  static constexpr std::size_t kMaxPages = 12;
  static constexpr std::array<FaceId, 10> kFaces{{
      {{FaceRole::kSerif}, 0},
      {{FaceRole::kSans}, 0},
      {{FaceRole::kMono}, 0},
      {{FaceRole::kSerif}, kBold},
      {{FaceRole::kSerif}, kItalic},
      {{FaceRole::kSerif}, kBold | kItalic},
      {{FaceRole::kSans}, kBold},
      {{FaceRole::kSans}, kItalic},
      {{FaceRole::kSans}, kBold | kItalic},
      {{FaceRole::kMono}, kBold},
  }};
  // Fallback family numbers name distinct files, never reading choices.
  static constexpr std::array<FaceId, 3> kSymbols{{
      {{FaceRole::kFallback, 0}},
      {{FaceRole::kFallback, 1}},
      {{FaceRole::kFallback, 2}},
  }};
  static constexpr auto kFiles = [] {
    std::array<FaceId, kFaces.size() + kSymbols.size()> files{};
    std::size_t i = 0;
    for (const auto id : kFaces) {
      files[i++] = id;
    }
    for (const auto id : kSymbols) {
      files[i++] = id;
    }
    return files;
  }();
  static constexpr std::size_t kDirectoryBytes = 8 + kFiles.size() * 4;
  static constexpr std::size_t kStoreAt = 13 * kMiB;
  static constexpr std::size_t kPartitionBytes = kStoreAt + kMiB;
  static constexpr std::uint16_t kFirstSize = 18;
  static constexpr std::uint16_t kLastSize = 47;
  static constexpr std::size_t kLines = 16;
  static constexpr std::size_t kBaseCount = 112;
  static constexpr std::size_t kIndexBytes = 4 * kBaseCount;
  static constexpr std::size_t kRecord = 8;
  static constexpr std::size_t kRowBytes = kLines + kBaseCount * kRecord;
  static constexpr std::size_t kMetricsBytes = kIndexBytes + (kLastSize - kFirstSize + 1) * kRowBytes;
  static constexpr std::size_t kHeaderBytes = 20 + kMetricsBytes;
  static constexpr std::uint32_t kMagic = 0x07464E42;  // BNF, version 7.

  BuiltinFace() noexcept = default;
  BuiltinFace(const BuiltinFace&) = delete;
  BuiltinFace& operator=(const BuiltinFace&) = delete;
  ~BuiltinFace() { Close(); }

  // Remembers the validated directory and file checksums.
  // Only for a read-only pack. Keep this no longer than the partition
  // and discard it before changing the pack. Never retains a mapping.
  class FileChecks {
   private:
    friend class BuiltinFace;
    struct Entry {
      std::size_t bytes = 0;
      std::uint32_t checksum = 0;
    };
    std::uint32_t Checksum(const core::ByteMap& partition, std::size_t index,
                           std::span<const std::uint8_t> file) noexcept;
    const core::ByteMap* partition_ = nullptr;
    std::array<Location, kFiles.size()> directory_{};
    std::array<Entry, kFiles.size()> entries_{};
  };

  // The partition must remain available until Close. A new call releases
  // the old mapping even if the requested face cannot be opened.
  [[nodiscard]] FontStatus TryOpen(core::ByteMap& partition, FaceId id, FileChecks* checks = nullptr) noexcept;
  // Only for a read-only pack with a checksum supplied independently of
  // the pack. The checks must outlive the open face. No file bytes are
  // read until a worker needs them, even after a cold boot.
  [[nodiscard]] FontStatus TryOpenPlan(core::ByteMap& partition, FaceId id, FileChecks& checks,
                                       std::uint32_t expected) noexcept;

  // Keep alive through FT_Done_Face, within the lifetime of the open face.
  // Borrows an eager mapping or checks and releases a temporary one.
  class MappedFont {
   public:
    explicit MappedFont(const BuiltinFace& face) noexcept;
    ~MappedFont();
    MappedFont(const MappedFont&) = delete;
    MappedFont& operator=(const MappedFont&) = delete;
    std::span<const std::uint8_t> Bytes() const noexcept { return bytes_; }

   private:
    core::ByteMap* owner_ = nullptr;
    std::span<const std::uint8_t> bytes_;
  };
  [[nodiscard]] bool Open(core::ByteMap& partition, FaceId id) noexcept {
    return TryOpen(partition, id) == FontStatus::kOk;
  }
  [[nodiscard]] bool Open(core::ByteMap& partition, FaceRole role) noexcept { return Open(partition, {{role}, 0}); }
  void Close() noexcept;
  // Copies of the plan also borrow the mapping.
  LineMetrics Metrics(std::uint16_t pixels) const noexcept;
  // The eight measurement bytes for a common file glyph.
  // Empty for other glyphs or sizes. The view lasts until Close.
  std::span<const std::uint8_t> BaseMetrics(std::uint16_t pixels, std::uint32_t glyph) const noexcept;
  const FacePlan& Plan() const noexcept { return plan_; }

 private:
  static FontStatus Locate(core::ByteMap& partition, std::size_t index, FileChecks* checks, Location& location,
                           std::size_t imageLimit = kImageLimit) noexcept;
  FontStatus OpenImpl(core::ByteMap& partition, FaceId id, FileChecks* checks,
                      std::optional<std::uint32_t> expected) noexcept;
  FileChecks* checks_ = nullptr;
  std::size_t index_ = 0;
  std::size_t page_ = 0;
  std::size_t fileBytes_ = 0;
  std::span<const std::uint8_t> mappedPlan_;
  core::ByteMap* partition_ = nullptr;
  std::span<const std::uint8_t> slot_;
  FacePlan plan_;
};

}  // namespace bn::draw
