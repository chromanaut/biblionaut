#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "core/block_file.h"
#include "core/inflate.h"
#include "core/storage.h"
#include "draw/page_ink.h"
#include "font/embedded_face.h"
#include "font/font_sources.h"
#include "font/script_faces.h"
#include "font/shaped_line.h"
#include "layout/book_shaper.h"

namespace bn::font_tool {

// The reader opens files in steps and lends its workspace to the
// loader until it finishes. Only then may the font worker reuse the
// workspace for synchronous shaping and drawing.
class BookFonts final : public layout::BookShaper {
 public:
  static constexpr std::size_t kFiles = 12;
  // Lives in the shared workspace only while opening a book. The
  // scanner and every transfer reuse one inflater window and one file.
  struct Loader {
    std::array<std::uint8_t, core::Inflater::kWindowBytes> window{};
    std::array<std::uint8_t, 4096> buffer{};
    std::array<std::uint8_t, FontSources::kSector> scratch{};
    core::BlockFile file{buffer};
    epub::ZipArchive zip;
    epub::ZipEntryReader reader{window};
    FaceScan scan;
    std::array<FaceCandidate, kFiles> candidates{};
    epub::ZipArchive::Search search{};
    std::optional<FontSources::Transfer> transfer;
    std::size_t candidate = 0;
    std::size_t card = 0;
    bool scanning = false;
    std::uint32_t family = 0;
    std::uint8_t style = 0;
  };
  class Worker {
   public:
    virtual Loader* BorrowLoader() noexcept = 0;
    virtual void ReleaseLoader() noexcept = 0;
    virtual void Execute(BookFonts& job) noexcept = 0;
    // During synchronous execution, offer only the tail past the
    // placements needed by this word. Separate picture buffers need no loan.
    virtual void OfferGlyphSpace(std::size_t) noexcept {}
    // The reader can reuse its validated directory and file checksums.
    virtual bool OpenCommon(draw::BuiltinFace& file, core::ByteMap& map) noexcept {
      return file.Open(map, draw::FaceRole::kSans);
    }

   protected:
    ~Worker() = default;
  };
  BookFonts(Worker& worker, core::Storage& card, std::span<std::uint8_t> files, std::span<std::uint8_t> pictures)
      : worker_(worker), card_(card), sources_(files), pictures_(pictures) {
    ClearPage();
  }
  ~BookFonts() = default;
  BookFonts(BookFonts&&) = delete;
  BookFonts& operator=(BookFonts&&) = delete;
  BookFonts(const BookFonts&) = delete;
  BookFonts& operator=(const BookFonts&) = delete;
  bool UseFlash(core::ByteMap& map, FontSources::Flash& flash) noexcept;
  std::uint32_t ScriptChecksum() const noexcept override {
    // Version the layout of words that need more than one script face.
    return (scriptChecksum_ == 0 ? 0U : scriptChecksum_ ^ 0x4d495831U) ^ (cjk_.value_or(false) ? 0x314b4a43U : 0U);
  }
  std::span<const Fragment> InterfaceLine(std::string_view text) noexcept override;
  std::size_t FlashBytes() const noexcept { return sources_.FlashBytes(); }
  void UsePageInk(draw::PageInk& ink) noexcept { storage_ = &ink; }
  void OpenBook(std::string_view path) noexcept override;
  bool Active() const noexcept override { return count_ != 0; }
  std::size_t FaceCount() const noexcept { return count_; }
  std::uint32_t Select(std::uint32_t key, bool body) const noexcept override;
  bool CapitalWork(layout::CapitalJob& job, std::uint32_t family) noexcept override;
  layout::ShapedWord Shape(std::string_view text, std::uint32_t family, draw::FaceId id, std::uint16_t pixels,
                           bool draw) noexcept override;
  void BeginLine(bool rtl) noexcept override;
  bool Append(Fragment fragment) noexcept override;
  std::span<const Fragment> FinishLine(bool reorder) noexcept override;
  bool Opening() const noexcept override { return loader_ != nullptr; }
  bool StepOpen() noexcept override;
  std::size_t PageGlyphs() const noexcept { return savedCount_; }
  // Draw requests that kept their measured advance but could not supply ink.
  std::size_t Unpainted() const noexcept { return unpainted_; }
  void Perform(ShapeMemory memory) noexcept;

