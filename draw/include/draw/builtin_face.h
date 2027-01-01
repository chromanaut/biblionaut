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

// Opens one of the book viewer's built-in TrueType files, which are in the
// fonts partition (version 7, docs/fonts.md, Built-in font partition).
//
// The partition contains, from its start:
//
//   - the interface's raster image (draw/font.h);
//   - at kScriptsAt, the script fonts (fonts/script_faces.h). Each has a
//     header of three 32-bit words: kScriptMagic, the file's length, and the
//     file's CRC-32;
//   - at kSourcesAt, space for a book's fonts (fonts/font_sources.h);
//   - at kImageLimit, the directory: kMagic, a 16-bit first page and page
//     count for each of kFiles, and a CRC-32;
//   - from kFirstPage, a span of whole pages for each of kFiles;
//   - at kStoreAt, the glyph store (draw/glyph_store.h).
//
// A file's span holds a header, the measurements, and then the file. The plan
// (draw/face_plan.h) is at the end of the span. The header is five 32-bit
// words: kMagic, the index in kFiles, the file's length, the plan's length, and
// a CRC-32 of the measurements that continues from the file's CRC-32.
class BuiltinFace {
  struct Location {
    std::uint16_t first;
    std::uint16_t pages;
  };

 public:
  static constexpr std::size_t kMiB = std::size_t{1024} * 1024;
  static constexpr std::size_t kPageBytes = 65536;
  static constexpr std::size_t kImageLimit = 80 * kPageBytes;
  // The offset is fixed, so the firmware can also read a partition that has no
  // script fonts.
  static constexpr std::size_t kScriptsAt = 12 * kPageBytes;
  static constexpr std::uint32_t kScriptMagic = 0x01554942U;
  static constexpr std::size_t kScriptHeader = 12;
  static constexpr std::size_t kSourcesAt = 2 * kMiB;
  static constexpr std::size_t kSourceBytes = kImageLimit - kSourcesAt;
  // Returns whether the partition is valid and its raster image ends before
  // kSourcesAt. Call this before you write a book's fonts there.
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
  // The symbol files, in the order of their fallback family numbers. The
  // reader cannot choose these families.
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
  // The measurements are an index of up to kBaseCount glyph numbers in the
  // file, in ascending order and padded with UINT32_MAX, and a row for each
  // size. A row has eight 16-bit line values, which Metrics() returns, and the
  // head of a stored glyph (draw/glyph_store.h) for each glyph in the index.
  static constexpr std::size_t kLines = 16;
  static constexpr std::size_t kBaseCount = 112;
  static constexpr std::size_t kIndexBytes = 4 * kBaseCount;
  static constexpr std::size_t kRecord = 8;
  static constexpr std::size_t kRowBytes = kLines + kBaseCount * kRecord;
  static constexpr std::size_t kMetricsBytes = kIndexBytes + (kLastSize - kFirstSize + 1) * kRowBytes;
  static constexpr std::size_t kHeaderBytes = 20 + kMetricsBytes;
  static constexpr std::uint32_t kMagic = 0x07464E42;  // BNF, version 7

  BuiltinFace() noexcept = default;
  BuiltinFace(const BuiltinFace&) = delete;
  BuiltinFace& operator=(const BuiltinFace&) = delete;
  ~BuiltinFace() { Close(); }

  // Caches the directory and the files' checksums after the first check, and
  // keeps nothing mapped. Use it only while the directory and the files do not
  // change, and destroy it before the partition.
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

  // Maps the whole span of a file, and checks it. `partition` must outlive
  // the open face. Each call closes the previous face first, even if it then
  // fails.
  [[nodiscard]] FontStatus TryOpen(core::ByteMap& partition, FaceId id, FileChecks* checks = nullptr) noexcept;
  // Maps only the measurements and the plan, and checks the plan against
  // `expected`, the file's checksum, which the caller must know from another
  // source. MappedFont then maps and checks the file when the font worker needs
  // it. `checks` must outlive the open face.
  [[nodiscard]] FontStatus TryOpenPlan(core::ByteMap& partition, FaceId id, FileChecks& checks,
                                       std::uint32_t expected) noexcept;

  // The file's bytes. After TryOpen() this borrows the face's mapping. After
  // TryOpenPlan() it maps the file, checks it, and unmaps it in the
  // destructor. Bytes() is empty if the file cannot be mapped or fails the
  // check. Destroy this after FT_Done_Face and before the face closes.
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
  // Returns a height of zero for a size outside kFirstSize to kLastSize.
  LineMetrics Metrics(std::uint16_t pixels) const noexcept;
  // Returns the measurements of a glyph, given its number in the file, as the
  // head of a stored glyph (draw/glyph_store.h). Returns an empty span for a
  // glyph or a size without measurements in the partition. The bytes are valid
  // until Close().
  std::span<const std::uint8_t> BaseMetrics(std::uint16_t pixels, std::uint32_t glyph) const noexcept;
  // The plan, and every copy of it, borrows the mapping.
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
