#pragma once

#include "core/clock.h"
#include "core/trace_stream.h"
#include "reader/glyph_panel.h"
#include "reader/page_drawer.h"
#include "reader/page_finder.h"
#include "reader/page_memory.h"
#include "reader/shelf_importer.h"
#include "reader/viewer_diagnostics.h"

namespace bn::reader {

// A temporary view of the resources shared by both import paths.
// PageMemory records which buffers the viewer has released.
struct ImportMemory {
  PageMemory& pages;
  GlyphPanel& panel;
  PageFinder& finder;
  PageDrawer& drawer;
  ShelfImporter& importer;
  ViewerDiagnostics& diagnostics;
  core::TraceStream& stream;

  // Keep the panel and letters available for an import note. A busy
  // panel can still be reading pictures from the page.
  [[nodiscard]] bool AllocateBeside(core::Clock& clock, bool making) const noexcept;

  // Foreground only, after the panel finishes reading the note.
  [[nodiscard]] bool RetryWithoutPanel(bool making) const noexcept;

  // ShelfImporter releases its own allocations before this callback.
  [[nodiscard]] bool Restore() const noexcept;
};

}  // namespace bn::reader
