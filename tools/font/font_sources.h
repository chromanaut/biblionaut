#pragma once

#include <cstdint>
#include <optional>
#include <span>

#include "core/byte_map.h"
#include "core/nor_flash.h"
#include "draw/builtin_face.h"
#include "epub/zip.h"

namespace bn::font_tool {

// A book owns the files until Reset. Only the worker holding a View
// borrows address space. No font engine object outlives that view.
class FontSources {
 public:
  static constexpr auto kSector = core::NorFlash::kSectorBytes;

  class Flash {
   public:
    // Offsets are relative to the source area. Write at most one sector.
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

  // Check the optional interface faces once, before the first label.
  static File Script(core::ByteMap& partition, std::size_t at, std::size_t end, std::uint32_t& checksum) noexcept;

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
  // Called once after the reader has validated the built-in directory.
  bool UseFlash(core::ByteMap& partition, Flash& flash) noexcept;
  void Reset() noexcept;
  // An entry identifies an embedded face. Otherwise read the card file
  // itself. Step processes at most one sector, including on the repair
  // pass. Destroying a pending transfer abandons the unclaimed range.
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

  std::size_t FlashBytes() const noexcept { return front_ + (draw::BuiltinFace::kSourceBytes - back_); }

 private:
  std::span<std::uint8_t> ram_;
  std::size_t used_ = 0;
  core::ByteMap* partition_ = nullptr;
  Flash* flash_ = nullptr;
  std::size_t front_ = 0;
  std::size_t back_ = draw::BuiltinFace::kSourceBytes;
};
}  // namespace bn::font_tool
