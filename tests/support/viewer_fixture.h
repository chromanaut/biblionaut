#pragma once

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "bundle_builder.h"
#include "core/block_file.h"
#include "core/byte_map.h"
#include "core/haptics.h"
#include "core/light.h"
#include "core/slot_file.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "display_fakes.h"
#include "draw/font.h"
#include "epub/bundle.h"
#include "epub/css.h"
#include "epub/import_reason.h"
#include "epub/memory_budget.h"
#include "epub/place_file.h"
#include "epub/segment.h"
#include "epub/style_values.h"
#include "font_image.h"
#include "hw/plane_panel.h"
#include "layout/reading_choices.h"
#include "picture_books.h"
#include "png_builder.h"
#include "reader/battery_level.h"
#include "reader/book_importer.h"
#include "reader/book_viewer.h"
#include "reader/card_paths.h"
#include "reader/menu_drawer.h"
#include "reader/reader_settings.h"
#include "reader/settings_file.h"
#include "reader/shell.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "test_books.h"
#include "trace_fakes.h"

// What the book viewer's tests share (tests/unit/reader/book_viewer*_test.cpp):
// a viewer over a simulated panel, a card in memory and a fonts image written
// for the tests, with the books that the tests give it.

namespace bn::test::viewer {

using bn::core::Button;
using bn::core::InputEvent;
using bn::core::InputEventKind;
using bn::core::RefreshMode;
using bn::epub::BlockStyle;
using bn::epub::ChapterState;
using bn::epub::ImportReason;
using bn::epub::RunStyle;
using bn::epub::SavedPlace;
using bn::reader::BookViewer;
using bn::test::BookChapter;
using bn::test::BookParagraph;
using bn::test::FakeDisplay;
using bn::test::ImageFace;
using Op = FakeDisplay::Op;
using State = BookViewer::State;

// A clock that advances a little each time it is read, so that whatever the
// viewer times takes some time.
class SteppingClock final : public bn::core::Clock {
 public:
  std::uint64_t NowUs() noexcept override {
    now += step;
    return now;
  }
  std::uint64_t now = 0;
  std::uint64_t step = 10;
};

// The margin that most tests pass to the viewer, which the places that they
// look for assume. The application passes the viewer a margin that it chooses.
inline constexpr int kMargin = 24;
// How far the spacing limits, at the defaults that the person reading can
// change, let a book's spacing reach on the page of 192 by 352 that most of
// these tests read on. Some tests rely on their page's spacing being within
// these limits.
inline constexpr bn::layout::SpacingLimits kSpacing{};
inline constexpr int kMostMargin = (192 * kSpacing.mostMargin) / 1000;
inline constexpr int kMostIndent = (192 * kSpacing.mostIndent) / 1000;
inline constexpr int kMostSpace = (352 * kSpacing.mostSpace) / 1000;
inline constexpr std::uint8_t kSerif = 0;
inline constexpr std::uint8_t kSans = 1;
inline constexpr std::uint8_t kMono = 2;
inline constexpr std::uint8_t kFallback = 3;
inline constexpr std::uint8_t kRegular = 0;

// How wide and high a letter's picture is in a face. It is two fifths of the
// size wide, plus a pixel for each style in turn, and half the size high, plus
// a pixel in the sans and two in the monospace face. So a glyph on a page shows
// which face it belongs to.
inline int WidthIn(std::uint8_t style, int size) { return (size * 2 / 5) + style; }
inline int HeightIn(std::uint8_t role, int size) { return (size / 2) + role; }

// A face with the letters a to z, each advancing the pen half the size; a y
// three pixels taller than the rest; a space of a quarter of the size; a
// hyphen; an ascent of four fifths of the size, a descent of a quarter, and a
// line height of one and a fifth times the size. A face of the serif or the
// sans also has a small capital x, four pixels wider than its x, which advances
// the pen as far.
inline ImageFace TestFace(std::uint8_t role, std::uint8_t style, std::uint16_t size) {
  ImageFace face = bn::test::EmptyFace(role, style, size);
  face.ascent = static_cast<std::int16_t>(size * 4 / 5);
  face.descent = static_cast<std::int16_t>(size / 4);
  face.lineHeight = static_cast<std::uint16_t>(size * 6 / 5);
  const auto width = static_cast<std::uint8_t>(WidthIn(style, size));
  const auto height = static_cast<std::uint8_t>(HeightIn(role, size));
  for (std::uint32_t letter = 'a'; letter <= 'z'; ++letter) {
    face.glyphs[letter] = bn::test::Block(static_cast<std::uint16_t>(size * 2), width, height, 3);
  }
  face.glyphs['y'] =
      bn::test::Block(static_cast<std::uint16_t>(size * 2), width, static_cast<std::uint8_t>(height + 3), 2);
  face.glyphs[' '] = bn::test::Blank(size);
  face.glyphs['-'] = bn::test::Block(size, 5, 2);
  if (role == kSerif || role == kSans) {
    face.glyphs[bn::draw::kFirstSmallCapital + ('x' - 'a')] =
        bn::test::Block(static_cast<std::uint16_t>(size * 2), static_cast<std::uint8_t>(width + 4), height, 3);
  }
  return face;
}

// The serif in its four styles, the sans, the monospace face and the
// fallback, each at 20 and 30.
inline std::vector<ImageFace> TestFaces() {
  std::vector<ImageFace> faces;
  for (const std::uint16_t size : {std::uint16_t{20}, std::uint16_t{30}}) {
    for (std::uint8_t style = 0; style < 4; ++style) {
      faces.push_back(TestFace(kSerif, style, size));
    }
    faces.push_back(TestFace(kSans, kRegular, size));
    faces.push_back(TestFace(kMono, kRegular, size));
    ImageFace fallback = bn::test::EmptyFace(kFallback, kRegular, size);
    fallback.glyphs['#'] = bn::test::Block(static_cast<std::uint16_t>(size * 2), 3, 3, 3);
    faces.push_back(fallback);
  }
  return faces;
}

// The same faces, where each of the serif's and the sans's also has the
// digits, a tilde and a percent sign, as wide as a letter, and an ellipsis two pixels
// wider, for the lines above and below a page. In the other faces, a list's
// marker that is a number has nothing to draw.
inline std::vector<std::uint8_t> ImageWithDigits() {
  std::vector<ImageFace> faces = TestFaces();
  for (ImageFace& face : faces) {
    if (face.role != kSerif && face.role != kSans) {
      continue;
    }
    const auto advance = static_cast<std::uint16_t>(face.size * 2);
    const auto width = static_cast<std::uint8_t>(WidthIn(face.style, face.size));
    const auto height = static_cast<std::uint8_t>(HeightIn(face.role, face.size));
    for (std::uint32_t digit = '0'; digit <= '9'; ++digit) {
      face.glyphs[digit] = bn::test::Block(advance, width, height, 3);
    }
    face.glyphs['~'] = bn::test::Block(advance, width, height, 3);
    face.glyphs['%'] = bn::test::Block(advance, width, height, 3);
    face.glyphs['/'] = bn::test::Block(advance, width, height, 3);
    face.glyphs[0x2026] = bn::test::Block(advance, static_cast<std::uint8_t>(width + 2), height, 3);
  }
  return bn::test::FontImageBytes(faces);
}

// Lengths as a block's record has them.
inline bn::epub::StyleLength Ems(int sixtyFourths) {
  bn::epub::StyleLength length;
  length.em = static_cast<std::int16_t>(sixtyFourths);
  return length;
}

inline BlockStyle Aligned(bn::epub::StyleAlign align) {
  BlockStyle style;
  style.has = bn::epub::kBlockAlign;
  style.align = bn::epub::AlignNumber(align);
  return style;
}

// A style that puts its block in a cell of a table of two columns at the start
// of a chapter, one block to each cell. The blocks at which its row and its
// table begin follow from that.
inline BlockStyle InCell(std::uint16_t row, std::uint16_t column, BlockStyle style = {}) {
  style.has = static_cast<std::uint16_t>(std::uint32_t{style.has} | std::uint32_t{bn::epub::kBlockTable} |
                                         std::uint32_t{bn::epub::kBlockTableStart});
  style.row = row;
  style.column = column;
  style.rowSpan = 1;
  style.columnSpan = 1;
  style.tableDepth = 1;
  style.rowStart = column;
  style.tableStart = static_cast<std::uint16_t>((2 * row) + column);
  style.tableColumns = row == 0 ? 0 : 2;
  return style;
}

inline RunStyle RunOf(std::uint16_t bits, bn::epub::CssFamilyClass family = bn::epub::CssFamilyClass::kUnset) {
  RunStyle run;
  run.bits = bits;
  run.familyClass = std::to_underlying(family);
  return run;
}

// A chapter of `count` paragraphs of one line each: "xx".
inline BookChapter Short(std::size_t count) {
  BookChapter chapter;
  for (std::size_t i = 0; i < count; ++i) {
    chapter.blocks.push_back(BookParagraph("xx"));
  }
  return chapter;
}

// A chapter whose second page ends early. Nine paragraphs of one line fill a
// page. Four more follow, then a block of six lines that requests to be kept
// together, for which the four leave no room, and then twenty more paragraphs
// of one line each.
inline BookChapter EndsEarly() {
  BlockStyle keep;
  keep.has = bn::epub::kBlockBreaking;
  keep.breaking = bn::epub::kBreakKeepTogether;
  std::string text;
  for (int word = 0; word < 30; ++word) {
    text += "xx ";
  }
  text.pop_back();
  BookChapter chapter = Short(13);
  chapter.blocks.push_back(BookParagraph(text, keep));
  for (int block = 0; block < 20; ++block) {
    chapter.blocks.push_back(BookParagraph("xx"));
  }
  return chapter;
}

// A chapter of which the importer could import nothing, for `reason`.
inline BookChapter Refused(ImportReason reason) {
  BookChapter chapter;
  chapter.state = ChapterState::kRefused;
  chapter.reason = std::to_underlying(reason);
  return chapter;
}

// A chapter of `count` paragraphs as Short() has, cut short after them for
// `reason`.
inline BookChapter CutShort(std::size_t count, ImportReason reason) {
  BookChapter chapter = Short(count);
  chapter.state = ChapterState::kCutShort;
  chapter.reason = std::to_underlying(reason);
  return chapter;
}

struct Fixture {
  explicit Fixture(std::uint64_t turnWaitUs = 0) : planes(display, clock, turnWaitUs) {
    image = bn::test::FontImageBytes(TestFaces());
    display.present = true;
    display.levels = 4;
    // A page of 192 by 352 for the text inside the margin of 24: nine lines of
    // the serif at 30.
    display.Resize({.width = 240, .height = 400});
    EXPECT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    EXPECT_EQ(storage.MakeDirectory("/books"), bn::core::StorageStatus::kOk);
    EXPECT_EQ(bn::core::MakeDirectories(storage, bn::reader::kBundleFolder), bn::core::StorageStatus::kOk);
  }

