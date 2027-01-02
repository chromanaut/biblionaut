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

#include "app/screen_switcher.h"
#include "books/book_importer.h"
#include "books/card_paths.h"
#include "bundle_builder.h"
#include "clock_fakes.h"
#include "core/block_file.h"
#include "core/byte_map.h"
#include "core/haptics.h"
#include "core/light.h"
#include "core/slot_file.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "core/wall_clock.h"
#include "desk_fixture.h"
#include "display_fakes.h"
#include "epub/bundle.h"
#include "epub/css.h"
#include "epub/import_reason.h"
#include "epub/memory_budget.h"
#include "epub/place_file.h"
#include "epub/segment.h"
#include "epub/style_values.h"
#include "font_image.h"
#include "hw/plane_panel.h"
#include "layout/face_setting.h"
#include "layout/reading_choices.h"
#include "picture_books.h"
#include "png_builder.h"
#include "reader/book_viewer.h"
#include "settings/battery_level.h"
#include "settings/reader_settings.h"
#include "settings/settings_file.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "test_books.h"
#include "trace_fakes.h"
#include "ui/menu_drawer.h"

// The fixture of the book viewer's tests
// (tests/unit/reader/book_viewer*_test.cpp): a viewer over a simulated panel, a
// card in memory, and a fonts image written for the tests. The tests write the
// books.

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
using bn::test::HeightIn;
using bn::test::ImageFace;
using bn::test::kFallback;
using bn::test::kMono;
using bn::test::kRegular;
using bn::test::kSans;
using bn::test::kSerif;
using bn::test::SteppingClock;
using bn::test::TestFace;
using bn::test::TestFaces;
using bn::test::WidthIn;
using Op = FakeDisplay::Op;
using State = BookViewer::State;

// The margin that most tests pass to the viewer. The places that they expect
// depend on it.
inline constexpr int kMargin = 24;
// The widest margins, indents, and spaces that the default spacing limits allow
// on a page of 192 by 352, which most of these tests use. Some tests need the
// spacing of their page to be within these limits.
inline constexpr bn::layout::SpacingLimits kSpacing{};
inline constexpr int kMostMargin = (192 * kSpacing.mostMargin) / 1000;
inline constexpr int kMostIndent = (192 * kSpacing.mostIndent) / 1000;
inline constexpr int kMostSpace = (352 * kSpacing.mostSpace) / 1000;
// Returns an image of TestFaces() in which the serif and the sans also have the
// digits, a tilde, a percent sign, a slash, and an ellipsis, for the lines
// above and below a page. The other faces have no digits.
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

// Returns a length of `sixtyFourths` / 64 em, as a block's record holds it.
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

// Returns a style that puts its block in a cell of a table with two columns.
// Every cell must have exactly one block, because the style records how many
// blocks back the row and the table begin.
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

// Returns a chapter of `count` paragraphs of one line each: "xx".
inline BookChapter Short(std::size_t count) {
  BookChapter chapter;
  for (std::size_t i = 0; i < count; ++i) {
    chapter.blocks.push_back(BookParagraph("xx"));
  }
  return chapter;
}

// Returns a chapter whose second page ends early. Nine paragraphs of one line
// fill the first page. Four more follow, and then a block of six lines that
// must stay together and does not fit below them. Twenty more paragraphs of one
// line follow.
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

// Returns a chapter that the importer refused for `reason`.
inline BookChapter Refused(ImportReason reason) {
  BookChapter chapter;
  chapter.state = ChapterState::kRefused;
  chapter.reason = std::to_underlying(reason);
  return chapter;
}

// Returns a chapter of `count` paragraphs as in Short(), which the importer cut
// short after them for `reason`.
inline BookChapter CutShort(std::size_t count, ImportReason reason) {
  BookChapter chapter = Short(count);
  chapter.state = ChapterState::kCutShort;
  chapter.reason = std::to_underlying(reason);
  return chapter;
}

struct Fixture {
  explicit Fixture(std::uint64_t turnWaitUs = 0) : planes(display, clock, turnWaitUs) {
    // Begin after 0, because the time 0 means that the panel has not shown the
    // picture yet (core::ShowReport). A test may stop the clock before the first
    // page.
    clock.now = 1;
    image = bn::test::FontImageBytes(TestFaces());
    display.present = true;
    display.levels = 4;
    // Inside a margin of 24, this leaves the text 192 by 352: nine lines of the
    // serif at 30.
    display.Resize({.width = 240, .height = 400});
    EXPECT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    EXPECT_EQ(storage.MakeDirectory("/books"), bn::core::StorageStatus::kOk);
    EXPECT_EQ(bn::core::MakeDirectories(storage, bn::reader::kBundleFolder), bn::core::StorageStatus::kOk);
  }

