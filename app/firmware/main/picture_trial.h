#pragma once

namespace bn::reader {
class App;
class ScreenSwitcher;
}  // namespace bn::reader

namespace bn::firmware {

// The scripted reader (docs/render-check.md) turns pages of the sample book and
// logs what it shows.

// For a new run, writes the sample book and its settings to the card. For a
// resume, checks that the files of the previous run are on the card. Returns
// false if there is no command (glyph_trial.h), or if a file is missing, does
// not match, or cannot be written.
bool PreparePictureTrial() noexcept;
// Checks the page shown once the viewer is idle, and then presses the next
// button. Returns true when the run ends, also after a failure. The log states
// the result.
bool PictureTrialFinished(reader::App& app, reader::ScreenSwitcher& switcher) noexcept;

}  // namespace bn::firmware