  // The paths of the EPUB, the bundle and the place of the book `name`: its
  // EPUB is NAME.epub in the books folder.
  static std::string EpubOf(const std::string& name) { return "/books/" + name + ".epub"; }
  static std::string BundleOf(const std::string& name) {
    return std::string(bn::reader::kBundleFolder) + "/" + bn::reader::BundleName(EpubOf(name));
  }
  static std::string PlaceOf(const std::string& name) {
    return std::string(bn::reader::kPlaceFolder) + "/" + bn::reader::BundleName(EpubOf(name));
  }

  // The book `name`: a bundle of `chapters`, and an EPUB in the books folder
  // that the bundle records as the one it was built from. The EPUB is a book
  // of one chapter that the bundle does not reflect, unless the test has put
  // another there already. Without `about`, the bundle records the importer's
  // own rules, so that the viewer does not make it again from that EPUB.
  void Book(const std::string& name, const std::vector<BookChapter>& chapters, std::size_t cut = 700,
            const std::optional<bn::epub::BundleBook>& about = {}, std::string_view language = {},
            const bn::test::BookTables& tables = {}) {
    if (!storage.Has(EpubOf(name))) {
      storage.Put(EpubOf(name), bn::test::Epub(bn::test::BookOfChapters(1, 1)));
    }
    bn::epub::BundleBook book = about.value_or(bn::test::MadeUnderTheImportersRules());
    std::vector<bn::epub::BundleFile> records;
    bn::epub::BundleBook described;
    ASSERT_TRUE(bn::test::DescribeEpub(storage, EpubOf(name), {}, described, records));
    book.epubBytes = described.epubBytes;
    book.epubModified = described.epubModified;
    book.epubDirectoryChecksum = described.epubDirectoryChecksum;
    ASSERT_TRUE(bn::test::WriteBundle(storage, BundleOf(name), chapters, cut, book, {}, language, tables));
  }
  // A book of `chapters` chapters of `lines` lines "xx" each. Puts its EPUB at
  // `epub` unless one is there already, and has the book importer build its
  // bundle and import only the chapters in `imported`.
  void EpubBook(const std::string& name, const std::string& epub, std::size_t chapters, std::size_t lines,
                const std::vector<std::size_t>& imported = {}) {
    ASSERT_EQ(epub, EpubOf(name));
    if (!storage.Has(epub)) {
      storage.Put(epub, bn::test::Epub(bn::test::BookOfChapters(chapters, lines)));
    }
    bn::reader::BookImporter importer(storage, bn::epub::kBudgetWithoutPsram);
    ASSERT_TRUE(importer.OpenBook(epub));
    while (importer.Step()) {
    }
    ASSERT_TRUE(importer.BeginBundle(BundleOf(name), storage.entries.at(epub).modified, "a test"));
    while (importer.Step()) {
    }
    ASSERT_EQ(importer.CurrentState(), bn::reader::BookImporter::State::kBookOpen);
    if (imported.empty()) {
      return;
    }
    ASSERT_TRUE(importer.BeginAdding(BundleOf(name)));
    while (importer.Step()) {
    }
    for (const std::size_t chapter : imported) {
      ASSERT_TRUE(importer.BeginChapter(chapter));
      while (importer.Step()) {
      }
      ASSERT_EQ(importer.CurrentState(), bn::reader::BookImporter::State::kAdding);
    }
  }
  // What the bundle of the book `name` records about its book.
  bn::epub::BundleBook AboutOf(const std::string& name) {
    alignas(4) std::array<std::uint8_t, 4096> fileBuffer{};
    alignas(4) std::array<std::uint8_t, 4096> page{};
    bn::core::BlockFile file{fileBuffer};
    bn::epub::Bundle bundle{page};
    if (file.Open(storage, BundleOf(name), bn::core::OpenMode::kRead) != bn::core::StorageStatus::kOk ||
        bundle.Open(file) != bn::epub::BundleStatus::kOk) {
      ADD_FAILURE() << "the bundle could not be read";
    }
    return bundle.Book();
  }
  // Makes the bundle of the book `name` one of another version of the format.
  void OtherVersion(const std::string& name) {
    std::vector<std::uint8_t> bytes = storage.Contents(BundleOf(name));
    ASSERT_GT(bytes.size(), 4U);
    bytes[4] = static_cast<std::uint8_t>(bytes[4] + 1);  // The format's number.
    storage.Put(BundleOf(name), bytes);
  }
  // The state that the bundle of the book `name` records for chapter `chapter`.
  bn::epub::ChapterState StateOf(const std::string& name, std::size_t chapter) {
    alignas(4) std::array<std::uint8_t, 4096> fileBuffer{};
    alignas(4) std::array<std::uint8_t, 4096> page{};
    bn::core::BlockFile file{fileBuffer};
    bn::epub::Bundle bundle{page};
    bn::epub::BundleChapter record;
    if (file.Open(storage, BundleOf(name), bn::core::OpenMode::kRead) != bn::core::StorageStatus::kOk ||
        bundle.Open(file) != bn::epub::BundleStatus::kOk ||
        bundle.ReadChapter(chapter, record) != bn::epub::BundleStatus::kOk) {
      ADD_FAILURE() << "the bundle could not be read";
    }
    return record.state;
  }
  // Advances the clock by `us`, then runs the loop until it settles (Settle()).
  void Wait(std::uint64_t us) {
    clock.now += us;
    Settle();
  }
  // Where a book was left, as its place file records it.
  std::expected<SavedPlace, bn::epub::PlaceStatus> Left(const std::string& name) {
    bn::epub::PlaceFile file(storage);
    return file.Read(PlaceOf(name));
  }
  std::string LeftAt(const std::string& name) {
    const std::expected<SavedPlace, bn::epub::PlaceStatus> place = Left(name);
    if (!place) {
      return "nowhere";
    }
    return "chapter " + std::to_string(place->chapter + 1) + " at " + std::to_string(place->block) + "+" +
           std::to_string(place->into);
  }
  // The books on the card, in the order of their names, as the library lists
  // them: none where the card cannot be read.
  std::vector<std::string> CardBooks() {
    std::vector<std::string> books;
    bn::core::DirectoryHandle directory = bn::core::kNoDirectory;
    if (storage.OpenDirectory(bn::reader::kBooksFolder, directory) != bn::core::StorageStatus::kOk) {
      return books;
    }
    std::array<char, bn::core::Storage::kMaxPath> name{};
    std::size_t length = 0;
    bn::core::FileInfo info;
    while (storage.NextInDirectory(directory, name, length, info) == bn::core::StorageStatus::kOk && length != 0) {
      const std::string_view found(name.data(), length);
      if (!info.isDirectory && bn::reader::IsBookName(found)) {
        books.emplace_back(found);
      }
    }
    storage.CloseDirectory(directory);
    std::ranges::sort(books);
    return books;
  }
  // The place of the viewer's book among CardBooks(), or how many there are
  // where the card does not hold it.
  std::size_t BookPlace() {
    const std::vector<std::string> books = CardBooks();
    return static_cast<std::size_t>(std::ranges::find(books, viewer->BookName()) - books.begin());
  }
  // Close the shelf's files before a test replaces a book on the card.
  void Stop() {
    viewer = nullptr;
    shell.reset();
  }
  // A new viewer, as at a new start, over the same card.
  void StartAgain() {
    sink.received.clear();
    Start();
    Settle();
  }
  void Start() {
    Stop();
    map = pages == 0 ? std::make_unique<bn::core::MemoryByteMap>(image)
                     : std::make_unique<bn::core::MemoryByteMap>(image, kPageBytes, pages);
    shell = std::make_unique<bn::reader::Shell>(planes, clock, storage, stream, *map, defaultLanguage, margin,
                                                budget ? *budget : bn::epub::kBudgetWithoutPsram);
    viewer = &shell->Book();
    if (tour) {
      viewer->Tour();
    }
    if (giveUpMemory) {
      viewer->GiveUpMemoryToImport();
    }
    // The viewer draws the page after ahead into the list only where a test
    // requests it. The other tests read the list as it holds the page shown.
    viewer->DrawAhead(drawAhead);
    viewer->LayoutDuringRefresh(layoutDuringRefresh);
    // The viewer imports chapters ahead only where a test requests it. The
    // other tests count what an import at the press does.
    viewer->ImportAhead(importAhead);
    // The viewer draws the lines above and below a page only where a test
    // requests it. The other tests place the page's text from the margin.
    viewer->PageLines(pageLines);
    if (battery != nullptr) {
      viewer->ShowBattery(battery);
    }
    shell->Device().UseLight(light);
    shell->Device().UseHaptics(haptics);
    if (justification) {
      viewer->Justify(*justification);
    }
    if (openFirst) {
      shell->OpenFirstIfMissing();
    }
    shell->Start();
  }
  // Runs turns of the loop until the viewer requests nothing more of the panel
  // and has no work waiting. The panel finishes at once whatever the viewer
  // passes it.
  int Settle(int most = 200000) {
    int quiet = 0;
    for (int turn = 0; turn < most; ++turn) {
      display.busy = false;
      const std::size_t calls = display.calls.size();
      shell->Tick();
      if (viewer->CurrentState() != State::kReady) {
        return turn;
      }
      quiet = display.calls.size() == calls && !display.busy && !shell->WorkWaiting() ? quiet + 1 : 0;
      if (quiet > 5) {
        return turn;
      }
    }
    ADD_FAILURE() << "never settled";
    return most;
  }
  void Send(Button button, InputEventKind kind) {
    shell->OnInput(InputEvent{.timeUs = clock.now, .button = button, .kind = kind});
  }
  // A button pressed and released, and one held before it is released.
  void Press(Button button) {
    Send(button, InputEventKind::kPress);
    Send(button, InputEventKind::kRelease);
  }
  void Hold(Button button) {
    Send(button, InputEventKind::kPress);
    Send(button, InputEventKind::kHold);
    Send(button, InputEventKind::kRelease);
  }
  void Go(Button button) {
    Press(button);
    Settle();
  }
  // A finger that lands at `across` and `down`, in thousandths of the page;
  // or, with `kind`, that slides or lifts there.
  void Touch(std::uint16_t across, std::uint16_t down, InputEventKind kind = InputEventKind::kTouch) {
    shell->OnInput(
        InputEvent{.timeUs = clock.now, .button = Button::kConfirm, .kind = kind, .across = across, .down = down});
  }
  void SwipeDown() {
    Touch(500, 30);
    Touch(500, 400, InputEventKind::kTouchMove);
    Touch(500, 400, InputEventKind::kTouchLift);
  }
  // A finger that lands in the middle of the row of item `index` of the menu
  // shown, which must show it; or on Back.
  void TouchItem(std::size_t index) {
    const bn::reader::MenuDrawer::Spots& spots =
        shell->Library() ? shell->Library()->Spots() : viewer->ShownMenuSpots();
    const bn::reader::PartSpots::Row& row = spots.parts.rows.at(index - spots.first);
    TouchAt(viewer->PageWidth() / 2, (row.top + row.bottom) / 2);
  }
  void TouchBack() { TouchAt(viewer->PageWidth() - 1, 1); }
  // A finger that lands on the pixel at `x` and `y`, rounded up to the next
  // thousandth of the page.
  void TouchAt(std::int32_t x, std::int32_t y) {
    const std::int32_t width = viewer->PageWidth();
    const std::int32_t height = viewer->PageHeight();
    Touch(static_cast<std::uint16_t>(((x * 1000) + width - 1) / width),
          static_cast<std::uint16_t>(((y * 1000) + height - 1) / height));
  }
  // Opens the menu and, in each list shown in turn, moves the mark down to the
  // item whose text begins with the next string of `path` and chooses it. Then,
  // unless `leaveOpen`, closes the menu with back if it is still open. Returns
  // false if an item was not found.
  bool Choose(const std::vector<std::string>& path, bool leaveOpen = false) {
    Go(Button::kConfirm);
    for (const std::string& wanted : path) {
      if (const auto* library = shell->Library()) {
        // The row shows the book's title: its file is what a test names.
        const auto& list = library->List();
        const std::size_t books = library->Books().MenuCount(0);
        std::size_t tries = 0;
        while (tries < books && !library->Books().NameAt(list.Mark()).starts_with(wanted)) {
          Go(Button::kDown);
          ++tries;
        }
        if (tries == books) {
          return false;
        }
        Go(Button::kConfirm);
        continue;
      }
      if (!viewer->MenuOpen()) {
        return false;
      }
      bool found = false;
      for (std::size_t tries = 0; tries < viewer->ShownMenuCount(); ++tries) {
        if (viewer->ShownMenuLabel(viewer->ShownMenuMark()).starts_with(wanted)) {
          found = true;
          break;
        }
        Go(Button::kDown);
      }
      if (!found) {
        return false;
      }
      Go(Button::kConfirm);
    }
    while (!leaveOpen && viewer->MenuOpen()) {
      Go(Button::kBack);
    }
    return true;
  }
  // Opens the menu's Text page, sets the row labeled `row` to `value` there,
  // and, unless `leaveOpen`, closes the menu. The presses that change the row
  // come at once, so the viewer lays text out only in the value they end at.
  // Returns false if the page has no such row or the row no such value.
  bool ChooseText(const std::string& row, const std::string& value, bool leaveOpen = false) {
    if (!Choose({"Text"}, true) || !viewer->TextOpen()) {
      return false;
    }
    const auto marked = [this] { return viewer->ShownMenuText(viewer->ShownMenuMark()); };
    for (std::size_t tries = 0; tries < viewer->ShownMenuCount() && marked().label != row; ++tries) {
      Go(Button::kDown);
    }
    for (const Button button : {Button::kRight, Button::kLeft}) {
      for (int tries = 0; tries < 8 && marked().value != value; ++tries) {
        Press(button);
      }
    }
    const bool set = marked().label == row && marked().value == value;
    Settle();
    while (!leaveOpen && viewer->MenuOpen()) {
      Go(Button::kBack);
    }
    return set;
  }
  // Runs turns of the loop until another page has been shown, and no more.
  void TickUntilShown() {
    const std::size_t shown = viewer->Shown();
    for (int turn = 0; turn < 200000 && viewer->Shown() == shown; ++turn) {
      display.busy = false;
      shell->Tick();
    }
  }
  // Runs turns of the loop until the panel begins another refresh. The fake
  // panel is then busy with it until the test clears `display.busy`.
  void TickUntilRefreshing() const {
    const std::size_t refreshes = display.Count(Op::kRefresh);
    for (int turn = 0; turn < 200000 && display.Count(Op::kRefresh) == refreshes; ++turn) {
      shell->Tick();
    }
  }
  // Runs turns of the loop while the panel stays busy.
  void TickWhileBusy() const {
    for (int turn = 0; turn < 50; ++turn) {
      shell->Tick();
    }
  }
  // Runs turns of the loop, one band of the panel to a turn, until the panel is
  // writing rows of a page.
  void TickUntilWritten() {
    const std::uint64_t step = clock.step;
    clock.step = 30000;
    const std::size_t written = display.Count(Op::kWrite);
    for (int turn = 0; turn < 1000 && display.Count(Op::kWrite) == written; ++turn) {
      shell->Tick();
    }
    clock.step = step;
  }
  std::vector<std::string> Lines() const {
    std::vector<std::string> lines;
    for (const bn::test::StreamItem& item : bn::test::ParseStream(sink.received)) {
      if (item.isFrame && item.type == bn::core::FrameType::kText) {
        lines.push_back(item.Text());
      }
    }
    return lines;
  }
  std::vector<std::string> LinesThatBegin(const std::string& with) const {
    std::vector<std::string> lines;
    for (const std::string& line : Lines()) {
      if (line.rfind(with, 0) == 0) {
        lines.push_back(line);
      }
    }
    return lines;
  }
  std::string AllLines() const {
    std::string all;
    for (const std::string& line : Lines()) {
      all += line + "\n";
    }
    return all;
  }
  bool Said(const std::string& part) const {
    const std::vector<std::string> lines = Lines();
    return std::any_of(lines.begin(), lines.end(),
                       [&part](const std::string& line) { return line.find(part) != std::string::npos; });
  }
  // The pages shown, each as "chapter 1 at 0+0".
  std::vector<std::string> PagesSaid() const {
    std::vector<std::string> said;
    for (const std::string& line : LinesThatBegin("book: chapter ")) {
      if (line.find(" at ") != std::string::npos) {
        said.push_back(line.substr(6, line.find(',') - 6));
      }
    }
    return said;
  }
  // The refreshes that showed pages in black and white, in turn.
  std::vector<RefreshMode> Refreshes() const {
    std::vector<RefreshMode> modes;
    for (const FakeDisplay::Call& call : display.calls) {
      if (call.op == Op::kRefresh) {
        modes.push_back(call.mode);
      }
    }
    return modes;
  }
  std::string Where() const {
    return "chapter " + std::to_string(viewer->Chapter() + 1) + " at " + std::to_string(viewer->First().block) + "+" +
           std::to_string(viewer->First().into);
  }
  // Where in the image the pictures of the glyphs whose tops are at `top`
  // are, from the left: each character has its own.
  std::vector<std::uint32_t> PicturesAt(int top, int before = INT32_MAX) const {
    std::vector<std::pair<int, std::uint32_t>> placed;
    for (const BookViewer::Placed& glyph : viewer->Glyphs()) {
      if (glyph.y == top && glyph.x < before) {
        placed.emplace_back(glyph.x, glyph.picture);
      }
    }
    std::ranges::sort(placed);
    std::vector<std::uint32_t> pictures;
    pictures.reserve(placed.size());
    for (const auto& [x, picture] : placed) {
      pictures.push_back(picture);
    }
    return pictures;
  }
  // The left edges of the page's glyphs whose pictures begin `top` pixels
  // down, in the order they were placed.
  std::vector<int> LeftsAt(int top, int before = INT32_MAX) const {
    std::vector<int> lefts;
    for (const BookViewer::Placed& placed : viewer->Glyphs()) {
      if (placed.y == top && placed.x < before) {
        lefts.push_back(placed.x);
      }
    }
    return lefts;
  }

