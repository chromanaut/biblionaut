#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "core/trace_stream.h"
#include "epub/import_reason.h"
#include "reader/book_note.h"
#include "reader/desk.h"
#include "reader/page_drawer.h"
#include "reader/page_finder.h"
#include "reader/page_pictures.h"
#include "reader/page_preparation.h"
#include "reader/shelf_importer.h"

namespace bn::reader {

// Reports what the viewer measured. Only the stream is retained
// between calls. See docs/viewer-diagnostics.md.
class ViewerDiagnostics final {
 public:
  explicit ViewerDiagnostics(core::TraceStream& stream) noexcept : stream_(stream) {}

  struct PageTimes {
    std::uint64_t openUs = 0;
    std::uint64_t pagedUs = 0;
    std::uint64_t drawnUs = 0;
    std::uint64_t picturedUs = 0;
    std::optional<PagePreparation::WorkAhead> ahead;
  };

  struct Page {
    std::string_view book;
    std::size_t chapter = 0;
    const layout::ChapterPage* text = nullptr;
    BookNote note = BookNote::kNone;
    epub::ImportReason reason = epub::ImportReason::kNone;
    ShelfImporter::NotImported notImported = ShelfImporter::NotImported::kFailed;
    std::string_view notOpened;
    bool asShown = false;
    GlyphPanel::Press press{};
  };

  void NewBook() noexcept { epubSaid_ = false; }
  void Pictures(const PagePictures& pictures, std::uint32_t total, const PageTimes& elapsed) noexcept;
  void Shown(const Page& page, const PageTimes& elapsed, const PageFinder& finder, const PageDrawer& drawer,
             const GlyphPanel& panel) const noexcept;
  void Faces(const Desk& desk) noexcept;

 private:
  core::TraceStream& stream_;
  std::size_t facesSaid_ = 0;
  bool epubSaid_ = false;
};

}  // namespace bn::reader
