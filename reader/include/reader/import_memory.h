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

// Makes room in memory for the importer, and restores the viewer's memory after
// an import (docs/import-memory.md). It holds only references, so the viewer
// creates an ImportMemory for each call. PageMemory records what the viewer has
// freed.
struct ImportMemory {
  PageMemory& pages;
  ui::GlyphPanel& panel;
  PageFinder& finder;
  PageDrawer& drawer;
  ShelfImporter& importer;
  ViewerDiagnostics& diagnostics;
  core::TraceStream& stream;

  // Allocates the importer. On a device without PSRAM, first frees the memory
  // of the pages. It keeps the panel's memory and the memory for bitmaps, so
  // that the viewer can still draw a note. Returns false if the importer does
  // not fit. Without PSRAM, it also returns false if the panel is busy, because
  // the panel may still read the page's pictures. `making` is whether the
  // import makes a new bundle, for the log.
  [[nodiscard]] bool AllocateBeside(core::Clock& clock, bool making) const noexcept;

  // Frees the rest of the viewer's memory, and allocates the importer. Call it
  // after AllocateBeside() has failed, for an import that the reader waits for,
  // and only once the panel has read all of the note.
  [[nodiscard]] bool RetryWithoutPanel(bool making) const noexcept;

  // Allocates again the memory that the other functions freed. Free the
  // importer first, as ShelfImporter::EndAndRestore() does. Returns false if an
  // allocation fails.
  [[nodiscard]] bool Restore() const noexcept;
};

}  // namespace bn::reader