  static constexpr std::uint32_t kHandle = 0x80000000U;
  std::optional<std::uint32_t> Handle(const draw::Glyph& glyph) const noexcept;
  std::span<const std::uint8_t> Picture(std::uint32_t handle) const noexcept;
  void ClearPage() noexcept;

 private:
  struct File {
    FontSources::File source;
    std::uint32_t family = 0;
    std::uint8_t style = 0;
  };
  // Advances and kerning belong to the shaped word. Cache only the
  // picture, bearings and lookup key in the shared placement space.
  struct Saved {
    const std::uint8_t* data = nullptr;
    std::uint32_t index = 0;
    std::uint8_t width = 0;
    std::uint8_t height = 0;
    std::int8_t left = 0;
    std::int8_t top = 0;
    std::uint8_t pixels = 0;
    std::uint8_t file = 0;
    std::span<const std::uint8_t> Picture() const noexcept { return {data, draw::PictureBytes(width, height)}; }
    draw::Glyph Glyph(std::size_t slot) const noexcept {
      return {.index = index,
              .width = width,
              .height = height,
              .left = left,
              .top = top,
              .picture = Picture(),
              .pictureAt = kHandle | static_cast<std::uint32_t>(slot)};
    }
  };
  static_assert(sizeof(void*) != 4 || sizeof(Saved) == 16);
  Loader* loader_ = nullptr;
  layout::CapitalJob* capital_ = nullptr;
  void Prepare(ShapeMemory memory, std::span<PositionedGlyph> glyphs) noexcept;
  void Mixed(ShapeMemory memory, std::span<PositionedGlyph> glyphs) noexcept;
  bool Draw(ShapeMemory memory, std::size_t file, std::span<const std::uint8_t> data,
            std::span<const PositionedGlyph> glyphs, std::size_t offset = 0, std::int32_t origin = 0) noexcept;
  void Reorder(ShapeMemory memory) noexcept;
  Worker& worker_;
  core::Storage& card_;
  FontSources sources_;
  draw::PageInk page_;
  draw::PageInk* storage_ = &page_;
  std::span<std::uint8_t> pictures_;
  enum class Task : std::uint8_t { kWord, kOrder } task_ = Task::kWord;
  std::array<File, kFiles + kScripts.size()> faces_{};
  std::uint32_t scriptChecksum_ = 0;
  std::optional<bool> cjk_;
  bool HasCjk() noexcept;
  void DrawCjk(ShapeMemory memory, std::span<PositionedGlyph> glyphs) noexcept;
  bool interface_ = false;
  // Keep at most one small face mapped between words of a page.
  std::optional<FontSources::View> current_;
  std::size_t currentFile_ = 0;
#ifdef BN_COMPACT_BOOK_FONTS
  static constexpr std::size_t kWord = 64, kLine = 512, kFragments = 64, kWidths = 8, kPictures = 256;
#else
  static constexpr std::size_t kWord = 256, kLine = 2048, kFragments = 512, kWidths = 256, kPictures = 768;
#endif
  std::size_t count_ = 0;
  // Keep descriptors with the actual ink. A mostly Latin page need
  // not reserve space for hundreds of distinct script glyphs.
  using Block = std::array<Saved, 4>;
  std::array<Block*, kPictures / 4> blocks_{};
  Saved& At(std::size_t i) const noexcept { return (*blocks_[i / 4])[i % 4]; }
  std::size_t savedCount_ = 0;
  std::size_t unpainted_ = 0;
  std::string_view input_;
  std::uint32_t family_ = 0;
  std::uint8_t style_ = 0;
  std::uint16_t pixels_ = 0;
  bool draw_ = false;
  std::array<layout::ShapedGlyph, kWord> ink_{};
  layout::ShapedWord result_{};
  std::array<char, kLine> text_{};
  std::array<Fragment, kFragments> fragments_{};
  std::size_t bytes_ = 0;
  std::size_t fragmentsUsed_ = 0;
  bool rtl_ = false;
  bool needsOrder_ = false;
  // Cache a bounded set of exact words, including the face and size,
  // so pagination ahead does not need the font worker on repeated text.
  struct Width {
    std::array<char, 48> text{};
    std::uint32_t family = 0;
    std::uint16_t size = 0;
    std::uint16_t pixels = 0;
    std::uint8_t style = 0;
    std::uint8_t bytes = 0;
  };
  std::array<Width, kWidths> widths_{};
};
}  // namespace bn::font_tool