  // Return the paths of the EPUB, the bundle, and the place of the book `name`.
  // Its EPUB is NAME.epub in the books folder.
  static std::string EpubOf(const std::string& name) { return "/books/" + name + ".epub"; }
  static std::string BundleOf(const std::string& name) {
    return std::string(bn::reader::kBundleFolder) + "/" + bn::reader::BundleName(EpubOf(name));
  }
  static std::string PlaceOf(const std::string& name) {
    return std::string(bn::reader::kPlaceFolder) + "/" + bn::reader::BundleName(EpubOf(name));
  }

  // Writes a bundle of `chapters` for the book `name`, and an EPUB in the books
  // folder that the bundle records as its source. The EPUB has one short
  // chapter, whatever `chapters` holds, unless the test has already put another
  // EPUB there. Without `about`, the bundle records the importer's current
  // rules, so that the viewer does not rebuild it from that EPUB.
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
  // Writes a book of `chapters` chapters of `lines` lines "xx" each. Puts its
  // EPUB at `epub` if there is none, makes its bundle with the book importer,
  // and imports only the chapters in `imported`.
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
  // Returns what the bundle of the book `name` records about its book.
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
  // Gives the bundle of the book `name` another version of the format.
  void OtherVersion(const std::string& name) {
    std::vector<std::uint8_t> bytes = storage.Contents(BundleOf(name));
    ASSERT_GT(bytes.size(), 4U);
    bytes[4] = static_cast<std::uint8_t>(bytes[4] + 1);  // The format's number.
    storage.Put(BundleOf(name), bytes);
  }
  // Returns the state that the bundle of the book `name` records for `chapter`.
  bn::epub::ChapterState StateOf(const std::string& name, std::size_t chapter) {
    alignas(4) std::array<std::uint8_t, 4096> fileBuffer{};
    alignas(4) std::array<std::uint8_t, 4096> page{};
    bn::core::BlockFile file{fileBuffer};
    bn::epub::Bundle bundle{page};
    if (file.Open(storage, BundleOf(name), bn::core::OpenMode::kRead) == bn::core::StorageStatus::kOk &&
        bundle.Open(file) == bn::epub::BundleStatus::kOk) {
      if (const std::expected<bn::epub::BundleChapter, bn::epub::BundleStatus> record = bundle.ReadChapter(chapter)) {
        return record->state;
      }
    }
    ADD_FAILURE() << "the bundle could not be read";
    return bn::epub::ChapterState::kNotImported;
  }
  // Advances the clock by `us`, and then runs the loop until it settles
  // (Settle()).
  void Wait(std::uint64_t us) {
    clock.now += us;
    Settle();
  }
  // Returns the saved place of the book `name`.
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
  // Returns the names of the books on the card in alphabetical order, or
  // nothing if the card cannot be read.
  std::vector<std::string> CardBooks() {
    std::vector<std::string> books;
    const bn::core::DirectoryHandle directory =
        storage.OpenDirectory(bn::reader::kBooksFolder).value_or(bn::core::kNoDirectory);
    if (directory == bn::core::kNoDirectory) {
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
  // Returns the index of the viewer's book in CardBooks(), or the number of
  // books if the card does not have it.
  std::size_t BookPlace() {
    const std::vector<std::string> books = CardBooks();
    return static_cast<std::size_t>(std::ranges::find(books, viewer->BookName()) - books.begin());
  }
  // Destroys the viewer, which closes the shelf's files. Call this before a
  // test replaces a book on the card.
  void Stop() {
    viewer = nullptr;
    switcher.reset();
  }
  // Starts a new viewer over the same card, as after a restart.
  void StartAgain() {
    sink.received.clear();
    Start();
    Settle();
  }
  void Start() {
    Stop();
    map = pages == 0 ? std::make_unique<bn::core::MemoryByteMap>(image)
                     : std::make_unique<bn::core::MemoryByteMap>(image, kPageBytes, pages);
    switcher = std::make_unique<bn::reader::ScreenSwitcher>(planes, clock, storage, stream, *map, defaultLanguage,
                                                            margin, budget ? *budget : bn::epub::kBudgetWithoutPsram);
    viewer = &switcher->Book();
    switcher->Device().UseWallClock(wallClock);
    if (tour) {
      viewer->Tour();
    }
    if (giveUpMemory) {
      viewer->GiveUpMemoryToImport();
    }
    // By default the viewer does not draw ahead, so that its list holds the
    // page shown, which most tests read.
    viewer->DrawAhead(drawAhead);
    viewer->LayoutDuringRefresh(layoutDuringRefresh);
    // By default the viewer does not import ahead, because most tests count
    // what an import after a press does.
    viewer->ImportAhead(importAhead);
    if (placementLimit != 0) {
      switcher->LimitPlacements(placementLimit);
    }
    // By default a page has no lines above and below it, because most tests
    // expect the text to begin at the margin.
    viewer->ShowPageChrome(pageChrome);
    if (battery != nullptr) {
      viewer->ShowBattery(battery);
    }
    switcher->Device().UseLight(light);
    switcher->Device().UseHaptics(haptics);
    if (justification) {
      viewer->Justify(*justification);
    }
    if (openFirst) {
      switcher->OpenFirstIfMissing();
    }
    viewer->UseSizeDensity(pixelsPerInch);
    viewer->UseButtonRow(buttonRow);
    if (runFaces != nullptr) {
      viewer->UseRunFaces(*runFaces, runPictureBytes);
    }
    if (paragraphFace != nullptr) {
      viewer->UseParagraphFace(*paragraphFace);
    }
    switcher->Start();
  }
  // Runs the loop until the viewer requests nothing more of the panel and has
  // no work waiting. The panel finishes each refresh at once. Returns the
  // number of turns.
  int Settle(int most = 200000) {
    int quiet = 0;
    for (int turn = 0; turn < most; ++turn) {
      display.busy = false;
      const std::size_t calls = display.calls.size();
      switcher->Tick();
      if (viewer->CurrentState() != State::kReady) {
        return turn;
      }
      quiet = display.calls.size() == calls && !display.busy && !switcher->WorkWaiting() ? quiet + 1 : 0;
      if (quiet > 5) {
        return turn;
      }
    }
    ADD_FAILURE() << "never settled";
    return most;
  }
  void Send(Button button, InputEventKind kind) {
    switcher->OnInput(InputEvent{.timeUs = clock.now, .button = button, .kind = kind});
  }
  // Presses and releases `button`.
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
  // Sends a touch at `across` and `down`, in thousandths of the page. `kind`
  // can make it a move or a lift instead of a landing.
  void Touch(std::uint16_t across, std::uint16_t down, InputEventKind kind = InputEventKind::kTouch) {
    switcher->OnInput(
        InputEvent{.timeUs = clock.now, .button = Button::kConfirm, .kind = kind, .across = across, .down = down});
  }
  void SwipeDown() {
    Touch(500, 30);
    Touch(500, 400, InputEventKind::kTouchMove);
    Touch(500, 400, InputEventKind::kTouchLift);
  }
  // Taps the middle of the row of item `index` in the menu or the library,
  // which must show that row.
  void TouchItem(std::size_t index) {
    const bn::ui::MenuDrawer::Spots& spots =
        switcher->Library() ? switcher->Library()->Spots() : viewer->ShownMenuSpots();
    const bn::ui::PartSpots::Row& row = spots.parts.rows.at(index - spots.first);
    TouchAt(viewer->PageWidth() / 2, (row.top + row.bottom) / 2);
  }
  void TouchBack() { TouchAt(viewer->PageWidth() / 4, 1); }
  // Taps Library in the title bar of the book's menu.
  void TouchLibrary() { TouchAt(viewer->PageWidth() - 1, 1); }
  // Opens the menu if it is closed, and taps the switch in the Light row.
  // Returns false if the menu has no switch that a finger can tap, as on a
  // device with a row of buttons.
  bool TouchLightSwitch() {
    if (!viewer->MenuOpen()) {
      Go(Button::kConfirm);
    }
    for (const bn::ui::PartSpots::Area& area : viewer->ShownMenuSpots().parts.areas) {
      if (area.part == bn::ui::PartSpots::Part::kSwitch) {
        TouchAt((area.left + area.right) / 2, (area.top + area.bottom) / 2);
        Settle();
        return true;
      }
    }
    return false;
  }
  // Taps the pixel at `x` and `y`, rounded up to the next thousandth of the
  // page.
  void TouchAt(std::int32_t x, std::int32_t y) {
    const std::int32_t width = viewer->PageWidth();
    const std::int32_t height = viewer->PageHeight();
    const auto across = static_cast<std::uint16_t>(((x * 1000) + width - 1) / width);
    const auto down = static_cast<std::uint16_t>(((y * 1000) + height - 1) / height);
    Touch(across, down);
    Touch(across, down, InputEventKind::kTouchLift);
  }
  // Chooses item `index` of the open list, in the library or the menu. Moves the
  // mark there with Down, and presses Confirm. On a device without a row of
  // buttons, turns to the item's page with Down, and taps the item.
  void ChooseItem(std::size_t index) {
    const auto* const library = switcher->Library();
    const bn::ui::MenuDrawer::Spots& spots = library ? library->Spots() : viewer->ShownMenuSpots();
    const auto reached = [&] {
      const std::size_t mark = library ? library->List().Mark() : viewer->ShownMenuMark();
      return buttonRow ? mark == index : index >= spots.first && index < spots.first + spots.parts.count;
    };
    const std::size_t items = library ? library->Books().MenuCount(0) : viewer->ShownMenuCount();
    for (std::size_t tries = 0; tries < items && !reached(); ++tries) {
      Go(Button::kDown);
    }
    if (buttonRow) {
      Go(Button::kConfirm);
    } else {
      TouchItem(index);
      Settle();
    }
  }
  // Opens the menu. In each list, chooses the item whose text begins with the
  // next string of `path`. On a device without a row of buttons, taps "Library"
  // in the title bar instead. Then closes the menu if it is still open, unless
  // `leaveOpen`. Returns false if an item was not found.
  bool Choose(const std::vector<std::string>& path, bool leaveOpen = false) {
    Go(Button::kConfirm);
    for (const std::string& wanted : path) {
      const auto* const library = switcher->Library();
      if (!library && !viewer->MenuOpen()) {
        return false;
      }
      if (wanted == "Library" && !buttonRow && viewer->MenuOpen() && viewer->ShownMenuTitle() == "Menu") {
        TouchLibrary();
        Settle();
        continue;
      }
      const std::size_t items = library ? library->Books().MenuCount(0) : viewer->ShownMenuCount();
      std::size_t index = 0;
      // A row of the library shows the book's title, but the test names its file.
      while (index < items && !(library ? std::string(library->Books().NameAt(index)) : viewer->ShownMenuLabel(index))
                                   .starts_with(wanted)) {
        ++index;
      }
      if (index == items) {
        return false;
      }
      ChooseItem(index);
    }
    while (!leaveOpen && viewer->MenuOpen()) {
      Go(Button::kBack);
    }
    return true;
  }
  // Opens the menu's Text page, sets the row labeled `row` to `value`, and
  // closes the menu unless `leaveOpen`. Runs no turn between the presses that
  // change the row, so the viewer lays out text only for the last value.
  // Returns false if the page has no such row, or the row has no such value.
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
  // Runs the loop until the panel has shown another page, and then stops.
  void TickUntilShown() {
    const std::size_t shown = viewer->Shown();
    for (int turn = 0; turn < 200000 && viewer->Shown() == shown; ++turn) {
      display.busy = false;
      switcher->Tick();
    }
  }
  // Runs the loop until the panel begins another refresh. The fake panel is
  // then busy until the test clears `display.busy`.
  void TickUntilRefreshing() const {
    const std::size_t refreshes = display.Count(Op::kRefresh);
    for (int turn = 0; turn < 200000 && display.Count(Op::kRefresh) == refreshes; ++turn) {
      switcher->Tick();
    }
  }
  // Runs 50 turns without ending the panel's refresh.
  void TickWhileBusy() const {
    for (int turn = 0; turn < 50; ++turn) {
      switcher->Tick();
    }
  }
  // Runs the loop until the viewer writes rows of a page to the panel. The
  // clock's step lets each turn write only one band.
  void TickUntilWritten() {
    const std::uint64_t step = clock.step;
    clock.step = 30000;
    const std::size_t written = display.Count(Op::kWrite);
    for (int turn = 0; turn < 1000 && display.Count(Op::kWrite) == written; ++turn) {
      switcher->Tick();
    }
    clock.step = step;
  }
  std::vector<std::string> Lines() const { return bn::test::TextLines(sink.received); }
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
    return std::ranges::any_of(lines,
                               [&part](const std::string& line) { return line.find(part) != std::string::npos; });
  }
  // Returns the pages shown, each as "chapter 1 at 0+0".
  std::vector<std::string> PagesSaid() const {
    std::vector<std::string> said;
    for (const std::string& line : LinesThatBegin("book: chapter ")) {
      if (line.find(" at ") != std::string::npos) {
        said.push_back(line.substr(6, line.find(',') - 6));
      }
    }
    return said;
  }
  // Returns the refreshes that showed pages in black and white, in order.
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
  // Returns where in the image the bitmaps are of the glyphs whose tops are at
  // `top`, from left to right. Each character has its own bitmap.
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
  // Returns the left edges of the glyphs whose tops are at `top`, in the order
  // in which the viewer placed them.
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
  // Frees the memory of the pages, or all that the viewer can free, before each
  // import.
  bool giveUpMemory = false;
  std::optional<bn::epub::MemoryBudget> budget;  // The importer's budget. By default, the budget without PSRAM.
  bool openFirst = true;                         // Whether the switcher opens the first book if it finds no saved one.
  bool buttonRow = true;                         // The argument of UseButtonRow(). False for a touch screen.
  bool drawAhead = false;
  BookViewer::LayoutReady layoutDuringRefresh = nullptr;
  BookViewer::ImportReach importAhead = BookViewer::ImportReach::kNothing;
  bool pageChrome = false;
  const bn::reader::BatteryLevel* battery = nullptr;  // The level that the line above a page shows, if any.
  bn::core::WallClock* wallClock = nullptr;
  bn::core::Light* light = nullptr;                        // The front light, if any.
  bn::core::Haptics* haptics = nullptr;                    // The vibration motor, if any.
  std::optional<bn::layout::Justification> justification;  // The argument of Justify(), if a test sets it.
  // The language that the viewer uses for a book that names none.
  std::string_view defaultLanguage = "en";
  std::uint16_t pixelsPerInch = 217;
  std::size_t placementLimit = 0;
  std::size_t runPictureBytes = 0;
  bn::layout::RunFaceSource* runFaces = nullptr;
  bn::layout::ParagraphFace* paragraphFace = nullptr;
  // The space around the page's text.
  std::uint16_t margin = kMargin;
  std::unique_ptr<bn::core::MemoryByteMap> map;
  bn::test::TraceFixture<64> trace;
  bn::test::FakeSink sink;
  bn::core::TraceStream stream{trace.tracer, sink};
  bn::test::FakeStorage storage;
  SteppingClock clock;
  FakeDisplay display;
  bn::hw::PlanePanel planes;
  std::unique_ptr<bn::reader::ScreenSwitcher> switcher;
  BookViewer* viewer = nullptr;
};

// Returns the top of a letter's bitmap on line `line` of a page in the serif at
// 30 with `margin` around it. Each line is 36 pixels high. The baseline is 26
// pixels below the line's top: the ascent of 24, plus half of the 5 pixels by
// which the line is higher than the ascent and the descent of 7. The bitmap is
// the 15 pixels above the baseline.
inline int TopOfLine(int line, int margin = kMargin) { return margin + (36 * line) + 26 - 15; }

using bn::test::LevelsPng;
using bn::test::PictureLevel;

// Searches down the page for a test picture of `width` by `height` whose left
// edge is at `left`. Returns the panel row of its top, or -1 if the panel does
// not show it.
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

// Returns a chapter so long that the viewer has read nothing of the next
// chapter when it shows this chapter's first page.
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

// Returns the first bitmap on a page, such as that of a drop cap or a small
// inline picture.
inline const BookViewer::Placed* FirstBitmap(const BookViewer& viewer) {
  for (const BookViewer::Placed& placed : viewer.Glyphs()) {
    if (placed.kind == BookViewer::Placed::Kind::kBitmap) {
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
      std::ranges::find_if(lines, [&begins](const std::string& line) { return line.starts_with(begins); }) -
      lines.begin());
}

// Saves settings that choose `screen` for sleep. Call this before the viewer
// starts.
inline void ChooseSleepScreen(Fixture& fixture, reader::SleepScreen screen) {
  const core::StorageStatus made = core::MakeDirectories(fixture.storage, reader::kReaderFolder);
  ASSERT_TRUE(made == core::StorageStatus::kOk || made == core::StorageStatus::kExists);
  reader::ReaderSettings settings;
  settings.sleepScreen = screen;
  reader::SettingsFile file(fixture.storage);
  ASSERT_EQ(file.Write(reader::kSettingsPath, settings), core::SlotStatus::kOk);
}

}  // namespace bn::test::viewer