  static constexpr std::size_t kPageBytes = 256;

  std::vector<std::uint8_t> image;
  std::size_t pages = 0;
  bool tour = false;
  bool giveUpMemory = false;  // The viewer frees its pages' memory, or all it can, for each chapter it imports.
  std::optional<bn::epub::MemoryBudget> budget;  // The importer's, if not the budget without PSRAM.
  bool openFirst = true;                         // Viewer tests supply the first book as their selection.
  bool drawAhead = false;
  bool layoutDuringRefresh = true;
  BookViewer::ImportReach importAhead = BookViewer::ImportReach::kNothing;
  bool pageLines = false;
  const bn::reader::BatteryLevel* battery = nullptr;       // The level the line below a page shows, if any.
  bn::core::Light* light = nullptr;                        // The front light, if any.
  bn::core::Haptics* haptics = nullptr;                    // The vibration motor's buzz, if any.
  std::optional<bn::layout::Justification> justification;  // How the viewer justifies lines, if not as it starts.
  // The application's default language, as the application passes it.
  std::string_view defaultLanguage = "en";
  // The space left around the page's text.
  std::uint16_t margin = kMargin;
  std::unique_ptr<bn::core::MemoryByteMap> map;
  bn::test::TraceFixture<64> trace;
  bn::test::FakeSink sink;
  bn::core::TraceStream stream{trace.tracer, sink};
  bn::test::FakeStorage storage;
  SteppingClock clock;
  FakeDisplay display;
  bn::hw::PlanePanel planes;
  std::unique_ptr<bn::reader::Shell> shell;
  BookViewer* viewer = nullptr;
};

// Where the top of a letter's picture is on line `line` of a page of the serif
// at 30 with `margin` around it. Each line is 36 pixels high. The baseline is
// 26 pixels below the line's top: the ascent of 24, plus half of the 5 by which
// a line is higher than the ascent and the descent of 7. The picture is 15
// pixels high above the baseline.
inline int TopOfLine(int line, int margin = kMargin) { return margin + (36 * line) + 26 - 15; }

// The level of a test picture's pixel, one of four, and an 8-bit gray PNG of
// such pixels. Made at its own size in the panel's four levels, the picture
// comes out unchanged.
inline unsigned PictureLevel(std::uint32_t x, std::uint32_t y) { return (x + (2 * y)) % 4; }

inline std::vector<std::uint8_t> LevelsPng(std::uint32_t width, std::uint32_t height) {
  constexpr std::array<std::uint8_t, 4> kGrays = {0, 85, 170, 255};
  bn::test::PngPicture picture;
  picture.width = width;
  picture.height = height;
  for (std::uint32_t y = 0; y < height; ++y) {
    for (std::uint32_t x = 0; x < width; ++x) {
      picture.rows.push_back(kGrays[PictureLevel(x, y)]);
    }
  }
  const std::vector<std::uint8_t> filters(height, 0);
  return bn::test::PngFor(picture, filters);
}

// Searches down the page for a test picture `width` by `height` with its left
// edge at `left`, and returns the panel row of its top, or -1 if it is nowhere.
inline int PictureTop(const Fixture& fixture, std::uint32_t left, std::uint32_t width, std::uint32_t height) {
  for (std::uint32_t top = 0; top + height <= fixture.display.size.height; ++top) {
    bool all = true;
    for (std::uint32_t y = 0; all && y < height; ++y) {
      for (std::uint32_t x = 0; all && x < width; ++x) {
        all = fixture.display.LevelAt(left + x, top + y) == PictureLevel(x, y);
      }
    }
    if (all) {
      return static_cast<int>(top);
    }
  }
  return -1;
}

// A chapter long enough that the viewer has read none of the chapter after it
// when it shows this chapter's first page.
inline BookChapter LongChapter() {
  std::string text;
  for (int word = 0; word < 60; ++word) {
    text += "xxxx ";
  }
  BookChapter chapter;
  for (int paragraph = 0; paragraph < 60; ++paragraph) {
    chapter.blocks.push_back(BookParagraph(text));
  }
  return chapter;
}

// The first picture of a page that is the viewer's own, and not a glyph.
inline const BookViewer::Placed* OwnPicture(const BookViewer& viewer) {
  for (const BookViewer::Placed& placed : viewer.Glyphs()) {
    if (placed.kind == BookViewer::Placed::Kind::kOwn) {
      return &placed;
    }
  }
  return nullptr;
}

// Returns the index of the first logged line that begins with `begins`, or
// the number of lines if no line does.
inline std::size_t SaidAt(const Fixture& fixture, const std::string& begins) {
  const std::vector<std::string> lines = fixture.Lines();
  return static_cast<std::size_t>(
      std::find_if(lines.begin(), lines.end(),
                   [&begins](const std::string& line) { return line.starts_with(begins); }) -
      lines.begin());
}

// Saves settings that choose `screen` for sleep, before the viewer starts.
inline void ChooseSleepScreen(Fixture& fixture, reader::SleepScreen screen) {
  const core::StorageStatus made = core::MakeDirectories(fixture.storage, reader::kReaderFolder);
  ASSERT_TRUE(made == core::StorageStatus::kOk || made == core::StorageStatus::kExists);
  reader::ReaderSettings settings;
  settings.sizeStep = 1;  // 30 px, as at a start with no settings.
  settings.sleepScreen = screen;
  reader::SettingsFile file(fixture.storage);
  ASSERT_EQ(file.Write(reader::kSettingsPath, settings), core::SlotStatus::kOk);
}

}  // namespace bn::test::viewer
