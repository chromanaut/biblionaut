#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "draw/font.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "layout/hyphenator.h"
#include "layout/line_placer.h"
#include "layout/paragraph_setter.h"
#include "ui/glyph_panel.h"

namespace bn::ui {

// Measures the text of the reader's own screens, such as labels and notes, and
// places it in a glyph panel. docs/screen-text.md explains the faces that it
// uses, and its limits.
//
// Get a Style each time you draw a screen, and pass it to the other functions.
// A line that is too long for its room begins at the room's left edge, even if
// it is centered or right-aligned. The width of a text is from the pen of its
// first glyph to the right edge of its last bitmap.
//
// Each call does all of its work before it returns, and measures some of the
// text several times, so use this class only for short texts.
//
// Used by one task.
class ScreenText final : private layout::GlyphSink, private layout::TextLineSink {
 public:
  enum class Weight : std::uint8_t { kRegular, kBold };
  enum class Slant : std::uint8_t { kUpright, kItalic };
  enum class Align : std::uint8_t { kLeft, kCenter, kRight };

  // A face, as its number in the measure (layout/face_setting.h), the height of
  // a line, and the distance from the top of a line to its baseline. A style is
  // valid until the setting gives the number to another face.
  struct Style {
    std::uint16_t number = 0;
    std::int32_t lineHeight = 1;
    std::int32_t baseline = 0;
  };

  // The horizontal space for a line, from `left` up to but not including
  // `right`, in the page's pixels.
  struct Room {
    std::int32_t left = 0;
    std::int32_t right = 0;

    // Returns the part of this room that the panel's rounded corners do not cut
    // off in the `height` rows from `top` on.
    Room InBand(const GlyphPanel& panel, std::int32_t top, std::int32_t height) const noexcept;
    // Returns the widest part of this room that has the middle of the page as
    // its own middle. Text centered in it is centered on the page.
    Room Middle(std::int32_t pageWidth) const noexcept;
  };

  // The tools of PlaceParagraph(): a setter that has no paragraph in progress,
  // and the hyphenator for the text's language. Either can be null. Without a
  // setter, PlaceParagraph() works like PlaceLines().
  struct PageSetter {
    layout::ParagraphSetter* setter = nullptr;
    layout::Hyphenator* hyphenator = nullptr;
  };

  static constexpr draw::FamilyId kInterface{draw::FaceRole::kUi};
  // The most bytes of a text that PlaceShortened() reads. It shortens every
  // longer text, even if the text would fit.
  static constexpr std::size_t kMostShortenedBytes = 160;

  // `setting` must use the same `measure`. Both must outlast this object.
  ScreenText(layout::FaceSetting& setting, layout::FaceMeasure& measure) noexcept;

  // Returns the style of a screen's own text, at the size in the fonts image
  // that is nearest to `size` pixels. It is upright if the image has no italic.
  Style StyleAt(std::uint16_t size, Weight weight, Slant slant = Slant::kUpright) noexcept;
  // Returns the style of a sample of a book: the typeface and the size that the
  // reader chose, even if the open book exchanges the typefaces.
  Style ReadingStyle() noexcept { return ReadingStyleAt(setting_.Size()); }
  // Returns the style of the header and the footer of a book's page.
  Style PageChromeStyle() noexcept;

  // Returns the width of `text` in pixels.
  std::int32_t Width(std::string_view text, const Style& style) noexcept;

  // Places `text` as one line in `room`, with the top of the line at `top`, and
  // leaves out the glyphs that cross the right edge. Returns the space of the
  // whole text, with the glyphs that it left out.
  Room Place(GlyphPanel& panel, std::string_view text, const Style& style, Room room, std::int32_t top,
             Align align = Align::kLeft) noexcept;
  // Works like Place(), but ends a text that does not fit with an ellipsis.
  // Places nothing if the ellipsis alone does not fit.
  Room PlaceShortened(GlyphPanel& panel, std::string_view text, const Style& style, Room room, std::int32_t top,
                      Align align = Align::kLeft) noexcept;
  // Breaks `text` into lines at its spaces, and places the lines that end at or
  // above `bottom`, the first with its top at `top`. Keeps each line clear of
  // the panel's rounded corners. Returns the number of lines placed.
  std::int32_t PlaceLines(GlyphPanel& panel, std::string_view text, const Style& style, Room room, std::int32_t top,
                          std::int32_t bottom, Align align = Align::kLeft) noexcept;
  // Places `text` as a page of a book shows a paragraph that the book does not
  // style, in the lines that end at or above `bottom`. All lines have the same
  // width, which is clear of the panel's rounded corners.
  void PlaceParagraph(GlyphPanel& panel, std::string_view text, const PageSetter& page, Room room, std::int32_t top,
                      std::int32_t bottom) noexcept;
  // Returns the number of lines that `text` needs in `room`. Ignores the
  // panel's rounded corners.
  std::int32_t CountLines(std::string_view text, const Style& style, Room room) noexcept;

  // Returns where the line of `text` that begins at `at` ends. The line has at
  // least one word, and then every word that still fits in `width`.
  std::size_t LineEnd(std::string_view text, std::size_t at, const Style& style, std::int32_t width) noexcept;

 private:
  // Measures or places one line from `pen` on: sets reach_, and places the
  // glyphs if panel_ is set.
  void Label(std::string_view text, const Style& style, std::int32_t pen) noexcept;
  Style ReadingStyleAt(std::uint16_t size) noexcept;
  // Returns `text` if it fits in `width`. Otherwise returns the longest start
  // of the text that fits with an ellipsis after it, in cut_, or an empty
  // string if the ellipsis alone does not fit.
  std::string_view Shortened(std::string_view text, const Style& style, std::int32_t width) noexcept;
  void OnGlyph(const draw::Glyph& glyph, std::int32_t pen, std::int32_t rise) noexcept override;
  void OnStep(const layout::GlyphSink::Step& step) noexcept override;
  // A screen's text has no inline pictures.
  void OnPicture(std::int32_t /*pen*/, std::uint16_t /*width*/) noexcept override {}
  // Receives each line of the paragraph from the setter, and places it.
  void OnLine(const layout::TextLine& line) noexcept override;

  layout::FaceSetting& setting_;
  layout::FaceMeasure& measure_;
  layout::LinePlacer placer_;
  // The right edge of the line's glyphs so far (OnGlyph()).
  std::int32_t reach_ = 0;
  // The panel on which OnGlyph() places the glyphs, or null if it only measures
  // them. Then the line's baseline, and the right edge that no glyph may cross.
  GlyphPanel* panel_ = nullptr;
  std::int32_t baseline_ = 0;
  std::int32_t right_ = 0;
  // The paragraph that PlaceParagraph() places. paragraphTop_ is the top of the
  // next line.
  std::string_view paragraph_;
  Style paragraphStyle_;
  Room paragraphRoom_;
  std::int32_t paragraphTop_ = 0;
  std::int32_t paragraphBottom_ = 0;
  bool paragraphJustified_ = false;
  // A shortened text, with its ellipsis.
  std::array<char, kMostShortenedBytes + 3> cut_{};
};

}  // namespace bn::ui
