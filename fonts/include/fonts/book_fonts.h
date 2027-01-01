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
#include "fonts/embedded_face.h"
#include "fonts/font_sources.h"
#include "fonts/script_faces.h"
#include "fonts/shaped_line.h"
#include "layout/book_shaper.h"

namespace bn::fonts {

// Shapes the words that need more than the built-in reading faces. These are
// words in a font that the book embeds, and words in scripts such as Arabic,
// Hindi, and Chinese. docs/fonts.md (The font for each word) gives the order of
// the fonts.
//
// OpenBook() starts to load a book's fonts. Call StepOpen() until it returns
// false. During that time, the loader uses the workspace that the font worker
// needs, so Shape() declines every word.
//
// Shape() measures or draws one word. It finds the width of a repeated word
// without the worker. Drawn bitmaps are in the memory from the constructor, or
// in the unused end of the page's placement list (UsePageInk()). They stay
// until ClearPage(), which the owner calls when the panel releases the page.
// OpenBook() does not free them, because the panel can still show the previous
// book's page.
//
// `worker`, `card`, and both spans must outlive this object.
class BookFonts final : public layout::BookShaper {
 public:
  // The most fonts of a book and of the card together.
  static constexpr std::size_t kFiles = 12;
  // The state while a book's fonts load. It is large, so the worker lends
  // memory for it only until the load ends.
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
    // Returns a new loader, or null if memory for it is not available. The book
    // then uses only the built-in fonts.
    virtual Loader* BorrowLoader() noexcept = 0;
    virtual void ReleaseLoader() noexcept = 0;
    // Runs job.Perform() on the font worker, and returns when it is done.
    virtual void Execute(BookFonts& job) noexcept = 0;
    // Offers the placement list's unused end for bitmaps (draw/page_ink.h), but
    // first reserves space for the placements of a word of this many glyphs.
    // Perform() calls this. A worker with separate memory for bitmaps does
    // nothing.
    virtual void OfferGlyphSpace(std::size_t) noexcept {}
    // Opens the partition's regular sans, for the parts of a word that no
    // script font draws. An override can reuse checks that it has already made.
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
  // Finds the built-in script fonts in the partition, and allows a book's large
  // fonts in its free space. Returns false, and does neither, if the partition
  // has no space for them. Call this once, before the first word.
  bool UseFlash(core::ByteMap& map, FontSources::Flash& flash) noexcept;
  std::uint32_t ScriptChecksum() const noexcept override {
    // The first constant is a version. Change it when Mixed() changes the width
    // of a word.
    return (scriptChecksum_ == 0 ? 0U : scriptChecksum_ ^ 0x4d495831U) ^ (cjk_.value_or(false) ? 0x314b4a43U : 0U);
  }
  std::span<const Fragment> InterfaceLine(std::string_view text) noexcept override;
  std::size_t FlashBytes() const noexcept { return sources_.FlashBytes(); }
  // Puts bitmaps in `ink` instead of the constructor's memory.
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
  // The number of bitmaps of the page.
  std::size_t PageGlyphs() const noexcept { return savedCount_; }
  // The number of words on the page that have a width but no ink, because this
  // class could not draw them.
  std::size_t Unpainted() const noexcept { return unpainted_; }
  // Does the current job. Only Worker::Execute() calls this, on the font
  // worker, with a heap for the shaping libraries and FreeType.
  void Perform(ShapeMemory memory) noexcept;

  // The bit that marks a handle from this class. PageGlyphs
  // (fonts/runtime_face.h) returns handles without it.
  static constexpr std::uint32_t kHandle = 0x80000000U;
  // Returns the handle of a glyph that Shape() returned, or nothing for any
  // other glyph. Picture() returns a handle's bitmap until ClearPage().
  std::optional<std::uint32_t> Handle(const draw::Glyph& glyph) const noexcept;
  std::span<const std::uint8_t> Picture(std::uint32_t handle) const noexcept;
  void ClearPage() noexcept;

 private:
  struct File {
    FontSources::File source;
    std::uint32_t family = 0;
    std::uint8_t style = 0;
  };
  // A bitmap of the page, with its bearings and its identity. The shaped word
  // has the advances, because they depend on a glyph's neighbors.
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
  // Shapes the word with the first font that has every character of it.
  void Prepare(ShapeMemory memory, std::span<PositionedGlyph> glyphs) noexcept;
  // Shapes a word with several fonts: the built-in script fonts, and the
  // partition's regular sans for the digits, the punctuation, and the Latin
  // letters.
  void Mixed(ShapeMemory memory, std::span<PositionedGlyph> glyphs) noexcept;
  // Finds or draws the bitmaps of `glyphs`, and adds them to `ink_` from
  // `offset`. `origin` is the width before them. After a failure, the page
  // keeps none of them.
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
  // The font of the last word, which stays mapped if it is small.
  std::optional<FontSources::View> current_;
  std::size_t currentFile_ = 0;
#ifdef BN_COMPACT_BOOK_FONTS
  static constexpr std::size_t kWord = 64, kLine = 512, kFragments = 64, kWidths = 8, kPictures = 256;
#else
  static constexpr std::size_t kWord = 256, kLine = 2048, kFragments = 512, kWidths = 256, kPictures = 768;
#endif
  std::size_t count_ = 0;
  // Draw() allocates these blocks in the memory for bitmaps, so a page without
  // such glyphs uses none of that memory.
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
  // The width of a word in one font and size.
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
}  // namespace bn::fonts
