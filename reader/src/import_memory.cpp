#include "reader/import_memory.h"

namespace bn::reader {

bool ImportMemory::AllocateBeside(core::Clock& clock, bool making) const noexcept {
  if (pages.GivesUp()) {
    if (panel.Busy(clock.NowUs())) {
      return false;
    }
    diagnostics.SampleMemory("before_release_pages");
    pages.GivePagesUp(finder, drawer);
    diagnostics.SampleMemory("after_release_pages");
    stream.SendText(making ? "book: the viewer frees its pages' memory to make the book's bundle"
                           : "book: the viewer frees its pages' memory to import the chapter");
  }
  const bool allocated = importer.Allocate();
  diagnostics.SampleMemory(allocated ? "importer_allocated" : "importer_failed");
  return allocated;
}

bool ImportMemory::RetryWithoutPanel(bool making) const noexcept {
  diagnostics.SampleMemory("before_release_all");
  pages.GiveUpAll(panel, finder, drawer);
  diagnostics.SampleMemory("after_release_all");
  stream.SendText(making ? "book: the viewer frees all the memory it can to make the book's bundle"
                         : "book: the viewer frees all the memory it can to import the chapter");
  const bool allocated = importer.Allocate();
  if (!allocated) {
    diagnostics.SampleMemory("retry_failed");
  }
  return allocated;
}

bool ImportMemory::Restore() const noexcept {
  if (!pages.Out()) {
    return true;
  }
  diagnostics.SampleMemory("before_restore");
  const bool restored = pages.TakeBack(panel, finder, drawer);
  diagnostics.SampleMemory(restored ? "restored" : "restore_failed");
  return restored;
}

}  // namespace bn::reader
