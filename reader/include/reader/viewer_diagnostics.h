#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "books/book_page.h"
#include "books/page_finder.h"
#include "books/page_pictures.h"
#include "core/memory_probe.h"
#include "core/trace.h"
#include "core/trace_stream.h"
#include "reader/page_drawer.h"
#include "reader/page_preparation.h"
#include "ui/desk.h"

namespace bn::reader {

// Writes the book viewer's log lines about each page.
// docs/viewer-diagnostics.md lists them. It measures nothing itself, except the
// heap in SampleMemory(). Used by one task.
class ViewerDiagnostics final {
 public:
  explicit ViewerDiagnostics(core::TraceStream& stream) noexcept : stream_(stream) {}

  // The time that the viewer has used for a page since the reader requested it.
  struct PageTimes {
    std::uint64_t openUs = 0;      // To open the book and the chapter.
    std::uint64_t pagedUs = 0;     // To lay out the page.
    std::uint64_t drawnUs = 0;     // To draw its text.
    std::uint64_t picturedUs = 0;  // To make its pictures.
    // The work before the request, if the viewer prepared the page.
    std::optional<PagePreparation::WorkAhead> ahead;
  };

  struct Page {
    std::string_view book;  // The file name of the book.
    const BookPage& page;
    std::string_view notOpened;  // The reason for BookNote::kBookNotOpened.
    bool asShown = false;        // The page has the same lines as when the reader left the page.
    ui::GlyphPanel::Press press{};
  };

  // `probe` must outlast this object.
  void ObserveMemory(core::MemoryProbe& probe) noexcept { probe_ = &probe; }
  // Logs the free memory at `point`, a name for the log. Below trace level 3
  // this does nothing, because the search for the largest free block reads the
  // whole heap.
#if BN_TRACE_LEVEL >= 3
  void SampleMemory(std::string_view point) const noexcept;
#else
  void SampleMemory(std::string_view /*point*/) const noexcept {}
#endif

  // Call this when a book opens. The next Pictures() then logs the path of its
  // EPUB.
  void NewBook() noexcept { epubSaid_ = false; }
  // Logs the pictures of a page. `total` is the number of pictures in the book.
  void Pictures(const PagePictures& pictures, std::uint32_t total, const PageTimes& elapsed) noexcept;
  // Logs the page that the panel has shown.
  void Shown(const Page& page, const PageTimes& elapsed, const PageFinder& finder, const PageDrawer& drawer,
             const ui::GlyphPanel& panel) const noexcept;
  // Logs the typefaces that the fonts image holds, if their number has changed.
  void Faces(const ui::Desk& desk) noexcept;

 private:
  core::TraceStream& stream_;
  core::MemoryProbe* probe_ = nullptr;
  std::size_t facesSaid_ = 0;
  bool epubSaid_ = false;
};

}  // namespace bn::reader
