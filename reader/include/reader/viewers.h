#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace bn::reader {

class App;
class BookViewer;
class Shell;
class ControlsViewer;
class DrawingViewer;
class TextViewer;

// Sets up each viewer in an application: allocates the viewer, with what it
// needs of the application's services (App::Device()) and its stream
// (App::Stream()), and gives it to the application to show in place of the
// test pattern (App::Show()). The application owns it from then on. An entry
// point calls the function of the viewer that its build switch or its
// environment requests, so a firmware built without a viewer's switch
// contains none of the viewer's code.
//
// Each viewer is one block of the heap; the drawing viewer itself uses 94 KB
// of memory.
//
// Each function returns the viewer, or null if there is no memory for it or
// the application already has a screen; the application then shows what it
// showed before. Call one of them, before App::Start(). Do not combine a
// viewer with the checks (checks/setup.h), which would use the card while
// the viewer reads from it.

// Shows the drawings in `folder` on storage, one at a time
// (reader/drawing_viewer.h). The first drawing appears once the panel is
// ready. With `tour`, the viewer shows the drawings twice by itself
// (DrawingViewer::Tour()).
const DrawingViewer* ViewDrawings(App& app, std::string_view folder, bool tour = false) noexcept;

// Shows the text of the card's /layout/paragraphs.txt, laid out in the faces
// of the fonts image (the services' `fonts`), a page at a time
// (reader/text_viewer.h). With `tour`, the viewer pages through the text by
// itself (TextViewer::Tour()).
const TextViewer* ViewText(App& app, bool tour = false) noexcept;

// Shows a page of controls that sets nothing, laid out in the faces of the
// fonts image (the services' `fonts`) (reader/controls_viewer.h).
const ControlsViewer* ViewControls(App& app) noexcept;

// The margin the book viewer leaves around a page of a book's text unless it
// is given another, in pixels, on every side: narrow, since the X4's frame
// matches its paper.
inline constexpr std::uint16_t kBookMargin = 8;

// Shows the books in the card's /books, a page at a time, laid out in the
// faces of the fonts image (the services' `fonts`) (reader/book_viewer.h).
// With `tour`, the viewer turns some pages of each book by itself
// (BookViewer::Tour()). The viewer starts by justifying lines as `justify`
// names: "ragged", "book" (as the book specifies) or "justified", whatever
// its settings keep; where `justify` is empty, as its settings keep, and
// ragged where it keeps none. For any other name, ViewBook() returns null
// and shows nothing. The viewer leaves `margin` pixels around a page's text,
// limited to a quarter of the panel's narrower side
// (BookViewer::MostMargin()). Without `margin`, it uses the saved margin
// or kBookMargin if the reader has never chosen one. With
// `chrome` false, its pages have no lines above and below their text
// (BookViewer::ShowPageChrome()). The viewer shows the application's battery
// level (App::Battery()), sets the device's light, and turns the buzz of its
// vibration motor on or off, where the device has them. On a device without
// PSRAM, where the importer does not fit beside the viewer, the viewer gives
// up memory to each import (BookViewer::GiveUpMemoryToImport()).
// On battery power the reader sleeps after `sleepAfterUs` microseconds
// without input. The default is BookViewer::kSleepAfterUs and 0 disables it.
const BookViewer* ViewBook(App& app, bool tour = false, std::string_view justify = {},
                           std::optional<std::uint32_t> margin = {}, bool chrome = true,
                           std::optional<std::uint64_t> sleepAfterUs = {}) noexcept;

// Same setup, with access to both screens for scripted input.
Shell* ViewBookShell(App& app, bool tour, std::string_view justify, std::optional<std::uint32_t> margin, bool chrome,
                     std::optional<std::uint64_t> sleepAfterUs) noexcept;

}  // namespace bn::reader
