#pragma once

namespace bn::reader {
class App;
class ScreenSwitcher;
}  // namespace bn::reader

namespace bn::firmware {

// Only a USB-selected comparison runs. A fresh run resets the fixture
// alone. The matching resume boot keeps the files it left behind.
bool PreparePictureTrial() noexcept;
bool PictureTrialFinished(reader::App& app, reader::ScreenSwitcher& switcher) noexcept;

}  // namespace bn::firmware
