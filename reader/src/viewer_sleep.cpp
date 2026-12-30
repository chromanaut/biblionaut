#include "reader/viewer_sleep.h"

#include <cstdint>

#include "core/log_line.h"
#include "settings/reader_settings.h"
#include "ui/glyph_panel.h"

namespace bn::reader {

bool ViewerSleep::WorkWaiting() const noexcept {
  return stage_ == Stage::kDrawingCover || stage_ == Stage::kSleeping || desk_.panel.WorkWaiting();
}

void ViewerSleep::Begin(SleepScreen screen, const SleepDrawer::Page& page, Page contents) noexcept {
  switch (screen) {
    case SleepScreen::kBand:
      if (Redrawing()) {
        // An unsuccessful search returned to idle without drawing a page.
        Redrawn(page, false);
        return;
      }
      if (contents == Page::kMissing) {
        stream_.SendText(
            "book: asleep: no page of the book is shown to put the band over, so the screen shows a plain page");
        break;
      }
      // Making room for the band's face can release faces the old list
      // depends on. Draw the book page again first in that case.
      if (contents == Page::kCurrent && desk_.fonts.Held() <= PageFinder::kKeptFaces) {
        Band(page);
      } else {
        stage_ = Stage::kRedrawing;
      }
      return;
    case SleepScreen::kCover:
      // The cover may have to be decoded from the EPUB and saved in the
      // picture cache, which is no work to begin with the battery empty.
      if (page.batteryEmpty) {
        stream_.SendText("book: asleep: the battery is empty, so the screen shows a plain page in place of the cover");
        break;
      }
      if (drawer_.BeginCover(page.bundle)) {
        finder_.MakeRoomForScreen();
        stage_ = Stage::kDrawingCover;
        return;
      }
      break;
    case SleepScreen::kPlain:
      break;
  }
  Plain(page);
}

void ViewerSleep::Redrawn(const SleepDrawer::Page& page, bool success) noexcept {
  if (success) {
    Band(page);
  } else {
    stream_.SendText("book: asleep: the page shown could not be drawn again, so the screen shows a plain page");
    Plain(page);
  }
}

void ViewerSleep::Plain(const SleepDrawer::Page& page) noexcept {
  finder_.MakeRoomForScreen();
  drawer_.DrawPlain(page);
  Show(SleepScreen::kPlain);
}

void ViewerSleep::Band(const SleepDrawer::Page& page) noexcept {
  drawer_.DrawBand(page);
  Show(SleepScreen::kBand);
}

void ViewerSleep::Show(SleepScreen screen) noexcept {
  core::LogLine line;
  line.Text("book: asleep, the screen shows ").Text(SleepScreenName(screen));
  stream_.SendText(line.View());
  desk_.panel.Show(screen == SleepScreen::kBand ? ui::GlyphPanel::Change::kTurn : ui::GlyphPanel::Change::kAnew);
  stage_ = Stage::kShowing;
}

ViewerSleep::Turn ViewerSleep::Step(const SleepDrawer::Page& page, std::uint64_t until) noexcept {
  switch (stage_) {
    case Stage::kDrawingCover:
      switch (drawer_.Step(page, until)) {
        case SleepDrawer::Drawn::kWorking:
          return Turn::kWorking;
        case SleepDrawer::Drawn::kMade:
          return Turn::kCoverReady;
        case SleepDrawer::Drawn::kPlain:
          Show(SleepScreen::kPlain);
          return Turn::kWorking;
      }
      break;
    case Stage::kShowing:
      // Keep the grays. Nothing will replace this page until wake.
      switch (desk_.panel.Tick(until, false)) {
        case ui::GlyphPanel::Turn::kShown:
          stage_ = Stage::kSleeping;
          return PowerDown();
        case ui::GlyphPanel::Turn::kFailed:
          return Turn::kPanelFailed;
        case ui::GlyphPanel::Turn::kIdle:
        case ui::GlyphPanel::Turn::kWorking:
        case ui::GlyphPanel::Turn::kWaiting:
          return Turn::kWorking;
      }
      break;
    case Stage::kSleeping:
      return PowerDown();
    case Stage::kAwake:
    case Stage::kRequested:
    case Stage::kRedrawing:
      break;
  }
  return Turn::kWorking;
}

void ViewerSleep::PlaceCover(const SleepDrawer::Page& page) noexcept {
  Show(drawer_.PlaceCover(page) ? SleepScreen::kCover : SleepScreen::kPlain);
}

ViewerSleep::Turn ViewerSleep::PowerDown() noexcept {
  if (desk_.display.Sleep()) {
    return Turn::kAsleep;
  }
  return desk_.display.Failed() ? Turn::kPanelFailed : Turn::kWorking;
}

}  // namespace bn::reader
