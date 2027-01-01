#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace bn::reader {

class App;
class BookViewer;
class ScreenSwitcher;
class ControlsViewer;
class DrawingViewer;

// Each of these functions allocates a viewer as one block of the heap, passes it
// the services and the stream of `app`, and makes it the application's screen
// (App::Show()). The application then owns the viewer.
//
// A function returns null if the heap has no room for the viewer, or if the
// application already has a screen. Call only one of them, before App::Start(),
// and do not also add a check (checks/setup.h), because both would use the card.
//
// An entry point calls only the function that its build switch or its
// environment requests, so a firmware contains only the code of that viewer.

// Shows the drawings and pictures in `folder` on the card, one at a time
// (trials/drawing_viewer.h). With `tour`, the viewer shows them twice without
// any press (DrawingViewer::Tour()).
const DrawingViewer* ViewDrawings(App& app, std::string_view folder, bool tour = false) noexcept;

// Shows a page of controls that change no setting (trials/controls_viewer.h).
const ControlsViewer* ViewControls(App& app) noexcept;

// The default margin on each side of a page's text, in pixels.
inline constexpr std::uint16_t kBookMargin = 8;

// Shows the library and the books in the card's /books folder
// (app/screen_switcher.h, reader/book_viewer.h).
//
// `tour`: the viewer shows some pages of each book without any press
// (BookViewer::Tour()).
// `justify`: "ragged", "book" (as the book specifies), or "justified", which
// override the saved setting. If it is empty, the viewer uses the saved setting,
// or "ragged" without one. For any other text, this returns null.
// `margin`: the margin in pixels, which overrides the saved one. The viewer
// limits it (TextChoices::MostMargin()). Without it, the viewer uses the saved
// margin, or kBookMargin if the reader has not chosen one.
// `chrome`: whether pages have a header and a footer
// (BookViewer::ShowPageChrome()).
// `sleepAfterUs`: the time without input after which the device sleeps on its
// battery, or 0 for never. The default is BookViewer::kSleepAfterUs.
const BookViewer* ViewBook(App& app, bool tour = false, std::string_view justify = {},
                           std::optional<std::uint32_t> margin = {}, bool chrome = true,
                           std::optional<std::uint64_t> sleepAfterUs = {}) noexcept;

// Does the same as ViewBook(), but returns the switcher, for code that also
// needs the library or the workspace.
ScreenSwitcher* ViewBookSwitcher(App& app, bool tour, std::string_view justify, std::optional<std::uint32_t> margin,
                                 bool chrome, std::optional<std::uint64_t> sleepAfterUs) noexcept;

}  // namespace bn::reader
