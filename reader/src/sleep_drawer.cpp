#include "reader/sleep_drawer.h"

#include <algorithm>
#include <array>
#include <expected>
#include <string>
#include <string_view>

#include "reader/asleep_line.h"

namespace bn::reader {

bool SleepDrawer::BeginCover(const epub::Bundle& bundle) noexcept {
  if (!bundle.IsOpen() || bundle.Book().pictures == 0) {
    stream_.SendText("book: asleep: no book with pictures is open, so the screen shows a plain page");
    return false;
  }
  making_ = false;
  search_.Begin();
  return true;
}

SleepDrawer::Drawn SleepDrawer::Step(const Page& page, std::uint64_t until) noexcept {
  if (making_) {
    bool more = true;
    do {
      more = page.pictures.Step();
    } while (more && clock_.NowUs() < until);
    return more ? Drawn::kWorking : Drawn::kMade;
  }
  if (search_.Step(page.bundle)) {
    return Drawn::kWorking;
  }
  if (const std::optional<CoverSearch::Cover>& cover = search_.Found()) {
    if (BeginMaking(page, cover->number)) {
      return Drawn::kWorking;
    }
    stream_.SendText("book: asleep: the page has no room for the cover, so the screen shows a plain page");
    DrawPlain(page);
    return Drawn::kPlain;
  }
  stream_.SendText("book: asleep: the book has no cover, so the screen shows a plain page");
  DrawPlain(page);
  return Drawn::kPlain;
}

bool SleepDrawer::BeginMaking(const Page& page, std::uint16_t number) noexcept {
  bottom_ = drawer_.DrawCaption(AsleepLine(page.wake), panel_, page.margin);
  // A gap of a thirty-second of the room above the line keeps the cover off
  // the line under it.
  bottom_ -= std::max<std::int32_t>(bottom_ / 32, 1);
  page.pictures.Clear();
  const std::int32_t width = panel_.PageWidth() - (2 * page.margin);
  const std::int32_t height = bottom_ - page.margin;
  if (width <= 0 || height <= 0) {
    return false;
  }
  index_ = page.pictures.AddFitted(number, static_cast<std::uint16_t>(width), static_cast<std::uint16_t>(height));
  if (index_ == PagePictures::kNone) {
    return false;
  }
  page.pictures.BeginMaking();
  making_ = true;
  return true;
}

bool SleepDrawer::PlaceCover(const Page& page) noexcept {
  if (page.pictures.StateOf(index_) != PagePictures::State::kKept) {
    stream_.SendText("book: asleep: the cover cannot be shown, so the screen shows a plain page");
    DrawPlain(page);
    return false;
  }
  // Centered in the room above the line.
  const std::int32_t width = page.pictures.Width(index_);
  const std::int32_t height = page.pictures.Height(index_);
  const std::int32_t room = bottom_ - page.margin;
  static_cast<void>(panel_.PlacePicture(index_, (panel_.PageWidth() - width) / 2,
                                        page.margin + std::max<std::int32_t>((room - height) / 2, 0),
                                        static_cast<std::uint16_t>(width), static_cast<std::uint16_t>(height)));
  return true;
}

void SleepDrawer::DrawPlain(const Page& page) noexcept {
  std::string text;
  if (page.bundle.IsOpen()) {
    std::array<std::uint8_t, 160> room{};
    if (const std::expected<std::string_view, epub::BundleStatus> title =
            page.bundle.ReadString(epub::BundleString::kTitle, room);
        title && !title->empty()) {
      text += *title;
      text += ". ";
    }
    const std::size_t chapters = page.bundle.Book().documents;
    if (page.chapter && chapters > 0) {
      text += "Chapter " + std::to_string(*page.chapter + 1) + " of " + std::to_string(chapters) + ". ";
    }
  }
  // The page already has "Asleep" as its title, so it shows just the
  // instruction. The cover and the band show the whole line.
  auto instruction = AsleepLine(page.wake);
  instruction.remove_prefix(std::string_view("Asleep. ").size());
  text += instruction;
  page.pictures.Clear();
  drawer_.DrawNote("Asleep", text, panel_, page.margin);
}

void SleepDrawer::DrawBand(std::uint16_t margin, core::WakeGesture wake) noexcept {
  drawer_.DrawBand(AsleepLine(wake), panel_, margin);
}

}  // namespace bn::reader
