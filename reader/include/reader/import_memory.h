#pragma once

#include "books/page_finder.h"
#include "books/shelf_importer.h"
#include "core/clock.h"
#include "core/trace_stream.h"
#include "reader/page_drawer.h"
#include "reader/page_memory.h"
#include "reader/viewer_diagnostics.h"
#include "ui/glyph_panel.h"

namespace bn::reader {

// A temporary view of the resources shared by both import paths.
// PageMemory records which buffers the viewer has released.
struct ImportMemory {
  PageMemory& pages;
  ui::GlyphPanel& panel;
  PageFinder& finder;
  PageDrawer& drawer;
  ShelfImporter& importer;
  ViewerDiagnostics& diagnostics;
  core::TraceStream& stream;

  // Keep the panel and the memory for bitmaps available for an import note. A
  // busy panel can still be reading pictures from the page.
  [[nodiscard]] bool AllocateBeside(core::Clock& clock, bool making) const noexcept;

  // Foreground only, after the panel finishes reading the note.
  [[nodiscard]] bool RetryWithoutPanel(bool making) const noexcept;

  // ShelfImporter releases its own allocations before this callback.
  [[nodiscard]] bool Restore() const noexcept;
};

}  // namespace bn::reader
