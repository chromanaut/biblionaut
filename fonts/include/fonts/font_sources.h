#pragma once

#include <cstdint>
#include <optional>
#include <span>

#include "core/byte_map.h"
#include "core/nor_flash.h"
#include "draw/builtin_face.h"
#include "epub/zip.h"

namespace bn::fonts {

// Stores the font files of the open book, and the card's script fonts, so that
// the font worker can read each file as contiguous bytes (docs/fonts.md,
// Embedded fonts in the book viewer).
//
// A file goes into the RAM that the caller provides, if it fits. Otherwise it
// goes into the unused space of the fonts partition (BuiltinFace::kSourcesAt).
// The caller transfers one file at a time, and Reset() releases all of them.
// Close every View before Reset(), because the next book overwrites the space.
class FontSources {
 public:
  static constexpr auto kSector = core::NorFlash::kSectorBytes;

  class Flash {
   public:
    // Writes at most one sector at `at`, an offset from kSourcesAt. `erase` is
    // false if every byte there is 0xFF. Returns false if the write fails.
    virtual bool Replace(std::size_t at, std::span<const std::uint8_t> bytes, bool erase) noexcept = 0;

   protected:
    ~Flash() = default;
  };

  struct File {
    std::span<const std::uint8_t> ram;
    core::ByteMap* partition = nullptr;
    std::size_t at = 0;
    std::size_t size = 0;
  };

  // Finds the built-in script font between two offsets in the partition, and
  // adds its header to `checksum`. Returns an empty file if the slot is not
  // valid.
  static File Script(core::ByteMap& partition, std::size_t at, std::size_t end, std::uint32_t& checksum) noexcept;

  // Makes a file readable. Bytes() is empty if it cannot be mapped.
  class View {
   public:
    explicit View(const File& file) noexcept;
    ~View();
    View(const View&) = delete;
    View& operator=(const View&) = delete;
    std::span<const std::uint8_t> Bytes() const noexcept { return bytes_; }

   private:
    core::ByteMap* partition_;
    std::span<const std::uint8_t> bytes_;
  };

  explicit FontSources(std::span<std::uint8_t> ram) : ram_(ram) {}
  // Allows files in the partition too. Returns false, and allows only RAM, if
  // the partition has no free space for them (BuiltinFace::CanStoreSources()).
  bool UseFlash(core::ByteMap& partition, Flash& flash) noexcept;
  void Reset() noexcept;
  // Copies one font, either `entry` of a book or the whole of `file`. Step()
  // processes at most one sector, and returns true while work remains. Result()
  // then returns the file, or an empty File if the transfer failed. If you
  // destroy a transfer before it ends, its space stays free.
  //
  // For a file in flash, the first pass compares the source with the bytes that
  // are there. If they differ, and the source is valid, a second pass writes
  // and verifies each changed sector.
  class Transfer {
   public:
    Transfer(FontSources& owner, core::BlockFile& file, epub::ZipEntryReader& zip, const epub::ZipEntry* entry,
             std::span<std::uint8_t> scratch) noexcept;
    bool Step() noexcept;
    File Result() const noexcept { return complete_ ? source_ : File{}; }

   private:
    FontSources& owner_;
    core::BlockFile& file_;
    epub::ZipEntryReader& zip_;
    std::optional<epub::ZipEntry> entry_;
    std::span<std::uint8_t> scratch_;
    File source_{};
    std::optional<View> view_;
    std::size_t space_ = 0;
    std::size_t at_ = 0;
    bool match_ = true;
    bool repair_ = false;
    bool complete_ = false;
  };

  // Returns the bytes of flash that the files occupy.
  std::size_t FlashBytes() const noexcept { return front_ + (draw::BuiltinFace::kSourceBytes - back_); }

 private:
  std::span<std::uint8_t> ram_;
  std::size_t used_ = 0;
  core::ByteMap* partition_ = nullptr;
  Flash* flash_ = nullptr;
  std::size_t front_ = 0;
  std::size_t back_ = draw::BuiltinFace::kSourceBytes;
};
}  // namespace bn::fonts
