#include "reader/book_viewer.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "bundle_builder.h"
#include "core/block_file.h"
#include "core/byte_map.h"
#include "core/light.h"
#include "core/power.h"
#include "core/trace_stream.h"
#include "display_fakes.h"
#include "draw/font.h"
#include "draw/letter.h"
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
#include "light_fakes.h"
#include "outline_image.h"
#include "picture_books.h"
#include "png_builder.h"
#include "reader/battery_level.h"
#include "reader/book_importer.h"
#include "reader/card_paths.h"
#include "reader/chapter_titles.h"
#include "reader/menu_drawer.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "test_books.h"
#include "trace_fakes.h"

namespace {

using bn::core::Button;
using bn::core::InputEvent;
using bn::core::InputEventKind;
using bn::core::RefreshMode;
using bn::epub::BlockStyle;
using bn::epub::ChapterState;
using bn::epub::ImportReason;
using bn::epub::RunStyle;
using bn::epub::SavedPlace;
using bn::layout::ChapterPlace;
using bn::reader::BookViewer;
using bn::reader::SleepScreen;
using bn::test::BookBlock;
using bn::test::BookChapter;
using bn::test::BookParagraph;
using bn::test::BookPicture;
using bn::test::BookPictureBlock;
using bn::test::BookStyle;
using bn::test::BookText;
using bn::test::FakeDisplay;
using bn::test::ImageFace;
using bn::test::PictureFile;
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
constexpr int kMargin = 24;
// How far the spacing limits, at the defaults that the person reading can
// change, let a book's spacing reach on the page of 192 by 352 that most of
// these tests read on. Some tests rely on their page's spacing being within
// these limits.
constexpr bn::layout::SpacingLimits kSpacing{};
constexpr int kMostMargin = (192 * kSpacing.mostMargin) / 1000;
constexpr int kMostIndent = (192 * kSpacing.mostIndent) / 1000;
constexpr int kMostSpace = (352 * kSpacing.mostSpace) / 1000;
constexpr std::uint8_t kSerif = 0;
constexpr std::uint8_t kSans = 1;
constexpr std::uint8_t kMono = 2;
constexpr std::uint8_t kFallback = 3;
constexpr std::uint8_t kRegular = 0;

// How wide and high a letter's picture is in a face. It is two fifths of the
// size wide, plus a pixel for each style in turn, and half the size high, plus
// a pixel in the sans and two in the monospace face. So a glyph on a page shows
// which face it belongs to.
int WidthIn(std::uint8_t style, int size) { return (size * 2 / 5) + style; }
int HeightIn(std::uint8_t role, int size) { return (size / 2) + role; }

// A face with the letters a to z, each advancing the pen half the size; a y
// three pixels taller than the rest; a space of a quarter of the size; a
// hyphen; an ascent of four fifths of the size, a descent of a quarter, and a
// line height of one and a fifth times the size. A face of the serif or the
// sans also has a small capital x, four pixels wider than its x, which advances
// the pen as far.
ImageFace TestFace(std::uint8_t role, std::uint8_t style, std::uint16_t size) {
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
std::vector<ImageFace> TestFaces() {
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
// digits and a percent sign, as wide as a letter, and an ellipsis two pixels
// wider, for the lines above and below a page. In the other faces, a list's
// marker that is a number has nothing to draw.
std::vector<std::uint8_t> ImageWithDigits() {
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
    face.glyphs['%'] = bn::test::Block(advance, width, height, 3);
    face.glyphs['/'] = bn::test::Block(advance, width, height, 3);
    face.glyphs[0x2026] = bn::test::Block(advance, static_cast<std::uint8_t>(width + 2), height, 3);
  }
  return bn::test::FontImageBytes(faces);
}

// Lengths as a block's record has them.
bn::epub::StyleLength Ems(int sixtyFourths) {
  bn::epub::StyleLength length;
  length.em = static_cast<std::int16_t>(sixtyFourths);
  return length;
}

BlockStyle Aligned(bn::epub::StyleAlign align) {
  BlockStyle style;
  style.has = bn::epub::kBlockAlign;
  style.align = bn::epub::AlignNumber(align);
  return style;
}

// A style that puts its block in a cell of a table of two columns at the start
// of a chapter, one block to each cell. The blocks at which its row and its
// table begin follow from that.
BlockStyle InCell(std::uint16_t row, std::uint16_t column, BlockStyle style = {}) {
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

RunStyle RunOf(std::uint16_t bits, bn::epub::CssFamilyClass family = bn::epub::CssFamilyClass::kUnset) {
  RunStyle run;
  run.bits = bits;
  run.familyClass = std::to_underlying(family);
  return run;
}

// A chapter of `count` paragraphs of one line each: "xx".
BookChapter Short(std::size_t count) {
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
BookChapter EndsEarly() {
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
BookChapter Refused(ImportReason reason) {
  BookChapter chapter;
  chapter.state = ChapterState::kRefused;
  chapter.reason = std::to_underlying(reason);
  return chapter;
}

// A chapter of `count` paragraphs as Short() has, cut short after them for
// `reason`.
BookChapter CutShort(std::size_t count, ImportReason reason) {
  BookChapter chapter = Short(count);
  chapter.state = ChapterState::kCutShort;
  chapter.reason = std::to_underlying(reason);
  return chapter;
}

struct Fixture {
  Fixture() {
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
  // another there already.
  void Book(const std::string& name, const std::vector<BookChapter>& chapters, std::size_t cut = 700,
            const bn::epub::BundleBook& about = {}, std::string_view language = {},
            const bn::test::BookTables& tables = {}) {
    if (!storage.Has(EpubOf(name))) {
      storage.Put(EpubOf(name), bn::test::Epub(bn::test::BookOfChapters(1, 1)));
    }
    bn::epub::BundleBook book = about;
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
  // A new viewer, as at a new start, over the same card.
  void StartAgain() {
    viewer.reset();
    sink.received.clear();
    Start();
    Settle();
  }
  void Start() {
    map = pages == 0 ? std::make_unique<bn::core::MemoryByteMap>(image)
                     : std::make_unique<bn::core::MemoryByteMap>(image, kPageBytes, pages);
    viewer = std::make_unique<BookViewer>(planes, clock, storage, stream, *map, defaultLanguage, margin,
                                          budget ? *budget : bn::epub::kBudgetWithoutPsram);
    if (tour) {
      viewer->Tour();
    }
    if (giveUpMemory) {
      viewer->GiveUpMemoryToImport();
    }
    // The viewer draws the page after ahead into the list only where a test
    // requests it. The other tests read the list as it holds the page shown.
    viewer->DrawAhead(drawAhead);
    // The viewer imports chapters ahead only where a test requests it. The
    // other tests count what an import at the press does.
    viewer->ImportAhead(importAhead);
    // The viewer draws the lines above and below a page only where a test
    // requests it. The other tests place the page's text from the margin.
    viewer->PageLines(pageLines);
    if (battery != nullptr) {
      viewer->ShowBattery(battery);
    }
    viewer->UseLight(light);
    if (justification) {
      viewer->Justify(*justification);
    }
    viewer->Start();
  }
  // Runs turns of the loop until the viewer requests nothing more of the panel
  // and has no work waiting. The panel finishes at once whatever the viewer
  // passes it.
  int Settle(int most = 200000) {
    int quiet = 0;
    for (int turn = 0; turn < most; ++turn) {
      display.busy = false;
      const std::size_t calls = display.calls.size();
      viewer->Tick();
      if (viewer->CurrentState() != State::kReady) {
        return turn;
      }
      quiet = display.calls.size() == calls && !display.busy && !viewer->WorkWaiting() ? quiet + 1 : 0;
      if (quiet > 5) {
        return turn;
      }
    }
    ADD_FAILURE() << "never settled";
    return most;
  }
  void Send(Button button, InputEventKind kind) {
    viewer->OnInput(InputEvent{.timeUs = clock.now, .button = button, .kind = kind});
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
    viewer->OnInput(
        InputEvent{.timeUs = clock.now, .button = Button::kConfirm, .kind = kind, .across = across, .down = down});
  }
  // A finger that lands in the middle of the row of item `index` of the menu
  // shown, which must show it; or on Back.
  void TouchItem(std::size_t index) {
    const bn::reader::MenuDrawer::Spots& spots = viewer->ShownMenuSpots();
    const std::int32_t row = static_cast<std::int32_t>(index - spots.first);
    TouchAt(viewer->PageWidth() / 2, spots.rowsTop + (row * spots.pitch) + (spots.pitch / 2));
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
  // item whose text begins with the next string of `path` and chooses it. Then
  // closes the menu with back if it is still open. Returns false if an item was
  // not found.
  // Opens the menu and chooses the items that `path` names in turn; then,
  // unless `leaveOpen`, closes the menu.
  bool Choose(const std::vector<std::string>& path, bool leaveOpen = false) {
    Go(Button::kConfirm);
    for (const std::string& wanted : path) {
      if (!viewer->MenuOpen()) {
        return false;
      }
      bool found = false;
      for (std::size_t tries = 0; tries < viewer->ShownMenuCount(); ++tries) {
        if (viewer->ShownMenuLabel(viewer->TheMenu().Mark()).starts_with(wanted)) {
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
  // Runs turns of the loop until another page has been shown, and no more.
  void TickUntilShown() {
    const std::size_t shown = viewer->Shown();
    for (int turn = 0; turn < 200000 && viewer->Shown() == shown; ++turn) {
      display.busy = false;
      viewer->Tick();
    }
  }
  // Runs turns of the loop until the panel begins another refresh. The fake
  // panel is then busy with it until the test clears `display.busy`.
  void TickUntilRefreshing() const {
    const std::size_t refreshes = display.Count(Op::kRefresh);
    for (int turn = 0; turn < 200000 && display.Count(Op::kRefresh) == refreshes; ++turn) {
      viewer->Tick();
    }
  }
  // Runs turns of the loop while the panel stays busy.
  void TickWhileBusy() const {
    for (int turn = 0; turn < 50; ++turn) {
      viewer->Tick();
    }
  }
  // Runs turns of the loop, one band of the panel to a turn, until the panel is
  // writing rows of a page.
  void TickUntilWritten() {
    const std::uint64_t step = clock.step;
    clock.step = 30000;
    const std::size_t written = display.Count(Op::kWrite);
    for (int turn = 0; turn < 1000 && display.Count(Op::kWrite) == written; ++turn) {
      viewer->Tick();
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
  std::vector<std::uint32_t> PicturesAt(int top) const {
    std::vector<std::pair<int, std::uint32_t>> placed;
    for (const BookViewer::Placed& glyph : viewer->Glyphs()) {
      if (glyph.y == top) {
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
  std::vector<int> LeftsAt(int top) const {
    std::vector<int> lefts;
    for (const BookViewer::Placed& placed : viewer->Glyphs()) {
      if (placed.y == top) {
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
  bool drawAhead = false;
  BookViewer::ImportReach importAhead = BookViewer::ImportReach::kNothing;
  bool pageLines = false;
  const bn::reader::BatteryLevel* battery = nullptr;       // The level the line below a page shows, if any.
  bn::core::Light* light = nullptr;                        // The front light, if any.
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
  bn::hw::PlanePanel planes{display, clock};
  std::unique_ptr<BookViewer> viewer;
};

// Where the top of a letter's picture is on line `line` of a page of the serif
// at 30 with `margin` around it. Each line is 36 pixels high. The baseline is
// 26 pixels below the line's top: the ascent of 24, plus half of the 5 by which
// a line is higher than the ascent and the descent of 7. The picture is 15
// pixels high above the baseline.
int TopOfLine(int line, int margin = kMargin) { return margin + (36 * line) + 26 - 15; }

TEST(BookViewer, ShowsTheFirstPageOfTheFirstBookInTheFacesOfTheImage) {
  Fixture fixture;
  fixture.Book("b-second", {Short(1)});
  fixture.Book("a-first", {{.imported = true, .blocks = {BookParagraph("xz zx")}}});
  fixture.Start();
  ASSERT_EQ(fixture.viewer->CurrentState(), State::kReady);
  fixture.Settle();

  EXPECT_EQ(fixture.viewer->Books(), (std::vector<std::string>{"a-first.epub", "b-second.epub"}));
  EXPECT_EQ(fixture.viewer->Book(), 0U);
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_TRUE(fixture.viewer->HasPage());
  EXPECT_EQ(fixture.viewer->Size(), 30);
  EXPECT_EQ(fixture.viewer->Role(), bn::draw::FaceRole::kSerif);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->Next(), (ChapterPlace{.block = 1, .into = 0}));
  // From the margin, a letter advances the pen 15 pixels and a space 8.
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{24, 39, 62, 77}));
  ASSERT_EQ(fixture.viewer->Glyphs().size(), 4U);
  for (const BookViewer::Placed& placed : fixture.viewer->Glyphs()) {
    EXPECT_EQ(placed.width, WidthIn(kRegular, 30));
    EXPECT_EQ(placed.height, HeightIn(kSerif, 30));
  }
  // The viewer shows the page with a full refresh and no gray pass, because
  // every pixel of these letters has full ink.
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 1U);
  EXPECT_EQ(fixture.display.Count(Op::kGrayRefresh), 0U);
  EXPECT_FALSE(fixture.viewer->GrayShown());
  EXPECT_TRUE(fixture.Said("book: a-first.epub: 1 chapter, its body serif; laid out in the serif at 30 px"));
  EXPECT_EQ(fixture.PagesSaid(), (std::vector<std::string>{"chapter 1 at 0+0"}));
  // The ink is on the panel where the glyphs were placed: full ink at the
  // first letter's corner, and paper beside the margin.
  EXPECT_EQ(fixture.display.LevelAt(24, static_cast<std::size_t>(TopOfLine(0))), 0);
  EXPECT_EQ(fixture.display.LevelAt(23, static_cast<std::size_t>(TopOfLine(0))), 3);
}

TEST(BookViewer, InsetsItsPagesFromThePanelsEdgesByItsMargin) {
  // "xxxx xxxx xxxx" is 196 pixels wide. It needs two lines in the 192 that a
  // margin of 24 leaves of the panel's 240, and one line in the 224 that a
  // margin of 8 leaves or in the 240 of no margin. A page has as many lines of
  // 36 as fit in the panel's 400 less the margin above and below.
  struct Wanted {
    std::uint16_t margin = 0;
    int lines = 0;            // Of the paragraph.
    std::size_t perPage = 0;  // Of the page.
  };
  for (const Wanted& wanted : {Wanted{24, 2, 9}, Wanted{8, 1, 10}, Wanted{0, 1, 11}}) {
    Fixture fixture;
    fixture.margin = wanted.margin;
    BookChapter chapter = Short(12);
    chapter.blocks.insert(chapter.blocks.begin(), BookParagraph("xxxx xxxx xxxx"));
    fixture.Book("book", {chapter});
    fixture.Start();
    fixture.Settle();
    const int margin = wanted.margin;
    EXPECT_EQ(fixture.viewer->Margin(), wanted.margin);
    EXPECT_EQ(fixture.viewer->Lines().size(), wanted.perPage) << margin;
    EXPECT_EQ(fixture.LeftsAt(TopOfLine(0, margin)).front(), margin) << margin;
    EXPECT_EQ(fixture.LeftsAt(TopOfLine(wanted.lines, margin)), (std::vector<int>{margin, margin + 15})) << margin;
    // Nothing on the panel in the margin above the text or to its left.
    for (const BookViewer::Placed& placed : fixture.viewer->Glyphs()) {
      EXPECT_GE(placed.x, margin);
      EXPECT_GE(placed.y, margin);
    }
  }
}

TEST(BookViewer, LimitsItsMarginToAQuarterOfThePanelsNarrowerSide) {
  static_assert(BookViewer::MostMargin(480, 800) == 120);
  Fixture fixture;
  fixture.margin = 200;
  fixture.Book("book", {Short(1)});
  fixture.Start();
  EXPECT_EQ(fixture.viewer->Margin(), 60);
  fixture.Settle();
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0, 60)), (std::vector<int>{60, 75}));
}

// The lines above and below a page are in the smaller of the image's two
// sizes, 20, whose lines are 24 pixels high. A line's baseline is 17 pixels
// below its top: the ascent of 16, plus half of the 3 by which a line is
// higher than the ascent and the descent of 5. A letter's picture is 10
// pixels high above the baseline, and the pen advances 10 after a letter
// and 5 after a space. Each line takes its height and a third of it, 32
// pixels, from the page's text.
constexpr int kLineRoom = 32;
// The top of the pictures of the line above the page, and of the line below.
constexpr int kHeadTop = kMargin + 17 - 10;
constexpr int kFootTop = 400 - kMargin - 24 + 17 - 10;

// A battery whose voltage reads as 55% left.
constexpr bn::core::BatteryModel kBatteryModel = {
    .capacityMah = 1000,
    .millivoltsAtTenths = {4000, 4010, 4020, 4030, 4040, 4050, 4060, 4070, 4080, 4090, 4100},
};
bn::reader::BatteryLevel HalfFull() {
  bn::reader::BatteryLevel level(&kBatteryModel);
  level.Update({.countedOutMah = 0, .millivolts = 4055, .external = false, .chargeDone = false});
  return level;
}

TEST(BookViewer, ShowsTheBooksTitleAboveThePageAndTheChaptersTitleAndTheBatteryBelowIt) {
  Fixture fixture;
  fixture.pageLines = true;
  fixture.image = ImageWithDigits();
  const bn::reader::BatteryLevel battery = HalfFull();
  fixture.battery = &battery;
  fixture.Book("book", {Short(12)}, 700, {}, {},
               {.title = "a book", .contents = {{.depth = 0, .document = 0, .id = "", .label = "one"}}});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->LineRoom(), kLineRoom);
  // The title is 53 pixels wide, centered on the panel's 240.
  EXPECT_EQ(fixture.LeftsAt(kHeadTop), (std::vector<int>{93, 108, 118, 128, 138}));
  // The page's text begins below the line above it, and has room for 8 lines
  // of 36 in the 288 pixels that the margins and the two lines leave.
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0) + kLineRoom), (std::vector<int>{24, 39}));
  EXPECT_EQ(fixture.viewer->Lines().size(), 8U);
  // Below the page: the battery's 55%, 28 pixels wide, against the right
  // margin, and the chapter's title, 28 wide, centered in the 88 pixels
  // around the panel's middle that come no nearer the battery than a line's
  // height.
  EXPECT_EQ(fixture.LeftsAt(kFootTop), (std::vector<int>{188, 198, 208, 106, 116, 126}));
  // Nothing of the page's text reaches the lines.
  for (const BookViewer::Placed& placed : fixture.viewer->Glyphs()) {
    if (placed.y != kHeadTop && placed.y != kFootTop) {
      EXPECT_GE(placed.y, kMargin + kLineRoom);
      EXPECT_LE(placed.y + placed.height, 400 - kMargin - kLineRoom);
    }
  }
}

TEST(BookViewer, LeavesOutWhatItHasNoTitleOrLevelFor) {
  // A book with no title and no contents, and a battery with no level.
  Fixture fixture;
  fixture.pageLines = true;
  fixture.image = ImageWithDigits();
  const bn::reader::BatteryLevel battery(&kBatteryModel);
  fixture.battery = &battery;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  EXPECT_TRUE(fixture.LeftsAt(kHeadTop).empty());
  EXPECT_TRUE(fixture.LeftsAt(kFootTop).empty());
  // The page still leaves room for the lines.
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0) + kLineRoom), (std::vector<int>{24, 39}));
}

TEST(BookViewer, TitlesAPageWithTheLastEntryOfItsChapterPlacedAtOrBeforeIt) {
  // Three entries in the first chapter: one at its start, and two at an id in
  // its thirteenth paragraph, the second nested in the first. The second
  // chapter has none. Each title has its own length, so the number of glyphs
  // below the page tells which it is.
  Fixture fixture;
  fixture.pageLines = true;
  fixture.image = ImageWithDigits();
  BookChapter first = Short(24);
  first.blocks[12].pieces.insert(first.blocks[12].pieces.begin(), bn::test::BookAnchor("part"));
  fixture.Book("book", {first, Short(12)}, 700, {}, {},
               {.title = "",
                .contents = {{.depth = 0, .document = 0, .id = "", .label = "ab"},
                             {.depth = 0, .document = 0, .id = "part", .label = "abcd"},
                             {.depth = 1, .document = 0, .id = "part", .label = "abcdef"}}});
  fixture.Start();
  fixture.Settle();
  // Pages of eight paragraphs: the second page holds the id, and is still
  // the first entry's; the third begins after it.
  const std::vector<std::pair<std::uint32_t, std::size_t>> wanted = {{0, 2}, {8, 2}, {16, 6}};
  for (const auto& [block, glyphs] : wanted) {
    EXPECT_EQ(fixture.viewer->First().block, block);
    EXPECT_EQ(fixture.LeftsAt(kFootTop).size(), glyphs) << block;
    fixture.Go(Button::kDown);
  }
  // The second chapter has no entry of its own: its pages are the first
  // chapter's last entry's.
  EXPECT_EQ(fixture.viewer->Chapter(), 1U);
  EXPECT_EQ(fixture.LeftsAt(kFootTop).size(), 6U);
}

TEST(BookViewer, PlacesAnEntryWhoseIdItCannotFindAtItsChaptersStart) {
  Fixture fixture;
  fixture.pageLines = true;
  fixture.image = ImageWithDigits();
  fixture.Book("book", {Short(24)}, 700, {}, {},
               {.title = "", .contents = {{.depth = 0, .document = 0, .id = "nowhere", .label = "abc"}}});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.LeftsAt(kFootTop).size(), 3U);
}

TEST(BookViewer, TitlesEachPageOfAChapterWithMoreEntriesThanItKeeps) {
  // Forty entries in one chapter, one at an id at the start of each of its
  // forty paragraphs: more than the viewer keeps at once. Their labels are one
  // to seven letters long in turn, so the number of glyphs below a page tells
  // which entry titles it. The contents list the entries in the chapter's
  // order, and then in the reverse order.
  constexpr std::size_t kEntries = 40;
  static_assert(kEntries > bn::reader::ChapterTitles::kEntriesBefore + bn::reader::ChapterTitles::kEntriesAfter);
  const auto letters = [](std::size_t entry) { return 1 + (entry % 7); };
  for (const bool reversed : {false, true}) {
    Fixture fixture;
    fixture.pageLines = true;
    fixture.image = ImageWithDigits();
    BookChapter chapter = Short(kEntries);
    std::vector<bn::test::BookContentsEntry> contents;
    for (std::size_t i = 0; i < kEntries; ++i) {
      const std::string id = "p" + std::to_string(i);
      chapter.blocks[i].pieces.insert(chapter.blocks[i].pieces.begin(), bn::test::BookAnchor(id));
      contents.push_back({.depth = 0, .document = 0, .id = id, .label = std::string("abcdefg", letters(i))});
    }
    if (reversed) {
      std::ranges::reverse(contents);
    }
    fixture.Book("book", {chapter}, 700, {}, {}, {.title = "", .contents = contents});
    fixture.Start();
    fixture.Settle();
    // Pages of eight paragraphs, each titled by the entry at its first: down
    // to the chapter's last page, and back up to its first.
    const std::vector<std::uint32_t> firsts = {0, 8, 16, 24, 32, 24, 16, 8, 0};
    for (std::size_t page = 0; page < firsts.size(); ++page) {
      if (page != 0) {
        fixture.Go(page < 5 ? Button::kDown : Button::kUp);
      }
      const std::uint32_t block = firsts[page];
      EXPECT_EQ(fixture.viewer->First().block, block) << (reversed ? "reversed, " : "") << "page " << page;
      EXPECT_EQ(fixture.LeftsAt(kFootTop).size(), letters(block)) << (reversed ? "reversed, " : "") << "page " << page;
    }
  }
}

TEST(BookViewer, LetsAnEntryPlacedAtTheChaptersStartTitleItBeforeOneItCouldNotPlace) {
  // At the chapter's start, an entry with no id, which is placed there,
  // titles the page before an entry whose id the chapter does not have,
  // though that one comes later in the contents. Of two entries whose ids the
  // chapter does not have, the first in the contents titles the page.
  const std::vector<std::pair<std::vector<bn::test::BookContentsEntry>, std::size_t>> cases = {
      {{{.depth = 0, .document = 0, .id = "", .label = "ab"},
        {.depth = 1, .document = 0, .id = "nowhere", .label = "abcd"}},
       2},
      {{{.depth = 0, .document = 0, .id = "gone", .label = "abc"},
        {.depth = 0, .document = 0, .id = "lost", .label = "abcdef"}},
       3},
  };
  for (const auto& [contents, glyphs] : cases) {
    Fixture fixture;
    fixture.pageLines = true;
    fixture.image = ImageWithDigits();
    fixture.Book("book", {Short(24)}, 700, {}, {}, {.title = "", .contents = contents});
    fixture.Start();
    fixture.Settle();
    EXPECT_EQ(fixture.LeftsAt(kFootTop).size(), glyphs) << contents.front().label;
  }
}

// Where the glyphs of a page's number begin, at the left of the line below
// the page: "2/3" is three glyphs, 10 pixels apart.
const std::vector<int> kThreeAtLeft = {kMargin, kMargin + 10, kMargin + 20};

TEST(BookViewer, NumbersEachPageOfAChapterOnceItHasCountedThePages) {
  // Chapters of three pages and two, of eight paragraphs a page, with no title
  // and no contents, so that the line below a page holds only its number. The
  // viewer draws the page after ahead into the list, so the test reads the
  // list once a page is shown, before the viewer draws ahead. A glyph's
  // picture tells which character it is.
  Fixture fixture;
  fixture.pageLines = true;
  fixture.drawAhead = true;
  fixture.image = ImageWithDigits();
  fixture.Book("book", {Short(24), Short(12)});
  fixture.Start();
  fixture.TickUntilShown();
  // The viewer counts the chapter's pages after it shows the first, which has
  // no number until then.
  EXPECT_TRUE(fixture.LeftsAt(kFootTop).empty());
  // Once it has counted them, it shows that page again with its number, as a
  // page turned: "1/3".
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 1: 3 pages, counted in").size(), 1U);
  EXPECT_TRUE(fixture.Said("book: chapter 1: the page shown again, with its number"));
  EXPECT_EQ(fixture.viewer->First().block, 0U);
  EXPECT_EQ(fixture.Refreshes(), (std::vector<RefreshMode>{RefreshMode::kFull, RefreshMode::kFast}));
  EXPECT_EQ(fixture.LeftsAt(kFootTop), kThreeAtLeft);
  const std::vector<std::uint32_t> first = fixture.PicturesAt(kFootTop);
  ASSERT_EQ(first.size(), 3U);
  fixture.Settle();
  // It drew the second page ahead before it had counted the pages, and drew it
  // again with its number once it had: "2/3".
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.viewer->First().block, 8U);
  EXPECT_EQ(fixture.LeftsAt(kFootTop), kThreeAtLeft);
  const std::vector<std::uint32_t> second = fixture.PicturesAt(kFootTop);
  ASSERT_EQ(second.size(), 3U);
  EXPECT_NE(second[0], second[2]);
  EXPECT_NE(second[0], first[0]);
  EXPECT_EQ(second[1], first[1]);
  EXPECT_EQ(second[2], first[2]);
  // "3/3".
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.viewer->First().block, 16U);
  EXPECT_EQ(fixture.PicturesAt(kFootTop), (std::vector<std::uint32_t>{second[2], second[1], second[2]}));
  fixture.Settle();
  fixture.Press(Button::kUp);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.PicturesAt(kFootTop), second);
  // A page that was shown once the count was done keeps its number: the viewer
  // does not show it again.
  fixture.Settle();
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 1: the page shown again").size(), 1U);
  // The next chapter: the viewer counts it once its first page is shown, and
  // then shows that page again with its number, "1/2".
  fixture.Press(Button::kRight);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.viewer->Chapter(), 1U);
  EXPECT_TRUE(fixture.LeftsAt(kFootTop).empty());
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2: 2 pages, counted in").size(), 1U);
  EXPECT_EQ(fixture.PicturesAt(kFootTop), (std::vector<std::uint32_t>{first[0], second[1], second[0]}));
  // "2/2".
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.PicturesAt(kFootTop), (std::vector<std::uint32_t>{second[0], second[1], second[0]}));
  // The viewer counts the pages of a chapter once while it is shown.
  fixture.Settle();
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2: 2 pages").size(), 1U);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2: the page shown again").size(), 1U);
}

TEST(BookViewer, NumbersAPageThatBeginsInsideACountedPageAsThePageThatHoldsItsFirstLine) {
  // A chapter of 20 paragraphs, counted as pages from paragraphs 0, 8 and 16,
  // read as the test above reads it.
  Fixture fixture;
  fixture.pageLines = true;
  fixture.drawAhead = true;
  fixture.image = ImageWithDigits();
  fixture.Book("book", {Short(20), Short(12)});
  fixture.Start();
  fixture.Settle();
  // "2/3".
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  const std::vector<std::uint32_t> second = fixture.PicturesAt(kFootTop);
  ASSERT_EQ(second.size(), 3U);
  // Up from the next chapter's first page fills the chapter's last page up
  // from its end, from paragraph 12, and the page before it from paragraph 4.
  // The viewer keeps the count of the chapter shown, so the first of these
  // has no number: the viewer counts the chapter again once it is shown.
  fixture.Settle();
  fixture.Go(Button::kRight);
  fixture.Press(Button::kUp);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.viewer->Chapter(), 0U);
  EXPECT_EQ(fixture.viewer->First().block, 12U);
  EXPECT_TRUE(fixture.LeftsAt(kFootTop).empty());
  fixture.Settle();
  fixture.Press(Button::kUp);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.viewer->First().block, 4U);
  // Paragraph 4 is on the first page counted: "1/3".
  const std::vector<std::uint32_t> first = fixture.PicturesAt(kFootTop);
  ASSERT_EQ(first.size(), 3U);
  EXPECT_NE(first[0], second[0]);
  EXPECT_NE(first[0], second[2]);
  EXPECT_EQ(first[1], second[1]);
  EXPECT_EQ(first[2], second[2]);
  // Paragraph 12 is on the second: "2/3".
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.viewer->First().block, 12U);
  EXPECT_EQ(fixture.PicturesAt(kFootTop), second);
}

TEST(BookViewer, GivesUpCountingAChaptersPagesWhereTheImageCannotHoldAllItsFaces) {
  // The serif, the sans and the monospace face in four styles each, at 20 and
  // 30, and the fallback at each size: 26 faces. A chapter of five pages, each
  // of them after a page break: plain, then the serif's four styles at 30, the
  // sans's, the monospace face's, and the serif's four at 20.
  std::vector<ImageFace> faces = TestFaces();
  for (const std::uint16_t size : {std::uint16_t{20}, std::uint16_t{30}}) {
    for (std::uint8_t style = 1; style < 4; ++style) {
      faces.push_back(TestFace(kSans, style, size));
      faces.push_back(TestFace(kMono, style, size));
    }
  }
  const auto styled = [](bn::epub::CssFamilyClass family, std::uint16_t size) {
    BookBlock block;
    block.style.has = bn::epub::kBlockBreaking;
    block.style.breaking = bn::epub::kBreakPageBefore;
    if (size != 0) {
      block.style.has |= bn::epub::kBlockSize;
      block.style.size = size;
    }
    for (std::uint16_t bits = 0; bits < 4; ++bits) {
      block.pieces.push_back(BookStyle(RunOf(bits, family)));
      block.pieces.push_back(BookText("x "));
    }
    return block;
  };
  const std::vector<BookChapter> chapters = {
      {.imported = true,
       .blocks = {BookParagraph("xx"), styled(bn::epub::CssFamilyClass::kUnset, 0),
                  styled(bn::epub::CssFamilyClass::kSans, 0), styled(bn::epub::CssFamilyClass::kMono, 0),
                  styled(bn::epub::CssFamilyClass::kUnset, 667)}}};

  // Down begins each page with at most eight faces held, so it holds every
  // face that a page uses.
  Fixture down;
  down.image = bn::test::FontImageBytes(faces);
  down.Book("book", chapters);
  down.Start();
  down.Settle();
  for (int page = 0; page < 4; ++page) {
    down.Go(Button::kDown);
  }
  EXPECT_EQ(down.Where(), "chapter 1 at 4+0");
  EXPECT_EQ(down.viewer->Setting().RunsNotHeld(), 0U);

  // The count holds every face that the chapter uses, more than the image
  // holds at once (draw::FontImage::kMostHeld), so it lays some text out in
  // another face than Down does: the viewer gives it up.
  Fixture fixture;
  fixture.pageLines = true;
  fixture.drawAhead = true;
  fixture.image = bn::test::FontImageBytes(faces);
  fixture.Book("book", chapters);
  fixture.Start();
  fixture.Settle();
  EXPECT_TRUE(fixture.Said(
      "book: chapter 1: its pages are not counted, since the fonts image could not hold all of its faces at once"))
      << fixture.AllLines();
  EXPECT_TRUE(fixture.LinesThatBegin("book: chapter 1: 5 pages").empty()) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->Counting());
}

TEST(BookViewer, IsNotIdleWhileItCountsTheChaptersPages) {
  Fixture fixture;
  fixture.pageLines = true;
  fixture.drawAhead = true;
  // Five pages of eight paragraphs.
  fixture.Book("book", {Short(40)});
  fixture.Start();
  fixture.TickUntilShown();
  for (int turn = 0; turn < 200000 && !fixture.viewer->Counting(); ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_TRUE(fixture.viewer->Counting()) << fixture.AllLines();
  // Once the page's place is saved, the count still keeps the device awake.
  // The viewer counts at most a page a turn.
  fixture.clock.now += BookViewer::kSaveAfterUs + 1000;
  fixture.display.busy = false;
  fixture.viewer->Tick();
  ASSERT_EQ(fixture.viewer->PlacesSaved(), 1U);
  ASSERT_TRUE(fixture.viewer->Counting()) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->Idle());
  // Once the count is over, it is idle.
  fixture.Settle();
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 1: 5 pages, counted in").size(), 1U) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->Counting());
  EXPECT_TRUE(fixture.viewer->Idle());
}

TEST(BookViewer, CutsATitleTooLongForItsLineShortWithAnEllipsis) {
  // A title of 24 letters and two spaces reaches 248 pixels, more than the
  // 192 between the margins. Its first 17 letters, with the two spaces
  // between them, put the ellipsis 180 pixels in, and it reaches 190: one
  // letter more would reach 200. The 190 are centered in the 192. A title of
  // 170 bytes, more than the line reads, that begins the same way is cut at
  // the same place. The book's title above the page and the chapter's title
  // below it, which has the same room, are each cut so.
  std::string longer = "abcdefgh";
  while (longer.size() < 170) {
    longer += " abcdefgh";
  }
  static_assert(bn::reader::MenuDrawer::kMostLineBytes < 170);
  for (const std::string& title : {std::string("abcdefgh abcdefgh abcdefgh"), longer}) {
    Fixture fixture;
    fixture.pageLines = true;
    fixture.image = ImageWithDigits();
    fixture.Book("book", {Short(1)}, 700, {}, {},
                 {.title = title, .contents = {{.depth = 0, .document = 0, .id = "", .label = title}}});
    fixture.Start();
    fixture.Settle();
    for (const int top : {kHeadTop, kFootTop}) {
      const std::vector<int> lefts = fixture.LeftsAt(top);
      ASSERT_EQ(lefts.size(), 18U) << title.size() << " bytes, at " << top;
      EXPECT_EQ(lefts.front(), kMargin + 1);
      EXPECT_EQ(lefts[8], kMargin + 86);
      EXPECT_EQ(lefts.back(), kMargin + 181);
      std::size_t ellipses = 0;
      for (const BookViewer::Placed& placed : fixture.viewer->Glyphs()) {
        if (placed.y == top && placed.width == WidthIn(kRegular, 20) + 2) {
          EXPECT_EQ(placed.x, kMargin + 181);
          ++ellipses;
        }
      }
      EXPECT_EQ(ellipses, 1U) << title.size() << " bytes, at " << top;
    }
  }
}

TEST(BookViewer, BeginsLinesAtTheBlocksMarginAndIndentsTheFirstLine) {
  Fixture fixture;
  BlockStyle style;
  style.has = bn::epub::kBlockMarginLeft | bn::epub::kBlockIndent;
  style.marginLeft = Ems(32);  // Half the size the reader chose: 15 pixels.
  style.indent = Ems(26);      // 12.
  ASSERT_LE(15, kMostMargin);
  ASSERT_LE(12, kMostIndent);
  // Lines 177 pixels wide, and the first 165: each holds two words of 60 and a
  // space of 8.
  fixture.Book("book", {{.imported = true, .blocks = {BookParagraph("xxxx xxxx xxxx xxxx", style)}}});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{51, 66, 81, 96, 119, 134, 149, 164}));
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)), (std::vector<int>{39, 54, 69, 84, 107, 122, 137, 152}));
}

TEST(BookViewer, AlignsLinesLeftRightOrCenterAsTheirBlockSpecifies) {
  Fixture fixture;
  // A line of 30 pixels on a page 192 wide.
  fixture.Book("book", {{.imported = true,
                         .blocks = {BookParagraph("xx", Aligned(bn::epub::StyleAlign::kCenter)),
                                    BookParagraph("xx", Aligned(bn::epub::StyleAlign::kRight)),
                                    BookParagraph("xx", Aligned(bn::epub::StyleAlign::kLeft)),
                                    BookParagraph("xx", Aligned(bn::epub::StyleAlign::kEnd)),
                                    BookParagraph("xx", Aligned(bn::epub::StyleAlign::kStart))}}});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{105, 120}));
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)), (std::vector<int>{186, 201}));
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(2)), (std::vector<int>{24, 39}));
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(3)), (std::vector<int>{186, 201}));
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(4)), (std::vector<int>{24, 39}));
}

TEST(BookViewer, DrawsTheLinesOfARowOfATableInTheirCells) {
  Fixture fixture;
  // Two columns on a page 192 wide, with half the reader's size of 30 between
  // them: 88 pixels each, and the second 103 in from the margin. A cell's line
  // stands in its cell where its block's alignment puts it.
  fixture.Book("book", {{.imported = true,
                         .blocks = {BookParagraph("xx", InCell(0, 0)), BookParagraph("xx", InCell(0, 1)),
                                    BookParagraph("xx", InCell(1, 0, Aligned(bn::epub::StyleAlign::kCenter))),
                                    BookParagraph("xx", InCell(1, 1, Aligned(bn::epub::StyleAlign::kRight))),
                                    BookParagraph("xx")}}});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{24, 39, 127, 142}));
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)), (std::vector<int>{53, 68, 185, 200}));
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(2)), (std::vector<int>{24, 39}));
}

TEST(BookViewer, JustifiesEveryLineOfAJustifiedBlockButTheLast) {
  Fixture fixture;
  // "xx xx xx xxxx" is 174 pixels wide, with three gaps between its words, and
  // the viewer spreads the 18 pixels left over among them. The last line stays
  // as it is, though it has a gap between words too.
  fixture.Book("book", {{.imported = true,
                         .blocks = {BookParagraph("xx xx xx xxxx xxxx xx", Aligned(bn::epub::StyleAlign::kJustify))}}});
  fixture.justification = bn::layout::Justification::kAsTheBook;
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{24, 39, 68, 83, 112, 127, 156, 171, 186, 201}));
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)), (std::vector<int>{24, 39, 54, 69, 92, 107}));
}

TEST(BookViewer, SetsLinesRaggedUnlessTheReaderChoosesOtherwise) {
  Fixture fixture;
  // The paragraph above, which the book justifies, and one whose alignment the
  // book does not specify.
  fixture.Book("book", {{.imported = true,
                         .blocks = {BookParagraph("xx xx xx xxxx xxxx xx", Aligned(bn::epub::StyleAlign::kJustify)),
                                    BookParagraph("xx xx xx xxxx xxxx xx")}}});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Justification(), bn::layout::Justification::kRagged);
  // Ragged: neither is spread.
  const std::vector<int> ragged{24, 39, 62, 77, 100, 115, 138, 153, 168, 183};
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), ragged);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(2)), ragged);

  // Justified: both are.
  Fixture justified;
  justified.Book("book", {{.imported = true,
                           .blocks = {BookParagraph("xx xx xx xxxx xxxx xx", Aligned(bn::epub::StyleAlign::kJustify)),
                                      BookParagraph("xx xx xx xxxx xxxx xx")}}});
  justified.justification = bn::layout::Justification::kJustified;
  justified.Start();
  justified.Settle();
  const std::vector<int> spread{24, 39, 68, 83, 112, 127, 156, 171, 186, 201};
  EXPECT_EQ(justified.LeftsAt(TopOfLine(0)), spread);
  EXPECT_EQ(justified.LeftsAt(TopOfLine(2)), spread);
}

TEST(BookViewer, JustifiesLinesAsChosenInTheMenuAndOpensTheBookChosenThere) {
  Fixture fixture;
  fixture.Book("a-book",
               {{.imported = true,
                 .blocks = {BookParagraph("xx xx xx xxxx xxxx xx", Aligned(bn::epub::StyleAlign::kJustify))}}});
  fixture.Book("b-book", {Short(1)});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Book(), 0U);
  const std::vector<int> ragged{24, 39, 62, 77, 100, 115, 138, 153, 168, 183};
  const std::vector<int> spread{24, 39, 68, 83, 112, 127, 156, 171, 186, 201};
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), ragged);

  // As the book specifies: the viewer draws the same page again once the menu
  // is closed.
  ASSERT_TRUE(fixture.Choose({"Alignment", "As in the book"}));
  EXPECT_EQ(fixture.viewer->Justification(), bn::layout::Justification::kAsTheBook);
  EXPECT_EQ(fixture.viewer->Book(), 0U);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), spread);
  EXPECT_TRUE(fixture.Said("book: lines justified: as in the book"));
  ASSERT_TRUE(fixture.Choose({"Alignment", "Justified"}));
  EXPECT_EQ(fixture.viewer->Justification(), bn::layout::Justification::kJustified);
  EXPECT_TRUE(fixture.Said("book: lines justified: justified"));
  ASSERT_TRUE(fixture.Choose({"Alignment", "Left"}));
  EXPECT_EQ(fixture.viewer->Justification(), bn::layout::Justification::kRagged);
  EXPECT_TRUE(fixture.Said("book: lines justified: ragged"));
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), ragged);

  // The viewer opens a book chosen in the menu, and justifies it as before.
  ASSERT_TRUE(fixture.Choose({"Books", "b-book"}));
  EXPECT_EQ(fixture.viewer->Book(), 1U);
  EXPECT_EQ(fixture.viewer->Justification(), bn::layout::Justification::kRagged);
}

TEST(BookViewer, ShowsAHyphenWhereALineEndsInsideAWord) {
  Fixture fixture;
  // The first line has room for a word of four letters and six more
  // letters with a hyphen after them, and not for all eleven.
  fixture.Book("book", {{.imported = true, .blocks = {BookParagraph("xxxx hyphenation")}}});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Lines().size(), 2U);
  EXPECT_TRUE(fixture.viewer->Lines()[0].Is(bn::layout::kLineHyphen));
  // The hyphen is five pixels by two, after the sixth letter: 68 pixels of
  // the first word and its space, and 90 of letters.
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 16U);
  EXPECT_EQ(glyphs[10].width, 5);
  EXPECT_EQ(glyphs[10].height, 2);
  EXPECT_EQ(glyphs[10].x, 24 + 68 + 90);
  EXPECT_EQ(glyphs[10].y + glyphs[10].height, kMargin + 26);
  EXPECT_EQ(glyphs[11].x, 24);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)).size(), 5U);
}

TEST(BookViewer, HyphenatesOnlyTextInALanguageThatHasABuiltInTable) {
  // Whether the first line ends inside a word, in a paragraph whose first line
  // has room for a word of four letters and six more letters with a hyphen
  // after them, but not for all eleven. The text is in the book's own language,
  // or in the chapter's language `tag` where one is given.
  const auto broken = [](std::string_view book, std::string_view tag, std::string_view fallback = "en") {
    Fixture fixture;
    fixture.defaultLanguage = fallback;
    BookChapter chapter;
    BookBlock block;
    if (!tag.empty()) {
      chapter.languages.emplace_back(tag);
      block.pieces.push_back(BookStyle(RunStyle{.language = 1}));
    }
    block.pieces.push_back(BookText("xxxx hyphenation"));
    chapter.blocks.push_back(block);
    fixture.Book("book", {chapter}, 700, {}, book);
    fixture.Start();
    fixture.Settle();
    EXPECT_EQ(fixture.viewer->Lines().size(), 2U) << book << " " << tag;
    return !fixture.viewer->Lines().empty() && fixture.viewer->Lines()[0].Is(bn::layout::kLineHyphen);
  };
  EXPECT_TRUE(broken("en-GB", ""));
  EXPECT_TRUE(broken("EN", ""));
  EXPECT_FALSE(broken("de", ""));
  EXPECT_TRUE(broken("", "")) << "a book that names no language, in the default one";
  EXPECT_FALSE(broken("", "", "de")) << "a book that names no language, with German the default";
  EXPECT_TRUE(broken("eng", "")) << "the three-letter code";
  EXPECT_TRUE(broken("de", "en-us"));
  EXPECT_FALSE(broken("en", "fr"));
  EXPECT_FALSE(broken("", "la"));
}

TEST(BookViewer, ReassignsEachRunItsFaceOnAPageWithMoreFacesThanTheSettingHasNumbers) {
  Fixture fixture;
  // Three blocks of four faces each, where the face setting assigns at most
  // eight face numbers at once. By the time the pager has laid out the third
  // block, the first block's faces no longer hold their numbers, and the drawer
  // draws the page from the first block again.
  BookBlock large;
  BookBlock small;
  small.style.has = bn::epub::kBlockSize;
  small.style.size = 667;
  for (std::uint16_t bits = 0; bits < 4; ++bits) {
    large.pieces.push_back(BookStyle(RunOf(bits)));
    large.pieces.push_back(BookText("x "));
    small.pieces.push_back(BookStyle(RunOf(bits)));
    small.pieces.push_back(BookText("x "));
  }
  BookBlock others;
  others.pieces = {BookStyle(RunOf(0, bn::epub::CssFamilyClass::kSans)), BookText("x "),
                   BookStyle(RunOf(0, bn::epub::CssFamilyClass::kMono)), BookText("x "),
                   BookStyle(RunOf(0, bn::epub::CssFamilyClass::kSans)), BookText("x")};
  BookBlock smallOthers = others;
  smallOthers.style = small.style;
  fixture.Book("book", {{.imported = true, .blocks = {large, small, others, smallOthers}}});
  fixture.Start();
  fixture.Settle();
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 14U);
  for (std::uint8_t style = 0; style < 4; ++style) {
    EXPECT_EQ(glyphs[style].width, WidthIn(style, 30)) << int{style};
    EXPECT_EQ(glyphs[style].height, HeightIn(kSerif, 30)) << int{style};
    EXPECT_EQ(glyphs[4U + style].width, WidthIn(style, 20)) << int{style};
    EXPECT_EQ(glyphs[4U + style].height, HeightIn(kSerif, 20)) << int{style};
  }
  EXPECT_EQ(glyphs[8].height, HeightIn(kSans, 30));
  EXPECT_EQ(glyphs[9].height, HeightIn(kMono, 30));
  EXPECT_EQ(glyphs[10].height, HeightIn(kSans, 30));
  EXPECT_EQ(glyphs[11].height, HeightIn(kSans, 20));
  EXPECT_EQ(glyphs[12].height, HeightIn(kMono, 20));
  EXPECT_EQ(glyphs[13].height, HeightIn(kSans, 20));
  EXPECT_EQ(fixture.viewer->Setting().RunsGivenUp(), 0U);
  EXPECT_EQ(fixture.viewer->Setting().RunsNotHeld(), 0U);
}

TEST(BookViewer, SetsEachRunInTheFaceItsStyleSpecifies) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookText("x "), BookStyle(RunOf(bn::epub::kTextItalic)),
                  BookText("x "), BookStyle(RunOf(bn::epub::kTextBold)),
                  BookText("x "), BookStyle(RunOf(0, bn::epub::CssFamilyClass::kSans)),
                  BookText("x "), BookStyle(RunOf(0, bn::epub::CssFamilyClass::kMono)),
                  BookText("x "), BookStyle(RunOf(0)),
                  BookText("x")};
  // A heading two thirds the size: the step at 20.
  BookBlock small = BookParagraph("x");
  small.style.has = bn::epub::kBlockSize;
  small.style.size = 667;
  fixture.Book("book", {{.imported = true, .blocks = {block, small}}});
  fixture.Start();
  fixture.Settle();
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 7U);
  const auto face = [&glyphs](std::size_t at) { return std::pair<int, int>(glyphs[at].width, glyphs[at].height); };
  EXPECT_EQ(face(0), std::make_pair(WidthIn(kRegular, 30), HeightIn(kSerif, 30)));
  EXPECT_EQ(face(1), std::make_pair(WidthIn(bn::draw::kItalic, 30), HeightIn(kSerif, 30)));
  EXPECT_EQ(face(2), std::make_pair(WidthIn(bn::draw::kBold, 30), HeightIn(kSerif, 30)));
  EXPECT_EQ(face(3), std::make_pair(WidthIn(kRegular, 30), HeightIn(kSans, 30)));
  EXPECT_EQ(face(4), std::make_pair(WidthIn(kRegular, 30), HeightIn(kMono, 30)));
  EXPECT_EQ(face(5), std::make_pair(WidthIn(kRegular, 30), HeightIn(kSerif, 30)));
  EXPECT_EQ(face(6), std::make_pair(WidthIn(kRegular, 20), HeightIn(kSerif, 20)));
  // Every letter stands on the first line's baseline, whatever its face. The
  // small one stands on its own line's baseline, at 24 pixels a line: the
  // ascent of 16 below the line's top, plus half of the 3 left over.
  for (std::size_t i = 0; i < 6; ++i) {
    EXPECT_EQ(glyphs[i].y + glyphs[i].height, kMargin + 26) << i;
  }
  EXPECT_EQ(glyphs[6].y + glyphs[6].height, kMargin + 36 + 17);
}

TEST(BookViewer, DrawsLowercaseLettersOfSmallCapsTextAsTheFacesSmallCapitals) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookText("x "), BookStyle(RunOf(bn::epub::kTextSmallCaps)), BookText("xy "),
                  BookStyle(RunOf(bn::epub::kTextSmallCaps, bn::epub::CssFamilyClass::kMono)), BookText("x")};
  fixture.Book("book", {{.imported = true, .blocks = {block}}});
  fixture.Start();
  fixture.Settle();
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 4U);
  // An x as written. In small capitals, the face's small capital x, and a y as
  // written, because the face has no small capital y. In the monospace face,
  // which has no small capitals either, an x.
  EXPECT_EQ(glyphs[0].width, WidthIn(kRegular, 30));
  EXPECT_EQ(glyphs[1].width, WidthIn(kRegular, 30) + 4);
  EXPECT_EQ(glyphs[2].width, WidthIn(kRegular, 30));
  EXPECT_EQ(glyphs[3].width, WidthIn(kRegular, 30));
  EXPECT_EQ(glyphs[3].height, HeightIn(kMono, 30));
}

TEST(BookViewer, DrawsRaisedTextAboveTheBaselineAndLoweredTextBelowIt) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookText("x "), BookStyle(RunOf(bn::epub::kTextRaised)),
                  BookText("x "), BookStyle(RunOf(bn::epub::kTextLowered)),
                  BookText("x "), BookStyle(RunOf(0)),
                  BookText("x")};
  fixture.Book("book", {{.imported = true, .blocks = {block}}});
  fixture.Start();
  fixture.Settle();
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 4U);
  // At the step of 30, raised text is a third of the step and a pixel up, and
  // lowered text a fifth and a pixel down. The text after them is on the
  // baseline again.
  EXPECT_EQ(glyphs[0].y + glyphs[0].height, kMargin + 26);
  EXPECT_EQ(glyphs[1].y + glyphs[1].height, kMargin + 26 - 11);
  EXPECT_EQ(glyphs[2].y + glyphs[2].height, kMargin + 26 + 7);
  EXPECT_EQ(glyphs[3].y + glyphs[3].height, kMargin + 26);
}

// The first picture of a page that is the viewer's own, and not a glyph.
const BookViewer::Placed* OwnPicture(const BookViewer& viewer);

// How far in an item of a list is: 40 of a book's pixels are 75 at 30, as far
// as the spacing limits let a margin reach.
constexpr int kItemMargin = std::min(75, kMostMargin);

// The record of the first block of an item of a list, with `marker` and the
// item's number, and a left margin of 40 of a book's pixels.
BlockStyle ItemStyle(bn::epub::StyleMarker marker, std::uint32_t number) {
  BlockStyle style;
  style.has = bn::epub::kBlockMarker | bn::epub::kBlockMarginLeft;
  style.marginLeft.px = 320;
  style.marker = std::to_underlying(marker);
  style.markerNumber = number;
  return style;
}

TEST(BookViewer, PlacesAnItemsMarkerASpaceBeforeItsFirstLineOnItsBaseline) {
  Fixture fixture;
  fixture.Book("book",
               {{.imported = true, .blocks = {BookParagraph("xx", ItemStyle(bn::epub::StyleMarker::kDecimal, 7))}}});
  fixture.Start();
  fixture.Settle();
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 4U);
  // "7.", for whose characters the test faces have no glyphs, so each is the
  // faces' mark for a missing glyph, 10 pixels wide. Then a space, a quarter of
  // 30 rounded to the nearest pixel, and then the line.
  EXPECT_EQ(glyphs[2].x, kMargin + kItemMargin);
  EXPECT_EQ(glyphs[1].x, kMargin + kItemMargin - 8 - 10);
  EXPECT_EQ(glyphs[0].x, kMargin + kItemMargin - 8 - 20);
  for (std::size_t i = 0; i < glyphs.size(); ++i) {
    EXPECT_EQ(glyphs[i].y + glyphs[i].height, kMargin + 26) << i;
  }
}

TEST(BookViewer, PlacesTheMarkersOfOuterItemsOnTheSameLineEachOutsideItsOwnItem) {
  // An item nested directly in an item, on a page of 160 with a margin of 40:
  // its margin of 40 of a book's pixels is held at 24, and the outer item's,
  // 40 further out, is none. "3." ends a space before the line, which begins at
  // 64, and "1." a space before "3.", which reaches further out than the outer
  // item's side at 40. Each mark is 10 wide, and a space is 8.
  BlockStyle item = ItemStyle(bn::epub::StyleMarker::kDecimal, 3);
  item.outerMarkers = 1;
  item.outer[0] = {.marker = std::to_underlying(bn::epub::StyleMarker::kDecimal),
                   .number = 1,
                   .offset = {.em = 0, .px = 320, .percent = 0}};
  Fixture fixture;
  fixture.margin = 40;
  fixture.Book("book", {{.imported = true, .blocks = {BookParagraph("xx", item)}}});
  fixture.Start();
  fixture.Settle();
  std::vector<int> lefts;
  for (const BookViewer::Placed& placed : fixture.viewer->Glyphs()) {
    lefts.push_back(placed.x);
  }
  EXPECT_EQ(lefts, (std::vector<int>{36, 46, 8, 18, 64, 79}));
}

TEST(BookViewer, MovesAnItemInWhereItsMarkerWouldOtherwisePassThePanelsEdge) {
  // "12.", three marks of 10, and a space of 8, before an item that the book
  // assigns no margin: 38 pixels to the left of its lines, more than either
  // margin has. The face setting moves the item's lines in so that the marker
  // begins at the panel's edge, whatever the margin. The lines then begin 38
  // pixels in and are 194 or 178 wide, and the item fills two of them. The next
  // paragraph begins at the margin.
  BlockStyle item;
  item.has = bn::epub::kBlockMarker;
  item.marker = std::to_underlying(bn::epub::StyleMarker::kDecimal);
  item.markerNumber = 12;
  for (const int margin : {8, 24}) {
    Fixture fixture;
    fixture.margin = static_cast<std::uint16_t>(margin);
    fixture.Book("book", {{.imported = true, .blocks = {BookParagraph("xxxx xxxx xxxx", item), BookParagraph("xx")}}});
    fixture.Start();
    fixture.Settle();
    std::vector<int> lefts;
    for (const BookViewer::Placed& placed : fixture.viewer->Glyphs()) {
      lefts.push_back(placed.x);
    }
    EXPECT_EQ(lefts,
              (std::vector<int>{0, 10, 20, 38, 53, 68, 83, 106, 121, 136, 151, 38, 53, 68, 83, margin, margin + 15}))
        << margin;
    EXPECT_EQ(fixture.LeftsAt(TopOfLine(1, margin)), (std::vector<int>{38, 53, 68, 83})) << margin;
    EXPECT_EQ(fixture.LeftsAt(TopOfLine(2, margin)), (std::vector<int>{margin, margin + 15})) << margin;
  }
}

TEST(BookViewer, SetsAMarkerInTheItemsOwnFaceWhicheverFaceItsTextBeginsIn) {
  Fixture fixture;
  BookBlock item;
  item.style = ItemStyle(bn::epub::StyleMarker::kLowerAlpha, 1);
  item.pieces = {BookStyle(RunOf(bn::epub::kTextItalic)), BookText("xx")};
  fixture.Book("book", {{.imported = true, .blocks = {item}}});
  fixture.Start();
  fixture.Settle();
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 4U);
  // "a." in the regular face, and the line's letters in the italic.
  EXPECT_EQ(glyphs[0].width, WidthIn(kRegular, 30));
  EXPECT_EQ(glyphs[2].width, WidthIn(bn::draw::kItalic, 30));
}

TEST(BookViewer, DrawsADiscCircleOrSquareMarkerTheFaceLacksAsAPictureOfItsOwn) {
  for (const bn::epub::StyleMarker marker :
       {bn::epub::StyleMarker::kDisc, bn::epub::StyleMarker::kCircle, bn::epub::StyleMarker::kSquare}) {
    Fixture fixture;
    fixture.Book("book", {{.imported = true, .blocks = {BookParagraph("xx", ItemStyle(marker, 1))}}});
    fixture.Start();
    fixture.Settle();
    const BookViewer::Placed* own = OwnPicture(*fixture.viewer);
    ASSERT_NE(own, nullptr);
    // The test faces' x-height is 10: a disc 6 across with 2 pixels on
    // either side, its top 8 above the baseline, going on 10; the square 5
    // across, the pixel left over at its right and bottom.
    const int across = marker == bn::epub::StyleMarker::kSquare ? 5 : 6;
    EXPECT_EQ(own->width, across);
    EXPECT_EQ(own->height, across);
    EXPECT_EQ(own->x, kMargin + kItemMargin - 8 - 10 + 2);
    EXPECT_EQ(own->y, kMargin + 26 - 8);
    // And the line's two letters beside it.
    EXPECT_EQ(fixture.viewer->Glyphs().size(), 3U);
  }
}

// A rule that the book shows as a line or as space. If `centred` is not 0, the
// book centers the rule and makes it `centred` percent wide.
BookBlock Rule(bool line, std::int16_t centred = 0) {
  BookBlock rule;
  rule.kind = bn::epub::SegmentBlockKind::kRule;
  rule.style.has = bn::epub::kBlockBreaking;
  rule.style.breaking = line ? bn::epub::kBreakRuleLine : std::uint16_t{0};
  if (centred != 0) {
    rule.style.has = static_cast<std::uint16_t>(rule.style.has | bn::epub::kBlockWidth);
    rule.style.breaking = static_cast<std::uint16_t>(rule.style.breaking | bn::epub::kBreakCentred);
    rule.style.width.percent = static_cast<std::int16_t>(centred * 64);
  }
  return rule;
}

// The pictures of a page that are the viewer's own.
std::vector<BookViewer::Placed> OwnPictures(const BookViewer& viewer) {
  std::vector<BookViewer::Placed> own;
  for (const BookViewer::Placed& placed : viewer.Glyphs()) {
    if (placed.own) {
      own.push_back(placed);
    }
  }
  return own;
}

TEST(BookViewer, DrawsARulesLineAQuarterOfTheTextWideAcrossTheMiddleOfItsLine) {
  Fixture fixture;
  fixture.Book("book", {{.imported = true, .blocks = {Rule(true), BookParagraph("x")}}});
  fixture.Start();
  fixture.Settle();
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  ASSERT_EQ(own.size(), 1U);
  // How high the rule's line is: the paragraph after it begins where the rule
  // ends, with its baseline 26 pixels down.
  const BookViewer::Placed* letter = nullptr;
  for (const BookViewer::Placed& placed : fixture.viewer->Glyphs()) {
    letter = placed.own ? letter : &placed;
  }
  ASSERT_NE(letter, nullptr);
  const int height = letter->y + letter->height - kMargin - 26;
  // A quarter of the page's 192, centered, and two pixels thick at 30, in the
  // middle of the line.
  EXPECT_EQ(own[0].width, 48);
  EXPECT_EQ(own[0].x, kMargin + 72);
  EXPECT_EQ(own[0].height, 2);
  EXPECT_EQ(own[0].y, kMargin + ((height - 2) / 2));
  // On the panel, all of it is black, and nothing on either side is.
  const auto black = [&fixture](int x, int y) {
    const std::size_t rowBytes = fixture.display.size.RowBytes();
    return (fixture.display.shown[(static_cast<std::size_t>(y) * rowBytes) + (static_cast<std::size_t>(x) / 8)] &
            (0x80U >> (static_cast<unsigned>(x) % 8))) == 0;
  };
  for (int y = own[0].y; y < own[0].y + 2; ++y) {
    EXPECT_FALSE(black(own[0].x - 1, y)) << y;
    for (int x = own[0].x; x < own[0].x + 48; ++x) {
      EXPECT_TRUE(black(x, y)) << x << "," << y;
    }
    EXPECT_FALSE(black(own[0].x + 48, y)) << y;
  }
}

TEST(BookViewer, KeepsARulesLineWhenItDrawsAnotherPictureOfItsOwnAfterIt) {
  Fixture fixture;
  fixture.Book("book", {{.imported = true,
                         .blocks = {Rule(true), BookParagraph("xx", ItemStyle(bn::epub::StyleMarker::kCircle, 1))}}});
  fixture.Start();
  fixture.Settle();
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  // The rule's line, and then the circle, each in its own bytes.
  ASSERT_EQ(own.size(), 2U);
  EXPECT_NE(own[0].picture, own[1].picture);
  const std::size_t rowBytes = fixture.display.size.RowBytes();
  for (int y = own[0].y; y < own[0].y + own[0].height; ++y) {
    for (int x = own[0].x; x < own[0].x + own[0].width; ++x) {
      EXPECT_EQ(fixture.display.shown[(static_cast<std::size_t>(y) * rowBytes) + (static_cast<std::size_t>(x) / 8)] &
                    (0x80U >> (static_cast<unsigned>(x) % 8)),
                0U)
          << x << "," << y;
    }
  }
}

TEST(BookViewer, DrawsNoLineForARuleTheBookShowsAsSpace) {
  Fixture fixture;
  fixture.Book("book", {{.imported = true, .blocks = {Rule(false), BookParagraph("x")}}});
  fixture.Start();
  fixture.Settle();
  EXPECT_TRUE(OwnPictures(*fixture.viewer).empty());
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 1U);
}

TEST(BookViewer, DrawsALineWiderThanAPictureMayBeInPiecesSideBySide) {
  Fixture fixture;
  // A page of 752 for the text, and a rule the book centers at full width.
  fixture.display.Resize({.width = 800, .height = 1200});
  fixture.Book("book", {{.imported = true, .blocks = {Rule(true, 100)}}});
  fixture.Start();
  fixture.Settle();
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  // A picture is at most 255 wide, so the line needs three. The last one ends
  // where the line ends and overlaps the one before. All three are in one row.
  ASSERT_EQ(own.size(), 3U);
  EXPECT_EQ(own[0].x, kMargin);
  EXPECT_EQ(own[1].x, kMargin + 255);
  EXPECT_EQ(own[2].x, kMargin + 752 - 255);
  for (const BookViewer::Placed& piece : own) {
    EXPECT_EQ(piece.width, 255);
    EXPECT_EQ(piece.y, own[0].y);
    EXPECT_EQ(piece.picture, own[0].picture);
  }
}

TEST(BookViewer, DrawsARulesLineInARowOfATableInItsCell) {
  // Where a rule's line is when it is alone on the page.
  Fixture alone;
  alone.Book("book", {{.imported = true, .blocks = {Rule(true)}}});
  alone.Start();
  alone.Settle();
  const std::vector<BookViewer::Placed> lone = OwnPictures(*alone.viewer);
  ASSERT_EQ(lone.size(), 1U);
  // Two columns of 88 pixels, the second 103 in. The line is a quarter of the
  // second column wide, in its middle, and as far down as when it is alone.
  Fixture fixture;
  BookBlock rule = Rule(true);
  rule.style = InCell(0, 1, rule.style);
  fixture.Book("book", {{.imported = true, .blocks = {BookParagraph("xx", InCell(0, 0)), rule}}});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{24, 39}));
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  ASSERT_EQ(own.size(), 1U);
  EXPECT_EQ(own[0].width, 22);
  EXPECT_EQ(own[0].x, kMargin + 103 + 33);
  EXPECT_EQ(own[0].height, 2);
  EXPECT_EQ(own[0].y, lone[0].y);
}

// ---- Lines under and through text ----

// Whether the panel shows ink at every pixel of the box from `left` to `right`
// and from `top` to `bottom`, excluding `right` and `bottom`.
bool AllInk(const Fixture& fixture, int left, int right, int top, int bottom) {
  for (int y = top; y < bottom; ++y) {
    for (int x = left; x < right; ++x) {
      if (fixture.display.LevelAt(static_cast<std::size_t>(x), static_cast<std::size_t>(y)) != 0) {
        return false;
      }
    }
  }
  return true;
}

TEST(BookViewer, DrawsALineUnderTheTextTheBookUnderlinesFromItsFirstGlyphToTheEndOfItsLast) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookText("x "), BookStyle(RunOf(bn::epub::kTextUnderline)), BookText("xx xx"), BookStyle(RunOf(0)),
                  BookText(" x")};
  fixture.Book("book", {{.imported = true, .blocks = {block}}});
  fixture.Start();
  fixture.Settle();
  // Letters are 15 apart and spaces 8, so the underlined text runs from 47 to
  // 115, its space included. The fonts image specifies nothing about its faces'
  // lines, so at 30 an underline is 3 pixels below the baseline, which is 26
  // down, and 2 thick.
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{24, 47, 62, 85, 100, 123}));
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  ASSERT_EQ(own.size(), 1U);
  EXPECT_EQ(own[0].x, 47);
  EXPECT_EQ(own[0].width, 68);
  EXPECT_EQ(own[0].y, kMargin + 26 + 3);
  EXPECT_EQ(own[0].height, 2);
  EXPECT_TRUE(AllInk(fixture, 47, 115, kMargin + 29, kMargin + 31));
  EXPECT_FALSE(AllInk(fixture, 46, 47, kMargin + 29, kMargin + 31));
  EXPECT_FALSE(AllInk(fixture, 115, 116, kMargin + 29, kMargin + 31));
}

TEST(BookViewer, EndsAnUnderlineAtItsLastGlyphAndNotASpaceAfterIt) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookStyle(RunOf(bn::epub::kTextUnderline)), BookText("xx  "), BookStyle(RunOf(0)), BookText("x")};
  fixture.Book("book", {{.imported = true, .blocks = {block}}});
  fixture.Start();
  fixture.Settle();
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  ASSERT_EQ(own.size(), 1U);
  EXPECT_EQ(own[0].x, kMargin);
  EXPECT_EQ(own[0].width, 30);
}

TEST(BookViewer, BeginsAnUnderlineAtItsFirstGlyphAndNotASpaceBeforeIt) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookText("x"), BookStyle(RunOf(bn::epub::kTextUnderline)), BookText(" xx")};
  fixture.Book("book", {{.imported = true, .blocks = {block}}});
  fixture.Start();
  fixture.Settle();
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  ASSERT_EQ(own.size(), 1U);
  EXPECT_EQ(own[0].x, kMargin + 23);
  EXPECT_EQ(own[0].width, 30);
}

TEST(BookViewer, UnderlinesNothingOfABlockAfterOneThatEndsUnderlined) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookText("x "), BookStyle(RunOf(bn::epub::kTextUnderline)), BookText("xx")};
  fixture.Book("book", {{.imported = true, .blocks = {block, BookParagraph("xx")}}});
  fixture.Start();
  fixture.Settle();
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  ASSERT_EQ(own.size(), 1U);
  EXPECT_EQ(own[0].y, kMargin + 29);
}

TEST(BookViewer, InksEveryPixelOfALineDrawnInPiecesAsWideAsAPictureMayBe) {
  Fixture fixture;
  // A page of 752 for the text, and a rule that the book centers as wide as the
  // text and a CSS pixel thick, which is 2 pixels at 30. The viewer draws it in
  // pieces of 255 by 2.
  fixture.display.Resize({.width = 800, .height = 1200});
  fixture.Book("book", {{.imported = true, .blocks = {Rule(true, 100)}}});
  fixture.Start();
  fixture.Settle();
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  ASSERT_EQ(own.size(), 3U);
  ASSERT_EQ(own[0].height, 2);
  EXPECT_TRUE(AllInk(fixture, kMargin, kMargin + 752, own[0].y, own[0].y + 2));
}

TEST(BookViewer, DrawsALineThroughStruckTextAndOneUnderItTooIfItIsUnderlined) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookStyle(RunOf(bn::epub::kTextLineThrough)), BookText("xx "),
                  BookStyle(RunOf(bn::epub::kTextLineThrough | bn::epub::kTextUnderline)), BookText("xx")};
  fixture.Book("book", {{.imported = true, .blocks = {block}}});
  fixture.Start();
  fixture.Settle();
  // A line through the whole stretch at three fifths of the x-height of 10, and
  // a line under the second word alone.
  std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  ASSERT_EQ(own.size(), 2U);
  std::sort(own.begin(), own.end(), [](const auto& a, const auto& b) { return a.y < b.y; });
  EXPECT_EQ(own[0].x, kMargin);
  EXPECT_EQ(own[0].width, 68);
  EXPECT_EQ(own[0].y, kMargin + 26 - 6);
  EXPECT_EQ(own[0].height, 2);
  EXPECT_EQ(own[1].x, kMargin + 38);
  EXPECT_EQ(own[1].width, 30);
  EXPECT_EQ(own[1].y, kMargin + 26 + 3);
}

TEST(BookViewer, DrawsOneLineUnderUnderlinedTextOfTwoFaces) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookStyle(RunOf(bn::epub::kTextUnderline)), BookText("x "),
                  BookStyle(RunOf(bn::epub::kTextUnderline | bn::epub::kTextBold)), BookText("x")};
  fixture.Book("book", {{.imported = true, .blocks = {block}}});
  fixture.Start();
  fixture.Settle();
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  ASSERT_EQ(own.size(), 1U);
  EXPECT_EQ(own[0].x, kMargin);
  EXPECT_EQ(own[0].width, 38);
}

TEST(BookViewer, DrawsASeparateUnderlineUnderEachLineOfUnderlinedText) {
  Fixture fixture;
  BookBlock block;
  block.style = Aligned(bn::epub::StyleAlign::kJustify);
  block.pieces = {BookStyle(RunOf(bn::epub::kTextUnderline)), BookText("xx xx xx xx xx xx xx")};
  fixture.Book("book", {{.imported = true, .blocks = {block}}});
  fixture.justification = bn::layout::Justification::kAsTheBook;
  fixture.Start();
  fixture.Settle();
  // Five words on the first line, spread to its width of 192, and two on
  // the second.
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  ASSERT_EQ(own.size(), 2U);
  EXPECT_EQ(own[0].x, kMargin);
  EXPECT_EQ(own[0].width, 192);
  EXPECT_EQ(own[0].y, kMargin + 29);
  EXPECT_EQ(own[1].x, kMargin);
  EXPECT_EQ(own[1].width, 68);
  EXPECT_EQ(own[1].y, kMargin + 36 + 29);
  EXPECT_EQ(own[1].picture, own[0].picture);
}

TEST(BookViewer, RaisesTheLineUnderRaisedTextWithIt) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookStyle(RunOf(bn::epub::kTextUnderline | bn::epub::kTextRaised)), BookText("xx")};
  fixture.Book("book", {{.imported = true, .blocks = {block}}});
  fixture.Start();
  fixture.Settle();
  // Raised a third of the step and a pixel: 11.
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  ASSERT_EQ(own.size(), 1U);
  EXPECT_EQ(own[0].y, kMargin + 26 - 11 + 3);
}

TEST(BookViewer, DrawsTheLinesOfRulesAndOfTextFromOneStripOfInk) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookStyle(RunOf(bn::epub::kTextUnderline)), BookText("xx")};
  fixture.Book("book", {{.imported = true, .blocks = {Rule(true), block}}});
  fixture.Start();
  fixture.Settle();
  // The rule's line and the underline, each 2 pixels thick.
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  ASSERT_EQ(own.size(), 2U);
  EXPECT_EQ(own[0].height, 2);
  EXPECT_EQ(own[1].height, 2);
  EXPECT_EQ(own[1].picture, own[0].picture);
}

TEST(BookViewer, PlacesNoMarkerWhereAnItemsFirstLineIsNotOnThePage) {
  // An item long enough for two pages, and the same paragraph as a plain
  // paragraph. They differ by the marker on the first page, and not at all on
  // the second.
  std::string text;
  for (int word = 0; word < 40; ++word) {
    text += "xxxx ";
  }
  text.pop_back();
  BlockStyle plain = ItemStyle(bn::epub::StyleMarker::kDecimal, 1);
  plain.has = bn::epub::kBlockMarginLeft;
  std::array<std::size_t, 2> first{};
  std::array<std::size_t, 2> second{};
  for (const bool item : {false, true}) {
    Fixture fixture;
    fixture.Book("book",
                 {{.imported = true,
                   .blocks = {BookParagraph(text, item ? ItemStyle(bn::epub::StyleMarker::kDecimal, 1) : plain)}}});
    fixture.Start();
    fixture.Settle();
    first.at(item ? 1 : 0) = fixture.viewer->Glyphs().size();
    fixture.Go(Button::kDown);
    ASSERT_NE(fixture.Where(), "chapter 1 at 0+0");
    second.at(item ? 1 : 0) = fixture.viewer->Glyphs().size();
  }
  EXPECT_EQ(first[1], first[0] + 2);
  EXPECT_EQ(second[1], second[0]);
}

TEST(BookViewer, DrawsAPageThatBeginsPartOfTheWayDownABlockFromTheLineItBeginsWith) {
  Fixture fixture;
  // Thirty words, two to a line, so the first page holds nine lines. The word
  // that begins the second page has taller letters.
  std::string text;
  for (int word = 0; word < 30; ++word) {
    text += word == 18 ? "yyyy " : "xxxx ";
  }
  text.pop_back();
  // The test passes the text to the bundle a few bytes at a time, so that a
  // line's text spans several of the bundle's items.
  fixture.Book("book", {{.imported = true, .blocks = {BookParagraph(text)}}}, 7);
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Lines().size(), 9U);
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 72U);
  EXPECT_EQ(fixture.viewer->Next(), (ChapterPlace{.block = 0, .into = 90}));

  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+90");
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 48U);
  for (std::size_t i = 0; i < glyphs.size(); ++i) {
    EXPECT_EQ(glyphs[i].height, HeightIn(kSerif, 30) + (i < 4 ? 3 : 0)) << i;
  }
  EXPECT_EQ(glyphs[0].x, 24);
  EXPECT_EQ(glyphs[0].y + glyphs[0].height, kMargin + 26);
  // No line on this page is the block's first line, so none is spread and none
  // is indented.
  EXPECT_EQ(glyphs[47].x, 24 + 60 + 8 + 45);
}

TEST(BookViewer, DrawsABlockBeyondTheChaptersIndexByReadingOnFromTheLastIndexedBlock) {
  Fixture fixture;
  // A chapter with twenty blocks more than its index holds, the last nine with
  // taller letters, and a chapter after it from which to come back.
  BookChapter chapter = Short(65536 + 20);
  for (std::size_t i = chapter.blocks.size() - 9; i < chapter.blocks.size(); ++i) {
    chapter.blocks[i] = BookParagraph("yy");
  }
  fixture.Book("book", {chapter, Short(1)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kRight);
  ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0");
  // The last page of the first chapter: its last nine blocks.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 65547+0");
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 18U);
  for (const BookViewer::Placed& placed : glyphs) {
    EXPECT_EQ(placed.height, HeightIn(kSerif, 30) + 3);
  }
  // And the page above it, which spans the last block that the index holds.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 65538+0");
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 18U);
  EXPECT_EQ(fixture.viewer->Glyphs()[0].height, HeightIn(kSerif, 30));
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 65529+0");
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 18U);
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
}

TEST(BookViewer, TurnsPagesForwardAndBackAcrossChaptersAndSkipsThoseWithNothingToShow) {
  Fixture fixture;
  // Twelve lines, two chapters with nothing in them, and two lines.
  fixture.Book("book", {Short(12), {.imported = true, .blocks = {}}, {.imported = true, .blocks = {}}, Short(2)});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Lines().size(), 9U);

  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.viewer->Lines().size(), 3U);
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 4 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), 3U);
  // There is nothing after the last chapter: the page stays.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 4 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), 3U);
  EXPECT_TRUE(fixture.Said("book: nothing after chapter 4 to show"));

  // Back: the last page of the chapter before, which ends with its last
  // line; and the page above that.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 3+0");
  EXPECT_EQ(fixture.viewer->Lines().size(), 9U);
  // Above that are three lines, and the first of them starts a page, so the
  // page is that line's page, filled down.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->Lines().size(), 9U);
  EXPECT_EQ(fixture.viewer->Shown(), 5U);
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), 5U);
  EXPECT_TRUE(fixture.Said("book: nothing before chapter 1 to show"));
  EXPECT_EQ(fixture.PagesSaid(), (std::vector<std::string>{"chapter 1 at 0+0", "chapter 1 at 9+0", "chapter 4 at 0+0",
                                                           "chapter 1 at 3+0", "chapter 1 at 0+0"}));
  // The viewer shows a page of the chapter shown before with a fast refresh,
  // and the first page of another chapter with a half refresh.
  EXPECT_EQ(fixture.Refreshes(), (std::vector<RefreshMode>{RefreshMode::kFull, RefreshMode::kFast, RefreshMode::kHalf,
                                                           RefreshMode::kHalf, RefreshMode::kFast}));
}

TEST(BookViewer, ShowsARefusedChapterAsANoteThatExplainsWhyAndPagesPastItEitherWay) {
  Fixture fixture;
  fixture.Book("book", {Short(2), Refused(ImportReason::kNoMemory), Short(2)});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");

  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
  EXPECT_EQ(fixture.viewer->Chapter(), 1U);
  EXPECT_EQ(fixture.viewer->NoteTitle(), "Chapter 2 of 3 cannot be shown");
  EXPECT_EQ(fixture.viewer->NoteText(), "This chapter is too large for this device to show.");
  // The viewer's own words, and none of the book's lines.
  EXPECT_TRUE(fixture.viewer->Lines().empty());
  EXPECT_FALSE(fixture.viewer->Glyphs().empty());
  EXPECT_TRUE(fixture.Said("book: chapter 2: the note that it is refused (no memory), made in ")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Shown(), 2U);

  // Forward past it, then back to it and past it the other way.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0");
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
  EXPECT_EQ(fixture.viewer->Chapter(), 1U);
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);

  // Going to the next chapter also shows the note.
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0");
  EXPECT_EQ(fixture.PagesSaid(),
            (std::vector<std::string>{"chapter 1 at 0+0", "chapter 3 at 0+0", "chapter 1 at 0+0", "chapter 3 at 0+0"}));
}

TEST(BookViewer, EndsACutShortChapterWithANoteThatExplainsWhyAfterItsLastPage) {
  Fixture fixture;
  fixture.Book("book", {CutShort(12, ImportReason::kNotXml), Short(2)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");

  // After its last line comes the note, as a page of the same chapter.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kCutShort);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 12+0");
  EXPECT_EQ(fixture.viewer->NoteTitle(), "Chapter 1 of 2 is incomplete");
  EXPECT_EQ(fixture.viewer->NoteText(),
            "This chapter is not formatted correctly in the book, so the rest of it cannot be shown.");
  EXPECT_TRUE(fixture.Said("book: chapter 1: the note that it is cut short (not XML), made in ")) << fixture.AllLines();
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kFast);

  // Then the chapter after. Back up, the note, and above it the chapter's last
  // page as it was shown, which ends with its last line.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kCutShort);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 12+0");
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.viewer->Lines().size(), 3U);
}

TEST(BookViewer, ShowsANoteAgainWhenTheMenuClosesAndAfterASizeChange) {
  Fixture fixture;
  fixture.Book("book", {CutShort(2, ImportReason::kNoMemory), Refused(ImportReason::kUnreadable)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kCutShort);

  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  fixture.Go(Button::kBack);
  ASSERT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kCutShort);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 2+0");
  ASSERT_TRUE(fixture.Choose({"Font", "Size", "20"}));
  EXPECT_EQ(fixture.viewer->Size(), 20U);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kCutShort);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 2+0");

  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
  EXPECT_EQ(fixture.viewer->NoteText(), "Part of the book's file is damaged, so this chapter cannot be shown.");
  ASSERT_TRUE(fixture.Choose({"Font", "Size", "30"}));
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
  EXPECT_EQ(fixture.viewer->Chapter(), 1U);
}

TEST(BookViewer, SavesNoPlaceOnANoteAndKeepsThePlaceOfThePageBefore) {
  Fixture fixture;
  fixture.Book("book", {Short(2), Refused(ImportReason::kNotXml)});
  fixture.Start();
  fixture.Settle();
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_EQ(fixture.LeftAt("book"), "chapter 1 at 0+0");
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
  fixture.Wait(5'000'000);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->PlacesSaved(), 1U);
}

TEST(BookViewer, IsIdleOnlyOnceThePageShownIsAtRestAndItsPlaceIsSaved) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  EXPECT_FALSE(fixture.viewer->Idle()) << "the first page is on its way";
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->Idle()) << "the place of the page shown is not saved yet";
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_TRUE(fixture.viewer->Idle());

  fixture.Press(Button::kDown);
  EXPECT_FALSE(fixture.viewer->Idle()) << "a press waits";
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_FALSE(fixture.viewer->Idle()) << "the place of the next page is not saved yet";
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_TRUE(fixture.viewer->Idle());
  EXPECT_EQ(fixture.viewer->PlacesSaved(), 2U);

  // The menu, once shown, waits for a press as a page does.
  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_TRUE(fixture.viewer->Idle());
}

TEST(BookViewer, IsIdleOnceItHasFailed) {
  Fixture fixture;
  fixture.image.clear();  // No fonts image, so the viewer cannot start.
  fixture.Start();
  ASSERT_EQ(fixture.viewer->CurrentState(), State::kFailed);
  EXPECT_TRUE(fixture.viewer->Idle());
}

TEST(BookViewer, BreaksANotesWordsIntoLinesBetweenTheMargins) {
  Fixture fixture;
  fixture.Book("book", {Refused(ImportReason::kNotXml)});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
  std::vector<int> tops;
  for (const BookViewer::Placed& glyph : fixture.viewer->Glyphs()) {
    if (glyph.own) {
      continue;
    }
    EXPECT_GE(glyph.x, kMargin);
    EXPECT_LE(glyph.x + glyph.width, 240 - kMargin);
    // A line's top, from its letters other than the taller y.
    if (glyph.height == HeightIn(kSerif, 30) && std::find(tops.begin(), tops.end(), glyph.y) == tops.end()) {
      tops.push_back(glyph.y);
    }
  }
  // The title fills more than one line, and the text more lines below it, each
  // line below the one before. The viewer cuts nothing at the margin except a
  // word too long for a line.
  EXPECT_GE(tops.size(), 5U);
  EXPECT_TRUE(std::is_sorted(tops.begin(), tops.end()));
}

TEST(BookViewer, ShowsTheFirstPageOfAnotherBookByAHalfRefresh) {
  Fixture fixture;
  fixture.Book("a-first", {Short(12)});
  fixture.Book("b-second", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_TRUE(fixture.Choose({"Books", "b-second"}));
  EXPECT_EQ(fixture.viewer->Book(), 1U);
  fixture.Go(Button::kDown);
  // The first page with a full refresh and the next with a fast one; then the
  // menu's lists, each with a fast one; then the other book's first page with a
  // half refresh, and its next page with a fast one.
  const std::vector<RefreshMode> modes = fixture.Refreshes();
  ASSERT_GE(modes.size(), 5U);
  EXPECT_EQ(modes[0], RefreshMode::kFull);
  for (std::size_t at = 1; at + 2 < modes.size(); ++at) {
    EXPECT_EQ(modes[at], RefreshMode::kFast) << at;
  }
  EXPECT_EQ(modes[modes.size() - 2], RefreshMode::kHalf);
  EXPECT_EQ(modes.back(), RefreshMode::kFast);
  // A press requested each page after the first, the press that chose the book
  // among them.
  EXPECT_EQ(fixture.LinesThatBegin("book: from the press").size(), 3U) << fixture.AllLines();
}

TEST(BookViewer, LogsEachPageInLinesShorterThanTheLogLineLimit) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  // Each reading of the clock advances it by a slice, so every time that a page
  // took has several digits.
  fixture.clock.step = 30000;
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  const std::vector<std::string> pages = fixture.LinesThatBegin("book: chapter ");
  const std::vector<std::string> panel = fixture.LinesThatBegin("book: the panel: ");
  ASSERT_EQ(pages.size(), 2U) << fixture.AllLines();
  ASSERT_EQ(panel.size(), 2U) << fixture.AllLines();
  // The viewer laid out the second page ahead, and its log line reports it.
  EXPECT_NE(pages[1].find(" (laid out ahead in "), std::string::npos) << pages[1];
  for (const std::string& line : fixture.Lines()) {
    EXPECT_LT(line.size(), bn::core::kMaxTextLength) << line;
  }
  // Each line holds everything it has to report, up to its last figure.
  for (const std::string& line : pages) {
    EXPECT_TRUE(line.ends_with(" ms")) << line;
    EXPECT_EQ(line.find("planes"), std::string::npos) << line;
  }
  for (const std::string& line : panel) {
    EXPECT_TRUE(line.ends_with(" ms") || line.ends_with("requested")) << line;
    EXPECT_NE(line.find(" refresh "), std::string::npos) << line;
  }
}

TEST(BookViewer, LogsHowLongAfterThePressItsPageReachedThePanel) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // No press requested the first page.
  EXPECT_TRUE(fixture.LinesThatBegin("book: from the press").empty());
  fixture.Go(Button::kDown);
  const std::vector<std::string> said = fixture.LinesThatBegin("book: from the press");
  ASSERT_EQ(said.size(), 1U) << fixture.AllLines();
  EXPECT_NE(said[0].find(" ms to the refresh and "), std::string::npos) << said[0];
  EXPECT_NE(said[0].find(" ms to the page"), std::string::npos) << said[0];
  // No press requests the pages of a tour either.
  Fixture touring;
  touring.tour = true;
  touring.Book("book", {Short(30)});
  touring.Start();
  touring.Settle();
  EXPECT_GT(touring.viewer->Shown(), 1U);
  EXPECT_TRUE(touring.LinesThatBegin("book: from the press").empty());
}

TEST(BookViewer, TimesEachPageOfATourFromWhenTheTourRequestedIt) {
  Fixture touring;
  touring.tour = true;
  touring.Book("a", {Short(30)});
  touring.Book("b", {Short(30)});
  touring.Start();
  touring.Settle();
  ASSERT_TRUE(touring.viewer->TourDone()) << touring.AllLines();
  // The tour requested every page except the very first, which nothing
  // requested: the pages forward, the pages back, and the second book's first
  // page.
  const std::vector<std::string> said = touring.LinesThatBegin("book: from the tour's request, ");
  EXPECT_EQ(said.size(), touring.viewer->Shown() - 1) << touring.AllLines();
  for (const std::string& line : said) {
    EXPECT_NE(line.find(" ms to the refresh and "), std::string::npos) << line;
    EXPECT_TRUE(line.ends_with(" ms to the page")) << line;
  }
}

TEST(BookViewer, GoesToTheStartOfTheNextAndThePreviousChapter) {
  Fixture fixture;
  fixture.Book("book", {Short(12), {.imported = true, .blocks = {}}, Short(12), Short(1)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0");
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 3 at 9+0");
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.Where(), "chapter 4 at 0+0");
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.Where(), "chapter 4 at 0+0");
  fixture.Go(Button::kLeft);
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0");
  fixture.Go(Button::kLeft);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  fixture.Go(Button::kLeft);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), 6U);
}

TEST(BookViewer, ChangesTheSizeAndTypefaceFromThePageShown) {
  Fixture fixture;
  std::string text;
  for (int word = 0; word < 30; ++word) {
    text += "xxxx ";
  }
  text.pop_back();
  fixture.Book("book", {{.imported = true, .blocks = {BookParagraph(text)}}});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+90");

  // Another size: the viewer shows the page that holds the place where the page
  // shown began. A line holds four words of 40 and three spaces of 5, so the
  // line with the nineteenth word begins with the seventeenth.
  ASSERT_TRUE(fixture.Choose({"Font", "Size", "20 px"}));
  EXPECT_EQ(fixture.viewer->Size(), 20);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+80");
  ASSERT_FALSE(fixture.viewer->Glyphs().empty());
  EXPECT_EQ(fixture.viewer->Glyphs()[0].width, WidthIn(kRegular, 20));
  EXPECT_EQ(fixture.viewer->Glyphs()[0].height, HeightIn(kSerif, 20));
  EXPECT_TRUE(fixture.Said("book: laid out in the serif at 20 px"));

  // The other kind, at the same size.
  ASSERT_TRUE(fixture.Choose({"Font", "Typeface", "Sans"}));
  EXPECT_EQ(fixture.viewer->Size(), 20);
  EXPECT_EQ(fixture.viewer->Role(), bn::draw::FaceRole::kSans);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+80");
  EXPECT_EQ(fixture.viewer->Glyphs()[0].height, HeightIn(kSans, 20));
  EXPECT_TRUE(fixture.Said("book: laid out in the sans at 20 px"));

  ASSERT_TRUE(fixture.Choose({"Font", "Size", "30 px"}));
  EXPECT_EQ(fixture.viewer->Size(), 30);
  EXPECT_EQ(fixture.viewer->Role(), bn::draw::FaceRole::kSans);
  EXPECT_EQ(fixture.viewer->Shown(), 5U);
}

TEST(BookViewer, GoesFromBookToBookAndBackToTheFirstWhereItWasLeft) {
  Fixture fixture;
  fixture.Book("a", {Short(12)});
  fixture.Book("b", {{.imported = true, .blocks = {BookParagraph("yy")}}});
  // The file that a Mac writes beside each file it copies is not a book.
  fixture.storage.Put("/books/._b", {1, 2, 3});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Books().size(), 2U);
  fixture.Go(Button::kDown);
  ASSERT_TRUE(fixture.Choose({"Books", "b"}));
  EXPECT_EQ(fixture.viewer->Book(), 1U);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  ASSERT_EQ(fixture.viewer->Glyphs().size(), 2U);
  EXPECT_EQ(fixture.viewer->Glyphs()[0].height, HeightIn(kSerif, 30) + 3);
  // These letters have two thirds of full ink, so the page has a gray pass.
  EXPECT_TRUE(fixture.viewer->GrayShown());
  // The first book was left at its second page, and opens there again. The
  // viewer saved its place as it opened the second book, though no time had
  // passed.
  EXPECT_EQ(fixture.LeftAt("a"), "chapter 1 at 9+0");
  ASSERT_TRUE(fixture.Choose({"Books", "a"}));
  EXPECT_EQ(fixture.viewer->Book(), 0U);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 6U);
  EXPECT_EQ(fixture.viewer->Shown(), 4U);
  EXPECT_TRUE(fixture.Said("book: where it was left: chapter 1 at 9+0")) << fixture.AllLines();
  // The second was left at its first page.
  EXPECT_EQ(fixture.LeftAt("b"), "chapter 1 at 0+0");
}

TEST(BookViewer, AsksForAShorterNameWhenABooksFileNameIsTooLongForItsBundle) {
  Fixture fixture;
  // Its path is a byte longer than the card accepts.
  fixture.storage.Put("/books/" + std::string(244, 'n') + ".epub", bn::test::Epub(bn::test::BookOfChapters(2, 5)));
  fixture.Start();
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->HasPage());
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kBookNotOpened);
  EXPECT_EQ(fixture.viewer->WhyNotOpened(), BookViewer::NotOpened::kNameTooLong);
  EXPECT_EQ(fixture.viewer->NoteTitle(), std::string(244, 'n') + " cannot be opened");
  EXPECT_EQ(fixture.viewer->NoteText(),
            "The name of its file on the memory card is too long. Give the file a shorter name to read this book.");
}

TEST(BookViewer, ReportsThatANonBookFileAndABookWithNothingInItCannotBeOpened) {
  Fixture fixture;
  // A file named as an EPUB that is not a ZIP file.
  fixture.storage.Put("/books/a-not-a-bundle.epub", std::vector<std::uint8_t>(10000, 0x5A));
  fixture.Book("b-nothing", {{.imported = true, .blocks = {}}, {.imported = true, .blocks = {}}});
  fixture.Book("c-book", {Short(1)});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kReady);
  EXPECT_FALSE(fixture.viewer->HasPage());
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kBookNotOpened);
  EXPECT_EQ(fixture.viewer->WhyNotOpened(), BookViewer::NotOpened::kNotABook);
  EXPECT_EQ(fixture.viewer->NoteTitle(), "a-not-a-bundle cannot be opened");
  EXPECT_EQ(fixture.viewer->NoteText(), "This file is not a book the device can read.");
  EXPECT_FALSE(fixture.viewer->Glyphs().empty());
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_TRUE(fixture.Said("book: a-not-a-bundle.epub: nothing to show ("));
  EXPECT_TRUE(
      fixture.Said("book: a-not-a-bundle.epub: the note that it cannot be opened (the importer cannot read "
                   "the EPUB as a ZIP file)"))
      << fixture.AllLines();
  // The buttons that move through a book do nothing. The menu opens another
  // book.
  fixture.Go(Button::kDown);
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  ASSERT_TRUE(fixture.Choose({"Books", "b-nothing"}));
  EXPECT_FALSE(fixture.viewer->HasPage());
  EXPECT_TRUE(fixture.Said("book: b-nothing.epub: nothing to show (no chapter of it has anything to show)"));
  EXPECT_EQ(fixture.viewer->WhyNotOpened(), BookViewer::NotOpened::kNothingToShow);
  EXPECT_EQ(fixture.viewer->NoteText(), "It has nothing in it the device can show.");
  ASSERT_TRUE(fixture.Choose({"Books", "c-book"}));
  EXPECT_TRUE(fixture.viewer->HasPage());
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 2U);
  EXPECT_EQ(fixture.viewer->Shown(), 3U);
}

TEST(BookViewer, ReportsWhenTheCardHasNoBooks) {
  Fixture fixture;
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kReady);
  EXPECT_TRUE(fixture.Said("book: /books holds no book"));
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNoBooks);
  EXPECT_EQ(fixture.viewer->NoteTitle(), "No books");
  EXPECT_EQ(fixture.viewer->NoteText(),
            "Copy EPUB files to the books folder on the memory card, then open and close the menu.");
  EXPECT_FALSE(fixture.viewer->Glyphs().empty());
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_TRUE(fixture.Said("book: the note that there are no books in /books"));
  // The buttons that move through a book do nothing.
  fixture.Go(Button::kDown);
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_FALSE(fixture.viewer->HasPage());
  // Closing the menu makes the viewer look in the folder again. First it finds
  // nothing, and then it finds a book there and opens it.
  ASSERT_TRUE(fixture.Choose({}));
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNoBooks);
  fixture.Book("book", {Short(1)});
  ASSERT_TRUE(fixture.Choose({}));
  EXPECT_TRUE(fixture.viewer->HasPage()) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 2U);
}

TEST(BookViewer, ReportsWhenThereIsNoCardAndFindsOnePutInLater) {
  Fixture fixture;
  fixture.Book("book", {Short(1)});
  fixture.storage.TakeOut();
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kReady);
  EXPECT_TRUE(fixture.Said("book: there is no memory card"));
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNoCard);
  EXPECT_EQ(fixture.viewer->NoteTitle(), "No memory card");
  EXPECT_EQ(fixture.viewer->NoteText(),
            "Put in a memory card with EPUB files in its books folder, then open and close the menu.");
  EXPECT_FALSE(fixture.viewer->Glyphs().empty());
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_TRUE(fixture.Said("book: the note that there is no memory card"));
  // Closing the menu makes the viewer look for the card again. First there is
  // none, and then someone has put the card in, and the viewer opens its book.
  ASSERT_TRUE(fixture.Choose({}));
  EXPECT_TRUE(fixture.Said("book: found no memory card (absent)"));
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNoCard);
  EXPECT_FALSE(fixture.viewer->HasPage());
  fixture.storage.PutBack();
  ASSERT_TRUE(fixture.Choose({}));
  EXPECT_TRUE(fixture.viewer->HasPage()) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 2U);
}

TEST(BookViewer, FindsTheBooksCopiedToTheCardWhileItWasOut) {
  Fixture fixture;
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNoBooks);
  // Someone takes the card out, copies a book to it, and puts it back. Until
  // storage starts again, the card answers nothing.
  fixture.Book("book", {Short(1)});
  fixture.storage.TakeOut();
  fixture.storage.PutBack();
  ASSERT_TRUE(fixture.Choose({}));
  EXPECT_TRUE(fixture.viewer->HasPage()) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 2U);
}

TEST(BookViewer, AbandonsAPageBeingWrittenForAPressMadeMeanwhile) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  // One band to a turn: each reading of the clock advances it by a slice.
  fixture.clock.step = 30000;
  fixture.Press(Button::kDown);
  const std::size_t written = fixture.display.Count(Op::kWrite);
  for (int turn = 0; turn < 1000 && fixture.display.Count(Op::kWrite) == written; ++turn) {
    fixture.viewer->Tick();
  }
  ASSERT_GT(fixture.display.Count(Op::kWrite), written);
  ASSERT_EQ(fixture.display.Count(Op::kRefresh), 1U);
  fixture.Press(Button::kDown);
  fixture.Settle();
  // The second page was never shown.
  EXPECT_EQ(fixture.Where(), "chapter 1 at 18+0");
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 2U);
  EXPECT_EQ(fixture.PagesSaid(), (std::vector<std::string>{"chapter 1 at 0+0", "chapter 1 at 18+0"}));
}

TEST(BookViewer, ShowsAgainAPageItAbandonedForAPressThatLedNowhere) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.clock.step = 30000;
  // Down to the last page, and Down again while the panel writes its rows.
  fixture.Press(Button::kDown);
  const std::size_t written = fixture.display.Count(Op::kWrite);
  for (int turn = 0; turn < 1000 && fixture.display.Count(Op::kWrite) == written; ++turn) {
    fixture.viewer->Tick();
  }
  ASSERT_EQ(fixture.display.Count(Op::kRefresh), 1U);
  fixture.Press(Button::kDown);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 6U);
  EXPECT_TRUE(fixture.Said("book: nothing after chapter 1 to show"));
  // The panel shows the last page's three lines, and no trace of the first
  // page's fourth line.
  EXPECT_EQ(fixture.display.LevelAt(24, static_cast<std::size_t>(TopOfLine(2))), 0);
  EXPECT_EQ(fixture.display.LevelAt(24, static_cast<std::size_t>(TopOfLine(3))), 3);
  // Down again, with the page on the panel, shows nothing again.
  fixture.clock.step = 10;
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 2U);
}

// The glyphs of the page drawn, each as its position, its size, and which
// picture it is.
std::vector<std::array<std::int64_t, 5>> PlacedOf(const BookViewer& viewer) {
  std::vector<std::array<std::int64_t, 5>> placed;
  for (const BookViewer::Placed& glyph : viewer.Glyphs()) {
    placed.push_back({glyph.x, glyph.y, glyph.width, glyph.height, glyph.picture});
  }
  return placed;
}

TEST(BookViewer, LaysOutThePageAfterTheOneShownAheadAsItWouldAfterThePress) {
  // Two paragraphs of long words, inside which lines end, over many pages.
  constexpr std::array<std::string_view, 5> kWords = {"considerable", "understanding", "of", "extraordinary",
                                                      "development"};
  std::string text;
  for (std::size_t word = 0; word < 120; ++word) {
    text += kWords.at(word % kWords.size());
    text += ' ';
  }
  text.pop_back();
  const std::vector<BookChapter> book = {{.imported = true, .blocks = {BookParagraph(text), BookParagraph(text)}}};
  // Each page laid out ahead while the one before it was shown.
  Fixture ahead;
  ahead.Book("book", book);
  ahead.Start();
  ahead.Settle();
  // Each page laid out after its press: Down, and Down again while the panel
  // writes the page that the first Down requested. The second press makes the
  // viewer abandon that page before it is shown and before the viewer lays out
  // anything after it ahead.
  Fixture after;
  after.Book("book", book);
  after.Start();
  after.Settle();
  bool hyphens = false;
  for (int pages = 0; pages < 3; ++pages) {
    ahead.Go(Button::kDown);
    ahead.Go(Button::kDown);
    after.Press(Button::kDown);
    after.TickUntilWritten();
    after.Press(Button::kDown);
    after.Settle();
    ASSERT_EQ(ahead.Where(), after.Where()) << pages;
    ASSERT_EQ(ahead.viewer->Lines().size(), after.viewer->Lines().size()) << pages;
    EXPECT_EQ(PlacedOf(*ahead.viewer), PlacedOf(*after.viewer)) << pages;
    for (const bn::layout::ChapterLine& line : ahead.viewer->Lines()) {
      hyphens = hyphens || line.Is(bn::layout::kLineHyphen);
    }
  }
  EXPECT_TRUE(hyphens);
  // The first viewer logs that for every page it showed after the first, and
  // the second for none.
  EXPECT_EQ(ahead.LinesThatBegin("book: chapter ").size(), 7U);
  for (const std::string& line : ahead.LinesThatBegin("book: chapter ")) {
    EXPECT_EQ(line.find(" (laid out ahead in ") != std::string::npos, line.find(" at 0+0,") == std::string::npos)
        << line;
  }
  EXPECT_FALSE(after.Said(" (laid out ahead in ")) << after.AllLines();
}

TEST(BookViewer, DiscardsThePageAfterPartlyLaidOutAheadForAPressOtherThanDown) {
  for (const Button button : {Button::kUp, Button::kRight, Button::kLeft}) {
    Fixture fixture;
    fixture.Book("book", {Short(60), Short(30)});
    fixture.Start();
    fixture.Settle();
    fixture.Go(Button::kDown);
    ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
    // Down again, with the refresh left running while the viewer lays out the
    // page after ahead a step at a time. Part of the way through, another
    // press, which waits for the refresh.
    fixture.clock.step = 30000;
    fixture.Press(Button::kDown);
    const std::size_t refreshes = fixture.display.Count(Op::kRefresh);
    for (int turn = 0; turn < 100 && fixture.display.Count(Op::kRefresh) == refreshes; ++turn) {
      fixture.display.busy = false;
      fixture.viewer->Tick();
    }
    ASSERT_GT(fixture.display.Count(Op::kRefresh), refreshes);
    fixture.viewer->Tick();
    fixture.viewer->Tick();
    fixture.Press(button);
    fixture.clock.step = 10;
    fixture.Settle();
    EXPECT_FALSE(fixture.Said("could not lay out")) << fixture.AllLines();
    // Left from the first chapter has none before it to go to.
    EXPECT_EQ(fixture.Where(), button == Button::kUp      ? "chapter 1 at 9+0"
                               : button == Button::kRight ? "chapter 2 at 0+0"
                                                          : "chapter 1 at 18+0")
        << fixture.AllLines();
    // And the viewer lays out pages as usual after it.
    fixture.Go(Button::kDown);
    EXPECT_FALSE(fixture.Said("could not lay out")) << fixture.AllLines();
  }
}

TEST(BookViewer, LaysOutPagesAsUsualAfterAbandoningOneForAPressTheOtherWay) {
  for (int ticks = 1; ticks <= 8; ++ticks) {
    Fixture fixture;
    fixture.Book("book", {Short(30), Short(60)});
    fixture.Start();
    fixture.Settle();
    // Right, and then Left while the viewer opens the next chapter or lays out
    // its first page, a step at a time.
    fixture.clock.step = 30000;
    fixture.Press(Button::kRight);
    for (int turn = 0; turn < ticks; ++turn) {
      fixture.viewer->Tick();
    }
    fixture.Press(Button::kLeft);
    fixture.clock.step = 10;
    fixture.Settle();
    ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0") << ticks;
    fixture.Go(Button::kDown);
    EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0") << ticks;
    fixture.Go(Button::kRight);
    EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << ticks;
    EXPECT_FALSE(fixture.Said("could not lay out")) << ticks << "\n" << fixture.AllLines();
  }
}

TEST(BookViewer, ShowsAPageWhenTheOpenBookIsChosenAgainAndAPressGoesBackBeforeItsFirstPage) {
  for (int ticks = 0; ticks <= 40; ticks += 5) {
    Fixture fixture;
    fixture.Book("book", {Short(60)});
    fixture.Start();
    fixture.Settle();
    fixture.Go(Button::kDown);
    ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
    // The Books list, with its mark on the open book.
    fixture.Go(Button::kConfirm);
    fixture.Go(Button::kUp);
    fixture.Go(Button::kConfirm);
    ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Books");
    const std::size_t shown = fixture.viewer->Shown();
    // The book chosen, then Down, and Up some turns later, before the book's
    // first page is on the panel.
    fixture.clock.step = 30000;
    fixture.Press(Button::kConfirm);
    fixture.Press(Button::kDown);
    for (int turn = 0; turn < ticks; ++turn) {
      fixture.viewer->Tick();
    }
    fixture.Press(Button::kUp);
    fixture.clock.step = 10;
    fixture.Settle();
    // The panel shows a page of the book, not the list.
    EXPECT_FALSE(fixture.viewer->MenuOpen()) << ticks;
    EXPECT_GT(fixture.viewer->Shown(), shown) << ticks << "\n" << fixture.AllLines();
  }
}

TEST(BookViewer, KeepsThePageShownWhenThePressAfterGoesTheOtherWay) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  // Down, and Up while the viewer draws that page: it shows nothing more.
  fixture.clock.step = 30000;
  fixture.Press(Button::kDown);
  fixture.viewer->Tick();
  fixture.Press(Button::kUp);
  fixture.clock.step = 10;
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 1U);
  EXPECT_TRUE(fixture.Said("book: a press the other way abandons the pending page")) << fixture.AllLines();
  // And Up while the panel writes its rows: the same.
  fixture.Press(Button::kDown);
  fixture.TickUntilWritten();
  fixture.Press(Button::kUp);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 1U);
  // The viewer shows the page after when Down requests it again.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_EQ(fixture.PagesSaid(), (std::vector<std::string>{"chapter 1 at 0+0", "chapter 1 at 9+0"}));
}

TEST(BookViewer, GoesToTheChapterAfterThePendingPageWhenItIsRequestedMeanwhile) {
  Fixture fixture;
  fixture.Book("book", {Short(30), Short(2)});
  fixture.Start();
  fixture.Settle();
  fixture.clock.step = 30000;
  fixture.Press(Button::kDown);
  fixture.viewer->Tick();
  fixture.Press(Button::kRight);
  fixture.clock.step = 10;
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.PagesSaid(), (std::vector<std::string>{"chapter 1 at 0+0", "chapter 2 at 0+0"}));
}

TEST(BookViewer, HandlesAChapterPressFromThePendingPageOnceThatPageIsLaidOut) {
  Fixture fixture;
  // Chapters of a page each.
  fixture.Book("book", {Short(9), Short(9), Short(9)});
  fixture.Start();
  fixture.Settle();
  // Down, to the first page of the second chapter, and Right while the viewer
  // looks for that page: the viewer goes to the chapter after that page's.
  fixture.clock.step = 30000;
  fixture.Press(Button::kDown);
  fixture.viewer->Tick();
  fixture.Press(Button::kRight);
  fixture.clock.step = 10;
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0");
  EXPECT_EQ(fixture.PagesSaid(), (std::vector<std::string>{"chapter 1 at 0+0", "chapter 3 at 0+0"}));
}

TEST(BookViewer, HandlesEveryPressMadeDuringARefreshAndShowsOnlyThePageTheyLeadTo) {
  Fixture fixture;
  fixture.Book("book", {Short(60)});
  fixture.Start();
  fixture.Settle();
  // Down, and three more while the panel refreshes that page.
  fixture.Press(Button::kDown);
  fixture.TickUntilRefreshing();
  fixture.Press(Button::kDown);
  fixture.Press(Button::kDown);
  fixture.Press(Button::kDown);
  fixture.TickWhileBusy();
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 36+0");
  EXPECT_EQ(fixture.PagesSaid(),
            (std::vector<std::string>{"chapter 1 at 0+0", "chapter 1 at 9+0", "chapter 1 at 36+0"}));
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 3U);
}

TEST(BookViewer, ShowsNothingNewForDownAndUpPressedDuringARefresh) {
  Fixture fixture;
  fixture.Book("book", {Short(60)});
  fixture.Start();
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilRefreshing();
  fixture.Press(Button::kDown);
  fixture.Press(Button::kUp);
  fixture.TickWhileBusy();
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.PagesSaid(), (std::vector<std::string>{"chapter 1 at 0+0", "chapter 1 at 9+0"}));
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 2U);
  EXPECT_TRUE(fixture.Said("book: a press the other way abandons the pending page")) << fixture.AllLines();
}

TEST(BookViewer, ShowsTheLastPageItSkippedWhenThePressAfterGoesTheOtherWay) {
  Fixture fixture;
  fixture.Book("book", {Short(60)});
  fixture.Start();
  fixture.Settle();
  // Down, and then Down, Down and Up while the panel refreshes that page: the
  // viewer shows the page one on from it.
  fixture.Press(Button::kDown);
  fixture.TickUntilRefreshing();
  fixture.Press(Button::kDown);
  fixture.Press(Button::kDown);
  fixture.Press(Button::kUp);
  fixture.TickWhileBusy();
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 18+0");
  EXPECT_EQ(fixture.PagesSaid(),
            (std::vector<std::string>{"chapter 1 at 0+0", "chapter 1 at 9+0", "chapter 1 at 18+0"}));
  EXPECT_TRUE(fixture.Said(
      "book: a press the other way abandons the pending page, and the viewer returns to the last page skipped"))
      << fixture.AllLines();
  // And Up, Up and Down: the page one back from it, as it was shown.
  fixture.Press(Button::kDown);
  fixture.TickUntilRefreshing();
  fixture.Press(Button::kUp);
  fixture.Press(Button::kUp);
  fixture.Press(Button::kDown);
  fixture.TickWhileBusy();
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 18+0");
  EXPECT_NE(fixture.LinesThatBegin("book: chapter 1 at 18+0").back().find("(as it was shown)"), std::string::npos)
      << fixture.AllLines();
}

TEST(BookViewer, KeepsSixteenPressesWaitingAndSkipsFifteenPagesBeforeShowingOne) {
  Fixture fixture;
  fixture.Book("book", {Short(200)});
  fixture.Start();
  fixture.Settle();
  // Down, and 18 more while the panel refreshes that page. The first of them
  // requests a page, 16 wait, and the viewer drops the last.
  fixture.Press(Button::kDown);
  fixture.TickUntilRefreshing();
  for (int press = 0; press < 18; ++press) {
    fixture.Press(Button::kDown);
  }
  fixture.TickWhileBusy();
  fixture.Settle();
  EXPECT_EQ(fixture.LinesThatBegin("book: the viewer drops a press"),
            (std::vector<std::string>{"book: the viewer drops a press: 16 presses already wait"}));
  // The viewer went past 15 pages to the 16th, which it showed before it
  // handled the last press.
  EXPECT_EQ(fixture.Where(), "chapter 1 at 162+0");
  EXPECT_EQ(fixture.PagesSaid(), (std::vector<std::string>{"chapter 1 at 0+0", "chapter 1 at 9+0", "chapter 1 at 153+0",
                                                           "chapter 1 at 162+0"}));
}

TEST(BookViewer, HandlesEveryPressInTheMenuInOrderAndShowsTheMenuOnceAfterThem) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // Confirm, and Down twice before the menu is on the panel.
  fixture.Press(Button::kConfirm);
  fixture.Press(Button::kDown);
  fixture.Press(Button::kDown);
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->TheMenu().Mark(), 2U);
  EXPECT_EQ(fixture.LinesThatBegin("book: menu: "), (std::vector<std::string>{
                                                        "book: menu: Menu, 4 items, the mark on 1",
                                                        "book: menu: Menu, 4 items, the mark on 3",
                                                    }));
  // Back, then Down, closes the menu and shows the page after the one shown.
  fixture.Press(Button::kBack);
  fixture.Press(Button::kDown);
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
}

TEST(BookViewer, TurnsAPageOrOpensTheMenuWhereATouchLandsOnThePage) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.Touch(900, 100);  // The right of the page: the next page.
  // The finger slides to the left third, and to the middle, and lifts
  // there: only where it landed counts.
  fixture.Touch(100, 500, InputEventKind::kTouchMove);
  fixture.Touch(500, 500, InputEventKind::kTouchMove);
  fixture.Touch(500, 500, InputEventKind::kTouchLift);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  fixture.Touch(100, 500);  // The left third: the page before.
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  fixture.Touch(500, 900);  // The middle third across, but below the middle: the next page.
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  // The top left corner: on the top edge, a touch acts once the finger lifts.
  fixture.Touch(0, 0);
  fixture.Touch(0, 0, InputEventKind::kTouchLift);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  fixture.Touch(500, 500);  // The middle: the menu, drawn for touch.
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_TRUE(fixture.viewer->ShownMenuSpots().back);
}

TEST(BookViewer, OpensTheMenuOnceAFingerSwipesDownFromTheTopOfThePage) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // The finger lands on the top edge, on the right, where a touch shows the
  // next page, and slides down less than a swipe's length: nothing yet.
  const std::uint16_t top = bn::reader::kSwipeEdge / 2;
  fixture.Touch(900, top);
  fixture.Touch(910, top + (bn::reader::kSwipeLength / 2), InputEventKind::kTouchMove);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  // Once it has slid a swipe's length, the menu opens, drawn for touch,
  // before the finger lifts; its further moves and its lift do nothing more.
  fixture.Touch(920, top + bn::reader::kSwipeLength, InputEventKind::kTouchMove);
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  EXPECT_TRUE(fixture.viewer->ShownMenuSpots().back);
  fixture.Touch(500, 600, InputEventKind::kTouchMove);
  fixture.Touch(500, 600, InputEventKind::kTouchLift);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_TRUE(fixture.Said("book: a swipe down from 900/50 on the page: menu")) << fixture.AllLines();
}

TEST(BookViewer, TakesAFingerOnTheTopEdgeThatDoesNotSwipeDownAsATouchWhereItLanded) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // A tap on the top edge, on the right: the next page, once it lifts.
  fixture.Touch(900, 20);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  fixture.Touch(900, 20, InputEventKind::kTouchLift);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  // A finger that slides further across than down, from the left: the page
  // before, where it landed.
  fixture.Touch(100, 20);
  fixture.Touch(400, 20 + bn::reader::kSwipeLength, InputEventKind::kTouchMove);
  fixture.Touch(400, 20 + bn::reader::kSwipeLength, InputEventKind::kTouchLift);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  // A finger whose lift the panel never reported is a touch when the next
  // one lands: the next page, and then the menu from the middle.
  fixture.Touch(900, 20);
  fixture.Touch(500, 500);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_TRUE(fixture.viewer->MenuOpen());
}

TEST(BookViewer, DoesNothingWithASwipeThatReachesTheMenuThatASwipeBeforeItOpened) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // Two swipes down before the panel shows the menu: the second from the top
  // right, where Back stands in the menu's title bar.
  const auto swipe = [&fixture](std::uint16_t across) {
    const std::uint16_t top = 20;
    fixture.Touch(across, top);
    fixture.Touch(across, top + bn::reader::kSwipeLength, InputEventKind::kTouchMove);
    fixture.Touch(across, top + bn::reader::kSwipeLength, InputEventKind::kTouchLift);
  };
  swipe(500);
  swipe(990);
  fixture.Settle();
  // The first opened the menu, and the second leaves it open.
  ASSERT_TRUE(fixture.viewer->MenuOpen()) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  EXPECT_TRUE(fixture.Said("book: a swipe down from 500/20 on the page: menu")) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: a swipe down from 990/20 in the menu: nothing")) << fixture.AllLines();
  EXPECT_FALSE(fixture.Said("book: the menu is closed")) << fixture.AllLines();
}

TEST(BookViewer, DrawsTheMenuForATouchScreenOnlyOnceATouchHasCome) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_FALSE(fixture.viewer->ShownMenuSpots().back);
  // A touch on the first item opens its list, drawn with Back.
  fixture.TouchItem(0);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Font");
  EXPECT_TRUE(fixture.viewer->ShownMenuSpots().back);
}

TEST(BookViewer, ChoosesWhatATouchLandsOnInTheMenuThePanelShows) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // The middle of the page opens the menu.
  fixture.Touch(500, 500);
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  // A touch on the first item opens the list of fonts. A touch made at once
  // on the second row waits until the panel shows that list, and then lands
  // on its second item, which opens the list of typefaces.
  fixture.TouchItem(0);
  fixture.TouchItem(1);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Typeface");
  // Back, twice before the panel shows the first: up to the list of fonts,
  // and then up to the top.
  fixture.TouchBack();
  fixture.TouchBack();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  // Back from the top closes the menu and shows the page again.
  fixture.TouchBack();
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
}

TEST(BookViewer, HasNoWorkWaitingWhileAPressInTheMenuWaitsForThePanelToShowTheMenu) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // Confirm, and Down while the panel refreshes to show the menu. The press
  // waits for the panel to finish, and the turns until then have nothing to
  // do, so the loop pauses between them.
  fixture.Press(Button::kConfirm);
  fixture.TickUntilRefreshing();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  fixture.Press(Button::kDown);
  fixture.TickWhileBusy();
  EXPECT_FALSE(fixture.viewer->WorkWaiting());
  // Once the panel has finished with the menu, the press is work for the next
  // turn, which moves the mark.
  for (int turn = 0; turn < 1000 && (fixture.planes.Busy() || fixture.planes.Holding()); ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  EXPECT_EQ(fixture.viewer->TheMenu().Mark(), 0U);
  EXPECT_TRUE(fixture.viewer->WorkWaiting());
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->TheMenu().Mark(), 1U);
  EXPECT_EQ(fixture.LinesThatBegin("book: menu: "), (std::vector<std::string>{
                                                        "book: menu: Menu, 4 items, the mark on 1",
                                                        "book: menu: Menu, 4 items, the mark on 2",
                                                    }));
}

TEST(BookViewer, ShowsTheSkippedPageWhenAPressTheOtherWayCancelsTheImportOfTheChapterAfterIt) {
  Fixture fixture;
  // Chapters of a page each, the third not imported.
  fixture.EpubBook("book", "/books/book.epub", 3, 5, {0, 1});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");
  // Down, and Down again while the viewer looks for that page, so that the
  // viewer imports the third chapter.
  fixture.clock.step = 100'000;
  fixture.Press(Button::kDown);
  fixture.viewer->Tick();
  fixture.Press(Button::kDown);
  for (int turn = 0; turn < 1000 && fixture.viewer->ImportTitle().empty(); ++turn) {
    fixture.viewer->Tick();
  }
  ASSERT_TRUE(fixture.viewer->Importing()) << fixture.AllLines();
  // Up cancels the import, and the viewer shows the page gone past.
  fixture.Press(Button::kUp);
  fixture.clock.step = SteppingClock{}.step;
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->Importing());
  EXPECT_TRUE(fixture.Said("book: a press the other way cancels the chapter's import"));
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 0U);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
}

TEST(BookViewer, OpensTheMenuRequestedWhileABooksFirstPageIsPendingOnceThatPageIsShown) {
  Fixture fixture;
  fixture.Book("a", {Short(12)});
  fixture.Book("b", {Short(12)});
  fixture.Start();
  fixture.viewer->Tick();
  fixture.Press(Button::kConfirm);
  fixture.Settle();
  EXPECT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  const std::vector<std::string> lines = fixture.Lines();
  const auto page = std::find_if(lines.begin(), lines.end(),
                                 [](const std::string& line) { return line.starts_with("book: chapter 1 at 0+0"); });
  const auto menu = std::find(lines.begin(), lines.end(), "book: menu: Menu, 4 items, the mark on 1");
  ASSERT_NE(page, lines.end()) << fixture.AllLines();
  ASSERT_NE(menu, lines.end()) << fixture.AllLines();
  EXPECT_LT(page, menu);
  // When the menu closes, the viewer shows the page again with a fast refresh.
  fixture.Go(Button::kBack);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->Book(), 0U);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
}

TEST(BookViewer, DrawsAPictureAmongWordsAsTheMissingGlyphMark) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookText("xx"), BookPicture(), BookText("xx")};
  fixture.Book("book", {{.imported = true, .blocks = {block}}});
  fixture.Start();
  fixture.Settle();
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 5U);
  // The mark is 8 by 12 and advances the pen 10.
  EXPECT_EQ(glyphs[2].width, 8);
  EXPECT_EQ(glyphs[2].height, 12);
  EXPECT_EQ(glyphs[2].x, 24 + 30);
  EXPECT_EQ(glyphs[3].x, 24 + 30 + 10);
}

// The level of a test picture's pixel, one of four, and an 8-bit gray PNG of
// such pixels. Made at its own size in the panel's four levels, the picture
// comes out unchanged.
unsigned PictureLevel(std::uint32_t x, std::uint32_t y) { return (x + (2 * y)) % 4; }

std::vector<std::uint8_t> LevelsPng(std::uint32_t width, std::uint32_t height) {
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
int PictureTop(const Fixture& fixture, std::uint32_t left, std::uint32_t width, std::uint32_t height) {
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

// Whether the panel is white from `left` to `right` across and `top` to
// `bottom` down.
bool WhiteBetween(const Fixture& fixture, std::uint32_t left, std::uint32_t right, std::uint32_t top,
                  std::uint32_t bottom) {
  for (std::uint32_t y = top; y < bottom; ++y) {
    for (std::uint32_t x = left; x < right; ++x) {
      if (fixture.display.LevelAt(x, y) != 3) {
        return false;
      }
    }
  }
  return true;
}

TEST(BookViewer, DrawsABlockPictureInItsLineAtItsSizeAndAlignedAsTheBlockSpecifies) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(40, 30)}};
  const std::vector<BookChapter> chapters = {
      {.imported = true,
       .blocks = {BookParagraph("xx"), BookPictureBlock(0, 40, 30, Aligned(bn::epub::StyleAlign::kCenter)),
                  BookPictureBlock(0, 40, 30, Aligned(bn::epub::StyleAlign::kRight)), BookPictureBlock(0, 40, 30)}}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  fixture.Start();
  fixture.Settle();
  // The text is 192 wide from 24 in.
  const int centred = PictureTop(fixture, 24 + ((192 - 40) / 2), 40, 30);
  const int right = PictureTop(fixture, 24 + 192 - 40, 40, 30);
  const int left = PictureTop(fixture, 24, 40, 30);
  // Under the line of text, one under another, each line its picture's height.
  EXPECT_EQ(centred, 24 + 36) << fixture.AllLines();
  EXPECT_EQ(right, centred + 30);
  EXPECT_EQ(left, right + 30);
  // Nothing else beside them.
  EXPECT_TRUE(WhiteBetween(fixture, 0, 100, 60, 90));
  EXPECT_TRUE(WhiteBetween(fixture, 140, 240, 60, 90));
  EXPECT_TRUE(fixture.Said("book: the viewer reads its pictures from /books/book.epub")) << fixture.AllLines();
  // The viewer logs each once: it makes the first and finds the others made.
  const std::vector<std::string> said = fixture.LinesThatBegin("book: picture ");
  ASSERT_EQ(said.size(), 3U) << fixture.AllLines();
  EXPECT_EQ(said[0].rfind("book: picture 1 of 1, 40x30: made from a PNG, gray, read at 40x30 in ", 0), 0U) << said[0];
  EXPECT_EQ(said[1], "book: picture 1 of 1, 40x30: from the cache");
  EXPECT_EQ(said[2], "book: picture 1 of 1, 40x30: from the cache");
  EXPECT_TRUE(fixture.Said("book: 3 pictures on the page, ready in ")) << fixture.AllLines();
  // The menu's only book is this one, which the menu opens again.
  EXPECT_EQ(fixture.viewer->Books().size(), 1U);
  ASSERT_TRUE(fixture.Choose({"Books", "book"}));
  EXPECT_EQ(fixture.LinesThatBegin("book: book.epub: ").size(), 2U) << fixture.AllLines();
}

TEST(BookViewer, ScalesAPictureWiderThanThePageToThePageWidthAndShowsItFromTheCacheWhenItsPageReturns) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(400, 100)}};
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = {BookPictureBlock(0, 400, 100)}}, Short(1)};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  fixture.Start();
  fixture.Settle();
  std::vector<std::string> said = fixture.LinesThatBegin("book: picture ");
  ASSERT_EQ(said.size(), 1U) << fixture.AllLines();
  EXPECT_EQ(said[0].rfind("book: picture 1 of 1, 192x48: made from a PNG, gray, read at 400x100 in ", 0), 0U)
      << said[0];
  // Its box has ink in it, and none is outside it.
  EXPECT_FALSE(WhiteBetween(fixture, 24, 216, 24, 72));
  EXPECT_TRUE(WhiteBetween(fixture, 0, 24, 0, 400));
  EXPECT_TRUE(WhiteBetween(fixture, 216, 240, 0, 400));
  EXPECT_TRUE(WhiteBetween(fixture, 24, 216, 72, 400));
  // Down from the page, and back up to it.
  fixture.Go(Button::kDown);
  fixture.Go(Button::kUp);
  said = fixture.LinesThatBegin("book: picture ");
  ASSERT_EQ(said.size(), 2U) << fixture.AllLines();
  EXPECT_EQ(said[1], "book: picture 1 of 1, 192x48: from the cache");
  EXPECT_FALSE(WhiteBetween(fixture, 24, 216, 24, 72));
}

TEST(BookViewer, DrawsAPictureInATableCellNoWiderThanTheCellAndInItsOwnProportions) {
  Fixture fixture;
  // Two columns of 88 pixels, the second 103 in. The viewer makes a picture of
  // 400 by 100 at 88 by 22 in the second column, at the top of its row.
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(400, 100)}};
  const std::vector<BookChapter> chapters = {
      {.imported = true, .blocks = {BookParagraph("xx", InCell(0, 0)), BookPictureBlock(0, 400, 100, InCell(0, 1))}}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  fixture.Start();
  fixture.Settle();
  const std::vector<std::string> said = fixture.LinesThatBegin("book: picture ");
  ASSERT_EQ(said.size(), 1U) << fixture.AllLines();
  EXPECT_EQ(said[0].rfind("book: picture 1 of 1, 88x22: made from a PNG", 0), 0U) << said[0];
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{24, 39}));
  // Its box has ink in it, and none is beside its cell or below it.
  EXPECT_FALSE(WhiteBetween(fixture, 24 + 103, 24 + 103 + 88, 24, 46));
  EXPECT_TRUE(WhiteBetween(fixture, 55, 24 + 103, 24, 46));
  EXPECT_TRUE(WhiteBetween(fixture, 24 + 103 + 88, 240, 0, 400));
  EXPECT_TRUE(WhiteBetween(fixture, 24 + 103, 24 + 103 + 88, 46, 400));
}

TEST(BookViewer, ShowsThePageWithoutAPictureWhoseEpubItCannotFind) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(40, 30)}};
  const std::vector<BookChapter> chapters = {
      {.imported = true, .blocks = {BookPictureBlock(0, 40, 30), BookParagraph("xx")}}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  // The EPUB is removed once the viewer has listed the books, so the viewer
  // opens the bundle as it is.
  fixture.Start();
  ASSERT_EQ(fixture.storage.Remove("/books/book.epub"), bn::core::StorageStatus::kOk);
  fixture.Settle();
  const std::vector<std::string> said = fixture.LinesThatBegin("book: picture ");
  ASSERT_EQ(said.size(), 1U) << fixture.AllLines();
  EXPECT_EQ(said[0], "book: picture 1 of 1, 40x30: not shown, the viewer did not find its EPUB");
  EXPECT_TRUE(WhiteBetween(fixture, 24, 64, 24, 54));
  // The viewer shows the text after it, under where the picture would be.
  ASSERT_EQ(fixture.PagesSaid().size(), 1U);
  EXPECT_EQ(fixture.LeftsAt(24 + 30 + 26 - 15).size(), 2U) << fixture.AllLines();
}

TEST(BookViewer, AbandonsMakingAPagesPicturesForAPressAndMakesThemWhenThePageReturns) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(40, 30)}};
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = {BookPictureBlock(0, 40, 30)}}, Short(1)};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  fixture.Start();
  // Down before the first page has been shown: the viewer abandons that page
  // for the next one.
  fixture.Press(Button::kDown);
  fixture.Settle();
  EXPECT_EQ(fixture.PagesSaid(), std::vector<std::string>{"chapter 2 at 0+0"}) << fixture.AllLines();
  EXPECT_TRUE(fixture.LinesThatBegin("book: picture ").empty()) << fixture.AllLines();
  // The viewer kept none of the picture and makes it once Up shows its page.
  fixture.Go(Button::kUp);
  const std::vector<std::string> said = fixture.LinesThatBegin("book: picture ");
  ASSERT_EQ(said.size(), 1U) << fixture.AllLines();
  EXPECT_EQ(said[0].rfind("book: picture 1 of 1, 40x30: made from ", 0), 0U) << said[0];
  EXPECT_EQ(PictureTop(fixture, 24, 40, 30), 24);
}

TEST(BookViewer, SkipsAPendingPageWithoutShowingItWhenThePressAfterGoesTheSameWay) {
  Fixture fixture;
  // A page of nine lines, and after it a page that begins with a picture,
  // and another page.
  BookChapter chapter = Short(9);
  chapter.blocks.push_back(BookPictureBlock(0, 40, 30));
  for (int block = 0; block < 16; ++block) {
    chapter.blocks.push_back(BookParagraph("xx"));
  }
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(40, 30)}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, {chapter}));
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");
  // Down, and Down again while the viewer looks for that page.
  fixture.clock.step = 30000;
  fixture.Press(Button::kDown);
  fixture.viewer->Tick();
  fixture.Press(Button::kDown);
  fixture.clock.step = 10;
  fixture.Settle();
  // The viewer laid out the page with the picture, to find where the next page
  // begins, and did not show it, so it did not make its picture.
  ASSERT_EQ(fixture.PagesSaid().size(), 2U) << fixture.AllLines();
  EXPECT_NE(fixture.PagesSaid()[1], "chapter 1 at 9+0");
  EXPECT_TRUE(fixture.LinesThatBegin("book: picture ").empty()) << fixture.AllLines();
  // It is the page above the one shown, and the viewer makes its picture when
  // Up returns to it.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.LinesThatBegin("book: picture ").size(), 1U) << fixture.AllLines();
}

TEST(BookViewer, CountsAPictureWhoseSizeTheChapterDoesNotKnowAsNotPlaced) {
  Fixture fixture;
  BookBlock unknown;
  unknown.kind = bn::epub::SegmentBlockKind::kPicture;
  unknown.pieces.push_back(BookPicture());
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = {unknown, BookParagraph("After it.")}}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), {}, chapters));
  fixture.Start();
  fixture.Settle();
  EXPECT_TRUE(fixture.LinesThatBegin("book: picture ").empty()) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: of that page, 1 picture not placed")) << fixture.AllLines();
}

TEST(BookViewer, ReleasesTheFacesHeldWhenAPageBeginsWithMoreThanItKeeps) {
  Fixture fixture;
  // A page in the serif's four styles at both sizes: eight faces and the
  // two fallback faces. The page after it is plain.
  BookBlock large;
  BookBlock small;
  small.style.has = bn::epub::kBlockSize;
  small.style.size = 667;
  for (std::uint16_t bits = 0; bits < 4; ++bits) {
    large.pieces.push_back(BookStyle(RunOf(bits)));
    large.pieces.push_back(BookText("x "));
    small.pieces.push_back(BookStyle(RunOf(bits)));
    small.pieces.push_back(BookText("x "));
  }
  fixture.Book("book", {{.imported = true, .blocks = {large, small}}, Short(1)});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 8U);
  EXPECT_TRUE(fixture.Said("book: 10 faces held"));
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_TRUE(fixture.Said("book: 2 faces held"));
  // Back to the page of many faces: the viewer holds them again and draws the
  // page as it was.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 8U);
  EXPECT_EQ(fixture.viewer->Setting().RunsNotHeld(), 0U);
  EXPECT_EQ(fixture.viewer->Setting().RunsGivenUp(), 0U);
}

TEST(BookViewer, SetsARunInItsBlocksOwnFaceWhereThereIsNoRoomForTheRunsFace) {
  Fixture fixture;
  // Room for the table of faces, the serif at 30 and its fallback, and not
  // for the italic as well.
  BookBlock block;
  block.pieces = {BookText("x "), BookStyle(RunOf(bn::epub::kTextItalic)), BookText("x")};
  fixture.Book("book", {{.imported = true, .blocks = {block}}});
  // The whole image is 14 faces, so this many pages hold three faces, not four.
  fixture.pages = (fixture.image.size() * 7 / 28 / Fixture::kPageBytes) + 1;
  fixture.Start();
  ASSERT_EQ(fixture.viewer->CurrentState(), State::kReady);
  fixture.Settle();
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 2U);
  EXPECT_GT(fixture.viewer->Setting().RunsNotHeld(), 0U);
  EXPECT_EQ(glyphs[1].width, WidthIn(kRegular, 30));
}

TEST(BookViewer, WorksASliceAtATimeHoweverLongABlockIs) {
  Fixture fixture;
  // The longest block a segment allows, less the line end it leaves room for.
  std::string text;
  for (std::uint32_t word = 0; word < (bn::epub::kSegmentMostBlockCharacters - 1) / 5; ++word) {
    text += "xxxx ";
  }
  fixture.Book("book", {{.imported = true, .blocks = {BookParagraph(text)}}});
  fixture.clock.step = 500;
  fixture.Start();
  // No turn takes much longer than a slice by the clock, which advances only
  // when it is read.
  std::uint64_t longest = 0;
  for (int turn = 0; turn < 100000 && fixture.viewer->Shown() == 0; ++turn) {
    fixture.display.busy = false;
    const std::uint64_t before = fixture.clock.now;
    fixture.viewer->Tick();
    longest = std::max(longest, fixture.clock.now - before);
  }
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_LT(longest, BookViewer::kSliceUs + 5000);
  // The page far down the block: the last, filled up from the chapter's end.
  fixture.Go(Button::kRight);
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->Lines().size(), 9U);
}

TEST(BookViewer, LaysOutThePageAfterAheadInTurnsShorterThanASlice) {
  Fixture fixture;
  // The longest block a segment allows, less the line end it leaves room for.
  std::string text;
  for (std::uint32_t word = 0; word < (bn::epub::kSegmentMostBlockCharacters - 1) / 5; ++word) {
    text += "xxxx ";
  }
  fixture.Book("book", {{.imported = true, .blocks = {BookParagraph(text)}}});
  fixture.clock.step = 500;
  fixture.Start();
  fixture.Settle();
  // Far down the block, where the pager lays out the page after from the
  // block's start.
  for (int page = 0; page < 5; ++page) {
    fixture.Go(Button::kDown);
  }
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  ASSERT_EQ(fixture.viewer->Shown(), 7U);
  // A press waits behind a turn of that work for no longer than kAheadSliceUs
  // and a step of the pager.
  std::uint64_t longest = 0;
  int turns = 0;
  for (; turns < 100000 && fixture.viewer->WorkWaiting(); ++turns) {
    fixture.display.busy = false;
    const std::uint64_t before = fixture.clock.now;
    fixture.viewer->Tick();
    longest = std::max(longest, fixture.clock.now - before);
  }
  EXPECT_GT(turns, 10);
  EXPECT_LT(longest, BookViewer::kAheadSliceUs + 5000);
  // And the page it laid out is the page that Down shows.
  fixture.clock.step = 10;
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->Shown(), 8U);
  const std::vector<std::string> pages = fixture.LinesThatBegin("book: chapter ");
  ASSERT_FALSE(pages.empty());
  EXPECT_NE(pages.back().find(" (laid out ahead in "), std::string::npos) << pages.back();
}

TEST(BookViewer, SleepsOnceThePendingPageIsShown) {
  Fixture fixture;
  fixture.Book("book", {Short(1)});
  fixture.Start();
  fixture.viewer->Sleep();
  EXPECT_FALSE(fixture.viewer->Resting());
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kAsleep);
  EXPECT_TRUE(fixture.viewer->Resting());
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
}

TEST(BookViewer, FailsOnAFontsImageItCannotUseAndOnAPanelThatDoesNotStart) {
  Fixture bad;
  bad.Book("book", {Short(1)});
  bad.image.assign(64, 0);
  bad.Start();
  EXPECT_EQ(bad.viewer->CurrentState(), State::kFailed);
  EXPECT_TRUE(bad.Said("book: the fonts image is not valid"));
  EXPECT_TRUE(bad.viewer->Resting());

  // An image with nothing to read in.
  Fixture mono;
  mono.Book("book", {Short(1)});
  mono.image = bn::test::FontImageBytes({TestFace(kMono, kRegular, 30)});
  mono.Start();
  EXPECT_EQ(mono.viewer->CurrentState(), State::kFailed);
  EXPECT_TRUE(mono.Said("book: the fonts image has no regular serif or sans face."));

  Fixture absent;
  absent.Book("book", {Short(1)});
  absent.display.present = false;
  absent.Start();
  EXPECT_EQ(absent.viewer->CurrentState(), State::kFailed);
  EXPECT_TRUE(absent.viewer->Resting());
}

TEST(BookViewer, LaysOutTextInTheSansWhereTheImageHasNoSerif) {
  Fixture fixture;
  fixture.Book("book", {Short(1)});
  fixture.image = bn::test::FontImageBytes({TestFace(kSans, kRegular, 20)});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Role(), bn::draw::FaceRole::kSans);
  EXPECT_EQ(fixture.viewer->Size(), 20);
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 2U) << fixture.AllLines();
  // There is no other size, and choosing the serif leaves the sans.
  ASSERT_TRUE(fixture.Choose({"Font", "Size"}));
  // The menu marks the serif as not available, and choosing it does nothing.
  ASSERT_TRUE(fixture.Choose({"Font", "Typeface", "Serif (not available)"}));
  EXPECT_TRUE(fixture.Said("book: the fonts image has no serif"));
  EXPECT_EQ(fixture.viewer->Role(), bn::draw::FaceRole::kSans);
  EXPECT_EQ(fixture.viewer->Size(), 20);
  // Nothing changed, so the viewer does not log again how the book is read.
  EXPECT_EQ(fixture.LinesThatBegin("book: laid out in the ").size(), 0U) << fixture.AllLines();
}

// A chapter long enough that the viewer has read none of the chapter after it
// when it shows this chapter's first page.
BookChapter LongChapter() {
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

TEST(BookViewer, KeepsThePageShownWhenTheCardFailsToReadAnother) {
  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  // The card now reads nothing, so the viewer can open no other chapter.
  fixture.storage.failReads = true;
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kReady);
  EXPECT_TRUE(fixture.Said("could not")) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: the viewer could not read the card: it keeps the page shown")) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  // The viewer cannot lay out the page far down the first chapter either, and
  // there is no chapter before it to show in its place.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  fixture.storage.failReads = false;
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
}

TEST(BookViewer, KeepsThePageShownWithoutItsNumberWhenTheCardFailsToReadItAgain) {
  // Long chapters, so that laying the first page out again, after the count
  // read the chapter to its end, reads the card.
  Fixture fixture;
  fixture.pageLines = true;
  fixture.drawAhead = true;
  fixture.image = ImageWithDigits();
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  fixture.TickUntilShown();
  EXPECT_TRUE(fixture.LeftsAt(kFootTop).empty());
  // The card fails every read once the count is done, as the viewer begins
  // laying out the page shown again.
  for (int turn = 0; turn < 200000 && !fixture.Said("book: chapter 1: the page shown again"); ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_TRUE(fixture.Said("book: chapter 1: the page shown again, with its number")) << fixture.AllLines();
  fixture.storage.failReads = true;
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("book: the viewer could not read the card: the page shown stays, without its number"))
      << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kReady);
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  // The page after, once the card reads again, has its number.
  fixture.storage.failReads = false;
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_NE(fixture.viewer->First(), ChapterPlace{});
  EXPECT_FALSE(fixture.LeftsAt(kFootTop).empty());
}

TEST(BookViewer, ShowsTheRequestedChapterWhenTheCardFailsOneReadOnTheWay) {
  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  // The card fails the next read, and no other.
  fixture.storage.failReadAfter = 0;
  fixture.Go(Button::kRight);
  ASSERT_EQ(fixture.storage.failReadAfter, -1);
  EXPECT_TRUE(fixture.Said("book: the viewer could not read the card: it searches for the page once more"))
      << fixture.AllLines();
  // The second chapter, not the third: the viewer skips no chapter because
  // the card failed to read it.
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 2 at 0+0");
}

TEST(BookViewer, KeepsThePageAndItsPlaceWhenTheCardFailsTwiceOnTheWayToAnother) {
  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  const std::string where = fixture.Where();
  ASSERT_NE(where, "chapter 1 at 0+0");
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  ASSERT_EQ(fixture.LeftAt("book"), where);
  const std::size_t shown = fixture.viewer->Shown();
  // The card fails the next two reads: the search, and the second attempt.
  fixture.storage.failReadAfter = 0;
  fixture.storage.failReadCount = 2;
  fixture.Go(Button::kRight);
  ASSERT_EQ(fixture.storage.failReadAfter, -1);
  EXPECT_TRUE(fixture.Said("book: the viewer could not read the card: it keeps the page shown")) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), where);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.viewer->Shown(), shown);
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  EXPECT_EQ(fixture.LeftAt("book"), where);
  // The card reads again, and the same press shows the chapter.
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
}

TEST(BookViewer, ShowsANoteWhenTheCardFailsWhileThePageIsLaidOutAgainAfterTheMenu) {
  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  const std::string where = fixture.Where();
  ASSERT_NE(where, "chapter 1 at 0+0");
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  ASSERT_EQ(fixture.LeftAt("book"), where);
  // The reader chooses another size, so the viewer lays the page out again
  // when the menu closes. The panel shows the menu then, and the card reads
  // nothing.
  fixture.storage.failReads = true;
  ASSERT_TRUE(fixture.Choose({"Font", "Size", "20 px"}));
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_TRUE(fixture.Said("book: the viewer could not read the card: it searches for the page once more"))
      << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->HasPage());
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kBookNotOpened);
  EXPECT_EQ(fixture.viewer->WhyNotOpened(), BookViewer::NotOpened::kPageNotRead);
  EXPECT_EQ(fixture.viewer->NoteTitle(), "This page cannot be shown");
  EXPECT_EQ(fixture.viewer->NoteText(),
            "The device could not read the book from the memory card. Open and close the menu to try again.");
  // The place saved stays.
  fixture.storage.failReads = false;
  EXPECT_EQ(fixture.LeftAt("book"), where);
  // The card reads again, and closing the menu on the note opens the book
  // where it was left: in the new size, at the line that holds the place.
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+80");
}

TEST(BookViewer, OpensTheBookAgainWhereItWasLeftFromACardTakenOutAndPutBack) {
  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  const std::string where = fixture.Where();
  ASSERT_NE(where, "chapter 1 at 0+0");
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  ASSERT_EQ(fixture.LeftAt("book"), where);
  // The card is out when the menu closes on a new size, so the viewer cannot
  // lay the page out again.
  fixture.storage.TakeOut();
  ASSERT_TRUE(fixture.Choose({"Font", "Size", "20 px"}));
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kBookNotOpened);
  EXPECT_EQ(fixture.viewer->WhyNotOpened(), BookViewer::NotOpened::kPageNotRead);
  // Someone puts the card back. Closing the menu on the note finds the card,
  // and opens the book where it was left, in the new size.
  fixture.storage.PutBack();
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+80");
}

// Opens a book that was left in its second chapter, once for each read that
// opening it makes, with the card failing `count` reads from that one. After
// each, `opened` checks the viewer, which is given how many reads succeeded
// first. Returns how many times the card failed a read.
template <typename Opened>
std::size_t FailEachReadOfOpeningABook(int count, Opened opened) {
  std::size_t failed = 0;
  for (int after = 0; after < 1000; ++after) {
    Fixture fixture;
    fixture.Book("book", {LongChapter(), LongChapter(), LongChapter()});
    fixture.Start();
    fixture.Settle();
    fixture.Go(Button::kRight);
    fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
    EXPECT_EQ(fixture.LeftAt("book"), "chapter 2 at 0+0");
    // A new start over the same card.
    fixture.viewer.reset();
    fixture.sink.received.clear();
    fixture.storage.failReadAfter = after;
    fixture.storage.failReadCount = count;
    fixture.Start();
    fixture.Settle();
    const bool read = fixture.storage.readsFailed == 0;
    // The card reads everything from here on.
    fixture.storage.failReadAfter = -1;
    fixture.storage.failReadCount = 1;
    if (read) {
      // Opening the book made no more reads than succeeded.
      EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
      return failed;
    }
    ++failed;
    opened(fixture, after);
  }
  ADD_FAILURE() << "the book never opened without a failed read";
  return failed;
}

TEST(BookViewer, OpensABookWhereItWasLeftWhenTheCardFailsOneRead) {
  std::size_t notOpened = 0;
  const std::size_t failed = FailEachReadOfOpeningABook(1, [&notOpened](Fixture& fixture, int after) {
    if (fixture.viewer->HasPage()) {
      EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << "after " << after << " reads\n" << fixture.AllLines();
    } else {
      ++notOpened;
    }
    // Whatever the viewer shows, the place saved stays.
    fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
    EXPECT_EQ(fixture.LeftAt("book"), "chapter 2 at 0+0") << "after " << after << " reads\n" << fixture.AllLines();
  });
  // The place's file, the chapter's record, the chapter's segment, and the
  // blocks of its page, at the least.
  EXPECT_GE(failed, 4U);
  EXPECT_LT(notOpened, failed);
}

TEST(BookViewer, SavesNoPlaceOverOneThatTheCardFailedToRead) {
  std::size_t fromStart = 0;
  FailEachReadOfOpeningABook(2, [&fromStart](Fixture& fixture, int after) {
    fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
    EXPECT_EQ(fixture.LeftAt("book"), "chapter 2 at 0+0") << "after " << after << " reads\n" << fixture.AllLines();
    if (!fixture.Said("book: the shelf could not read where it was left")) {
      return;
    }
    // The viewer opened the book at its start, and saved no place for that
    // page. It saves the place of a page that the reader turns to.
    ++fromStart;
    EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0") << "after " << after << " reads\n" << fixture.AllLines();
    fixture.Go(Button::kDown);
    const std::string where = fixture.Where();
    EXPECT_NE(where, "chapter 1 at 0+0");
    fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
    EXPECT_EQ(fixture.LeftAt("book"), where) << "after " << after << " reads\n" << fixture.AllLines();
  });
  EXPECT_GE(fromStart, 1U);
}

TEST(BookViewer, GoesThroughSomePagesOfEachBookByItselfOnATour) {
  Fixture fixture;
  fixture.Book("a", {Short(30), Short(30)});
  fixture.Book("b", {Short(2)});
  fixture.tour = true;
  fixture.Start();
  fixture.Settle();
  EXPECT_TRUE(fixture.viewer->TourDone());
  EXPECT_EQ(fixture.LinesThatBegin("book: the tour is done.").size(), 1U);
  // Six pages forward and two back in the first book, as they were shown. In
  // the second book, which has one page, only that page, because the other
  // pages that the tour requested there do not exist.
  EXPECT_EQ(fixture.PagesSaid(),
            (std::vector<std::string>{"chapter 1 at 0+0", "chapter 1 at 9+0", "chapter 1 at 18+0", "chapter 1 at 27+0",
                                      "chapter 2 at 0+0", "chapter 2 at 9+0", "chapter 2 at 0+0", "chapter 1 at 27+0",
                                      "chapter 1 at 0+0"}));
  // The buttons and the menu then work as usual.
  ASSERT_TRUE(fixture.Choose({"Books", "a"}));
  EXPECT_EQ(fixture.viewer->Book(), 0U);
}

TEST(BookViewer, SortsTheBooksByNameInWhicheverOrderTheCardListsThem) {
  Fixture fixture;
  fixture.Book("b", {Short(1)});
  fixture.Book("c", {Short(1)});
  fixture.Book("a", {Short(1)});
  fixture.storage.listBackwards = true;
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Books(), (std::vector<std::string>{"a.epub", "b.epub", "c.epub"}));
  EXPECT_TRUE(fixture.Said("book: a.epub: 1 chapter"));
}

TEST(BookViewer, ShowsTheMenuAsASeparatePageAndThePageAgainWhenTheMenuCloses) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
  const std::size_t glyphs = fixture.viewer->Glyphs().size();

  // The top list: its title and one item to a line, shown with a fast refresh.
  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  ASSERT_EQ(fixture.viewer->ShownMenuCount(), 4U);
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(0), "Font: serif, 30 px");
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(1), "Alignment: left");
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(2), "Sleep screen: the cover");
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(3), "Books");
  EXPECT_TRUE(fixture.Said("book: menu: Menu, 4 items, the mark on 1"));
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kFast);
  // The panel shows its title and items, and not the page's text: five lines of
  // glyphs, the title's the highest and each item's further in.
  const std::span<const BookViewer::Placed> menu = fixture.viewer->Glyphs();
  ASSERT_FALSE(menu.empty());
  std::vector<int> tops;
  for (const BookViewer::Placed& glyph : menu) {
    if (glyph.height == HeightIn(kSerif, 30)) {
      tops.push_back(glyph.y);
    }
  }
  std::sort(tops.begin(), tops.end());
  tops.erase(std::unique(tops.begin(), tops.end()), tops.end());
  EXPECT_EQ(tops.size(), 5U);

  // Down moves the mark, and the viewer shows the menu again with the mark
  // there. A list inside opens at the option in force, and back leaves it.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->TheMenu().Mark(), 1U);
  EXPECT_TRUE(fixture.Said("book: menu: Menu, 4 items, the mark on 2"));
  fixture.Go(Button::kConfirm);
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Alignment");
  EXPECT_EQ(fixture.viewer->TheMenu().Mark(), 0U);
  fixture.Go(Button::kLeft);
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  EXPECT_EQ(fixture.viewer->Shown(), 2U);

  // Closing the menu from the top list shows the page shown before it,
  // unchanged, again with a fast refresh.
  fixture.Go(Button::kBack);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_TRUE(fixture.Said("book: the menu is closed"));
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.viewer->Glyphs().size(), glyphs);
  EXPECT_EQ(fixture.viewer->Shown(), 3U);
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kFast);
  // And the buttons act on the page again.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 18+0");
}

TEST(BookViewer, NamesEachBookInTheBooksListWithoutTheEndingOfItsFile) {
  Fixture fixture;
  fixture.Book("alice", {Short(1)});
  fixture.Book("plain", {Short(1)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kUp);  // Books.
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Books");
  ASSERT_EQ(fixture.viewer->ShownMenuCount(), 2U);
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(0), "alice");
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(1), "plain");
  // The second book still opens when it is chosen.
  fixture.Go(Button::kDown);
  fixture.Go(Button::kConfirm);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Book(), 1U);
}

TEST(BookViewer, ShowsAListLongerThanThePageAPageOfItsItemsAtATime) {
  Fixture fixture;
  for (int book = 0; book < 40; ++book) {
    fixture.Book("book-" + std::to_string(100 + book), {Short(1)});
  }
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kUp);  // Books.
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Books");
  ASSERT_EQ(fixture.viewer->ShownMenuCount(), 40U);
  EXPECT_EQ(fixture.viewer->TheMenu().Mark(), 0U);  // The book open.
  // Fewer lines than forty, the first page of them: the title's line and as
  // many names as there is room for, each of eight letters.
  const std::span<const BookViewer::Placed> shown = fixture.viewer->Glyphs();
  std::vector<int> tops;
  for (const BookViewer::Placed& glyph : shown) {
    if (glyph.height == HeightIn(kSerif, 30)) {
      tops.push_back(glyph.y);
    }
  }
  std::sort(tops.begin(), tops.end());
  tops.erase(std::unique(tops.begin(), tops.end()), tops.end());
  ASSERT_GT(tops.size(), 2U);
  EXPECT_LT(tops.size(), 41U);
  // Up, around to the last book, shows the last page of them.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->TheMenu().Mark(), 39U);
  EXPECT_TRUE(fixture.Said("book: menu: Books, 40 items, the mark on 40"));
  EXPECT_EQ(fixture.viewer->TheMenu().FirstShown(tops.size() - 1), 39U - (39U % (tops.size() - 1)));
  // Choosing the last book opens it and closes the menu.
  fixture.Go(Button::kConfirm);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->Book(), 39U);
}

TEST(BookViewer, IgnoresAReleasedOrHeldButtonAndBackOnAPage) {
  Fixture fixture;
  fixture.Book("a", {Short(1)});
  fixture.Book("b", {Short(1)});
  fixture.Start();
  fixture.Settle();
  // The person releases a button that was held down before the viewer started.
  fixture.Send(Button::kConfirm, InputEventKind::kRelease);
  fixture.Send(Button::kDown, InputEventKind::kHold);
  fixture.Settle();
  // And back on a page has nowhere to go back to.
  fixture.Go(Button::kBack);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->Book(), 0U);
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 1U);
}

TEST(BookViewer, ReleasesTheFacesOfThePreviousSize) {
  Fixture fixture;
  fixture.Book("book", {Short(1)});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Font", "Size", "20 px"}));
  ASSERT_EQ(fixture.viewer->Size(), 20);
  ASSERT_EQ(fixture.viewer->Glyphs().size(), 2U);
  // At the first size, the serif and the fallback face. At the other, those and
  // the bold in which the viewer drew the menu's title there, and no face of
  // the size left behind. The viewer logs the faces held when they change.
  std::vector<std::string> held;
  for (const std::string& line : fixture.LinesThatBegin("book: ")) {
    if (line.find(" held, ") != std::string::npos) {
      held.push_back(line.substr(0, line.find(" held, ")));
    }
  }
  EXPECT_EQ(held, (std::vector<std::string>{"book: 2 faces", "book: 3 faces"}));
}

TEST(BookViewer, FindsThePageAboveAfterASizeChangeWithNothingKeptFromThePreviousSize) {
  Fixture fixture;
  // Ten paragraphs of one line each, each followed by space of twice the
  // reader's size, and then one of 150 words, which is more than a page at
  // either size. At 30 a short paragraph is a line of 36 with 60 after it, four
  // to a page.
  BlockStyle style;
  style.has = bn::epub::kBlockSpaceAfter;
  style.spaceAfter = Ems(128);
  ASSERT_LE(60, kMostSpace);
  BookChapter chapter;
  for (int i = 0; i < 10; ++i) {
    chapter.blocks.push_back(BookParagraph("xx", style));
  }
  std::string text;
  for (int word = 0; word < 150; ++word) {
    text += "xx ";
  }
  text.pop_back();
  chapter.blocks.push_back(BookParagraph(text));
  fixture.Book("book", {chapter});
  fixture.Start();
  fixture.Settle();
  // The third page holds the last two short paragraphs and four lines of the
  // long one, five words each. The fourth page begins with its fifth line.
  fixture.Go(Button::kDown);
  fixture.Go(Button::kDown);
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 10+60");
  // At 20, seven words to a line, the line that holds that place is the third.
  ASSERT_TRUE(fixture.Choose({"Font", "Size", "20 px"}));
  ASSERT_EQ(fixture.viewer->Size(), 20);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 10+42");
  // The page above it: the long paragraph's first two lines, 48 of the 352
  // pixels, and as many of the short paragraphs as the rest holds at 24 with 40
  // after each, which is four. With their spacing at 30 it would be three.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 6+0");
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 36U);
  for (std::size_t block = 0; block < 5; ++block) {
    EXPECT_EQ(glyphs[block * 2].y - glyphs[0].y, static_cast<int>(block) * 64) << block;
  }
}

TEST(BookViewer, BeginsThePageAfterASizeChangeAboveItsPlaceWhereThatLineIsKeptWithTheLinesBefore) {
  Fixture fixture;
  // A block that requests to be kept together, of 56 words. At 30 it is twelve
  // lines of five words, more than a page holds, so the second page begins
  // part of the way down it. At 20 it is eight lines of seven words, which
  // a page holds: the page about that place is the whole block.
  BlockStyle style;
  style.has = bn::epub::kBlockBreaking;
  style.breaking = bn::epub::kBreakKeepTogether;
  std::string text;
  for (int word = 0; word < 56; ++word) {
    text += "xx ";
  }
  text.pop_back();
  fixture.Book("book", {{.imported = true, .blocks = {BookParagraph(text, style)}}});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+135");
  ASSERT_TRUE(fixture.Choose({"Font", "Size", "20 px"}));
  ASSERT_EQ(fixture.viewer->Size(), 20);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 112U);
}

TEST(BookViewer, TurnsPagesInTheOpenChapterWithoutOpeningItAgain) {
  Fixture fixture;
  fixture.Book("book", {Short(600)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
  // The viewer opens a chapter by its directory, which is the last page of its
  // segment, and here of the file. The viewer reads it for the first page, and
  // nothing that turns a page near the chapter's start reads it.
  const std::vector<bn::test::FakeStorage::ReadCall>& reads = fixture.storage.reads;
  const std::size_t lastPage =
      fixture.storage.entries.at(Fixture::BundleOf("book")).data.size() - bn::epub::kBundlePageBytes;
  const auto reachesIt = [lastPage](const bn::test::FakeStorage::ReadCall& read) {
    return read.offset + read.size > lastPage;
  };
  ASSERT_TRUE(std::any_of(reads.begin(), reads.end(), reachesIt));
  const auto before = static_cast<std::ptrdiff_t>(reads.size());
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 18+0");
  fixture.Go(Button::kUp);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_GT(reads.size(), static_cast<std::size_t>(before));
  EXPECT_TRUE(std::none_of(reads.begin() + before, reads.end(), reachesIt));
}

// ---- Drop caps ----

// The test faces, with outlines for the serif in regular: a W, a box 100
// to 600 units across and 700 high, of 1,000 to the em; and a Q, the same
// box with a tail that reaches 400 units below the baseline.
std::vector<std::uint8_t> ImageWithAW() {
  bn::test::ImageOutlines serif;
  serif.role = kSerif;
  serif.style = kRegular;
  serif.glyphs['W'] = {.advance = 700, .bytes = bn::test::OutlineOf({bn::test::BoxContour(100, 0, 600, 700)})};
  serif.glyphs['Q'] = {.advance = 700, .bytes = bn::test::OutlineOf({bn::test::BoxContour(100, -400, 600, 700)})};
  return bn::test::WithOutlines(bn::test::FontImageBytes(TestFaces()), {serif});
}

// A paragraph whose first character, a W three times the size of its text, is a
// drop cap, followed by words of two x. `capital` names another character of
// the image to use in the W's place.
BookBlock DroppingAW(std::size_t words, BlockStyle style = {}, char capital = 'W') {
  style.has = static_cast<std::uint16_t>(style.has | bn::epub::kBlockBreaking);
  style.breaking = static_cast<std::uint16_t>(style.breaking | (1U << bn::epub::kBreakDroppedShift));
  RunStyle large;
  large.size = 3000;
  std::string text;
  for (std::size_t i = 0; i < words; ++i) {
    text += i == 0 ? "xx" : " xx";
  }
  BookBlock block;
  block.style = style;
  block.pieces = {BookStyle(large), BookText(std::string(1, capital)), BookStyle(RunStyle{}), BookText(text)};
  return block;
}

// What the W measures beside two lines of the serif at 30, 36 pixels apart, at
// the size whose capitals are as high as a line plus the text's capitals, 21
// pixels.
struct ExpectedW {
  bn::draw::LetterMeasures measures;
  int width = 0;  // How much narrower the lines beside it are.
};

ExpectedW WBesideTwoLines(const std::vector<std::uint8_t>& image, std::uint32_t capital = 'W') {
  bn::draw::FontImage fonts;
  EXPECT_EQ(fonts.Open(std::span<const std::uint8_t>(image)), bn::draw::FontStatus::kOk);
  const bn::draw::OutlineFace face = fonts.FindOutlines(bn::draw::FaceRole::kSerif, kRegular);
  bn::draw::OutlineGlyph glyph;
  EXPECT_TRUE(face.Find(capital, glyph));
  const bn::draw::Fixed size = bn::draw::LetterPainter::SizeForCapitals(face, (36 * 64) + (21 * 64));
  ExpectedW expected;
  EXPECT_EQ(bn::draw::LetterPainter::Measure(glyph, face.Units(), size, expected.measures),
            bn::draw::LetterStatus::kOk);
  // Its ink, plus a third of the size at which the text is laid out.
  expected.width = expected.measures.width + 10;
  return expected;
}

const BookViewer::Placed* OwnPicture(const BookViewer& viewer) {
  for (const BookViewer::Placed& placed : viewer.Glyphs()) {
    if (placed.own) {
      return &placed;
    }
  }
  return nullptr;
}

TEST(BookViewer, DrawsADropCapBesideItsLinesAndBeginsThemAfterIt) {
  Fixture fixture;
  fixture.image = ImageWithAW();
  const ExpectedW w = WBesideTwoLines(fixture.image);
  ASSERT_GT(w.measures.width, 0);
  fixture.Book("book", {{.imported = true, .blocks = {DroppingAW(12)}}});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);

  // Its ink begins at the margin, and it stands on the second line's baseline:
  // 26 pixels down for the first line's, and 36 more.
  const BookViewer::Placed* letter = OwnPicture(*fixture.viewer);
  ASSERT_NE(letter, nullptr);
  EXPECT_EQ(letter->x, kMargin);
  EXPECT_EQ(letter->width, w.measures.width);
  EXPECT_EQ(letter->height, w.measures.height);
  EXPECT_EQ(letter->y, kMargin + 26 + 36 - w.measures.top);
  // The two lines beside it begin after it, the first with the words and
  // not the W, and the third at the margin.
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)).front(), kMargin + w.width);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)).front(), kMargin + w.width);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(2)).front(), kMargin);
  EXPECT_TRUE(fixture.Said("book: a drop cap beside 2 lines, " + std::to_string(w.measures.width) + " pixels across"));
  // And on the panel: full ink in the middle of it.
  EXPECT_EQ(fixture.display.LevelAt(static_cast<std::size_t>(letter->x + (letter->width / 2)),
                                    static_cast<std::size_t>(letter->y + (letter->height / 2))),
            0);
}

TEST(BookViewer, BeginsOneMoreLineAfterADropCapWhoseTailReachesIntoIt) {
  Fixture fixture;
  fixture.image = ImageWithAW();
  // A Q as large as a capital beside two lines, with a tail that reaches
  // into the third line and not into the fourth.
  const ExpectedW q = WBesideTwoLines(fixture.image, 'Q');
  const int tail = q.measures.height - q.measures.top;
  ASSERT_GT(tail, 36 - 26) << "the tail ends above the third line's text";
  ASSERT_LE(tail, 36);
  fixture.Book("book", {{.imported = true, .blocks = {DroppingAW(24, {}, 'Q')}}});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);

  // The capital stands on the second line's baseline, as a capital with no
  // tail does, and its tail hangs below that baseline.
  const BookViewer::Placed* letter = OwnPicture(*fixture.viewer);
  ASSERT_NE(letter, nullptr);
  EXPECT_EQ(letter->x, kMargin);
  EXPECT_EQ(letter->height, q.measures.height);
  EXPECT_EQ(letter->y, kMargin + 26 + 36 - q.measures.top);
  // Three lines begin after the capital, and the fourth begins at the margin.
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)).front(), kMargin + q.width);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)).front(), kMargin + q.width);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(2)).front(), kMargin + q.width);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(3)).front(), kMargin);
  // No glyph of the text lies over the capital's picture.
  for (const BookViewer::Placed& placed : fixture.viewer->Glyphs()) {
    if (!placed.own) {
      EXPECT_FALSE(placed.x < letter->x + letter->width && placed.y < letter->y + letter->height &&
                   placed.y + placed.height > letter->y)
          << placed.x << ", " << placed.y;
    }
  }
  EXPECT_TRUE(fixture.Said("book: a drop cap beside 3 lines, "));
}

TEST(BookViewer, BeginsTheFirstLineBesideADropCapWithoutItsIndent) {
  Fixture fixture;
  fixture.image = ImageWithAW();
  const ExpectedW w = WBesideTwoLines(fixture.image);
  // A first line indented by half the size the text is read at, 15 pixels,
  // which a paragraph with a drop cap does not keep.
  BlockStyle indented;
  indented.has = bn::epub::kBlockIndent;
  indented.indent = Ems(32);
  ASSERT_LE(15, kMostIndent);
  fixture.Book("book", {{.imported = true, .blocks = {DroppingAW(12, indented), BookParagraph("xx", indented)}}});
  fixture.Start();
  fixture.Settle();
  const BookViewer::Placed* letter = OwnPicture(*fixture.viewer);
  ASSERT_NE(letter, nullptr);
  EXPECT_EQ(letter->x, kMargin);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)).front(), kMargin + w.width);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)).front(), kMargin + w.width);
  // The paragraph after, which has no capital, keeps it.
  bool indentedAfter = false;
  for (int line = 2; line < 9; ++line) {
    const std::vector<int> lefts = fixture.LeftsAt(TopOfLine(line));
    if (lefts.size() == 2 && lefts.front() == kMargin + 15) {
      indentedAfter = true;
    }
  }
  EXPECT_TRUE(indentedAfter);
}

TEST(BookViewer, BeginsTheFirstLineBesideADropCapThatIsAWholeWordWithTheNextWord) {
  // A drop cap that is a whole word, as "I" or "A" is, has a space after
  // it. The setter leaves that space out of the first line, so the drawer
  // must place the line's glyphs exactly where it places them when the
  // book has no space there.
  const std::vector<std::uint8_t> image = ImageWithAW();
  const ExpectedW w = WBesideTwoLines(image);
  const auto firstLine = [&image](const std::vector<bn::test::BookPiece>& between) {
    BookBlock block = DroppingAW(12);
    block.pieces.insert(block.pieces.end() - 1, between.begin(), between.end());
    Fixture fixture;
    fixture.image = image;
    fixture.Book("book", {{.imported = true, .blocks = {block}}});
    fixture.Start();
    fixture.Settle();
    return fixture.LeftsAt(TopOfLine(0));
  };
  const std::vector<int> joined = firstLine({});
  ASSERT_FALSE(joined.empty());
  EXPECT_EQ(joined.front(), kMargin + w.width);
  EXPECT_EQ(firstLine({BookText(" ")}), joined);
  // Several spaces that arrive in more than one item.
  EXPECT_EQ(firstLine({BookText(" \t"), BookText(" ")}), joined);
}

TEST(BookViewer, DrawsADropCapAfterItFreesItsPageMemoryForAnImportAndAllocatesItAgain) {
  Fixture fixture;
  fixture.image = ImageWithAW();
  fixture.giveUpMemory = true;
  // A chapter that begins with a drop cap, and one that has not been imported
  // and whose EPUB is nowhere. The viewer frees the memory of its pages to
  // import that chapter, and cannot import it.
  fixture.Book("book", {{.imported = true, .blocks = {DroppingAW(12)}}, {.imported = false, .blocks = {}}});
  fixture.Start();
  ASSERT_EQ(fixture.storage.Remove(Fixture::EpubOf("book")), bn::core::StorageStatus::kOk);
  fixture.Settle();
  ASSERT_NE(OwnPicture(*fixture.viewer), nullptr);
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNotImported);
  EXPECT_EQ(fixture.viewer->PagesGivenUp(), 1U);
  EXPECT_EQ(fixture.viewer->MemoryGivenUp(), 0U);
  // Back to the capital, which the painter fills after the viewer has freed the
  // painter and allocated it again.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_NE(OwnPicture(*fixture.viewer), nullptr);
  EXPECT_EQ(fixture.LinesThatBegin("book: a drop cap").size(), 2U) << fixture.AllLines();
}

TEST(BookViewer, DrawsADropCapAtTheRightOfABlockReadFromRightToLeft) {
  Fixture fixture;
  fixture.image = ImageWithAW();
  const ExpectedW w = WBesideTwoLines(fixture.image);
  BlockStyle style;
  style.has = bn::epub::kBlockDirection;
  style.direction = 1;
  fixture.Book("book", {{.imported = true, .blocks = {DroppingAW(12, style)}}});
  fixture.Start();
  fixture.Settle();
  const BookViewer::Placed* letter = OwnPicture(*fixture.viewer);
  ASSERT_NE(letter, nullptr);
  // Its ink ends at the right of the page's text, 192 pixels from the margin,
  // and the lines beside it, aligned right, end that far short. A line ends
  // where its last letter advances the pen to, 15 pixels from its picture's
  // left edge.
  EXPECT_EQ(letter->x + letter->width, kMargin + 192);
  const std::vector<int> first = fixture.LeftsAt(TopOfLine(0));
  const std::vector<int> third = fixture.LeftsAt(TopOfLine(2));
  ASSERT_FALSE(first.empty());
  ASSERT_FALSE(third.empty());
  EXPECT_EQ(first.back() + 15, kMargin + 192 - w.width);
  EXPECT_EQ(third.back() + 15, kMargin + 192);
}

// A paragraph whose record states a drop cap and which begins with the book's
// first picture, `width` by `height` pixels, followed by words of two x.
BookBlock DroppingAPicture(std::uint16_t width, std::uint16_t height, std::size_t words, BlockStyle style = {}) {
  style.has = static_cast<std::uint16_t>(style.has | bn::epub::kBlockBreaking);
  style.breaking = static_cast<std::uint16_t>(style.breaking | (1U << bn::epub::kBreakDroppedShift));
  std::string text;
  for (std::size_t i = 0; i < words; ++i) {
    text += i == 0 ? "xx" : " xx";
  }
  BookBlock block;
  block.style = style;
  block.pieces = {BookPicture(0, width, height), BookText(text)};
  return block;
}

// A book whose one chapter is `block`, with a first picture of 40 by 60 pixels.
void PutBookWithAPicture(Fixture& fixture, const BookBlock& block) {
  const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(40, 60)}};
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = {block}}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
}

TEST(BookViewer, DrawsAPictureThatIsADropCapBesideItsLinesAndBeginsThemAfterIt) {
  Fixture fixture;
  // A picture 60 pixels high in the book stands beside two lines. The lines are
  // 36 apart and the image has no outlines, so the picture is as high as a line
  // and the face's ascent of 24: 60, which is its own height, and 40 wide.
  PutBookWithAPicture(fixture, DroppingAPicture(40, 60, 12));
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  // It begins at the margin, with its top as far above the first line's
  // baseline, 26 pixels down, as the ascent, and it stands on the second
  // line's baseline.
  EXPECT_EQ(PictureTop(fixture, kMargin, 40, 60), kMargin + 26 - 24) << fixture.AllLines();
  // The two lines beside it begin after it and a third of the text's size, the
  // first with the words, and the third begins at the margin.
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)).front(), kMargin + 40 + 10);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)).front(), kMargin + 40 + 10);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(2)).front(), kMargin);
  // Every glyph of the page is a letter of the words: the picture is not in a
  // line as the mark for a missing glyph.
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 24U);
  EXPECT_TRUE(fixture.Said("book: 1 picture on the page, ready in ")) << fixture.AllLines();
}

TEST(BookViewer, DrawsAPictureThatIsADropCapAtTheRightOfABlockReadFromRightToLeft) {
  Fixture fixture;
  BlockStyle style;
  style.has = bn::epub::kBlockDirection;
  style.direction = 1;
  PutBookWithAPicture(fixture, DroppingAPicture(40, 60, 12, style));
  fixture.Start();
  fixture.Settle();
  // It ends at the right of the page's text, 192 pixels from the margin, and
  // the lines beside it end 50 short of that. A line ends where its last
  // letter advances the pen to, 15 pixels from its picture's left edge.
  EXPECT_EQ(PictureTop(fixture, kMargin + 192 - 40, 40, 60), kMargin + 26 - 24) << fixture.AllLines();
  const std::vector<int> first = fixture.LeftsAt(TopOfLine(0));
  const std::vector<int> third = fixture.LeftsAt(TopOfLine(2));
  ASSERT_FALSE(first.empty());
  ASSERT_FALSE(third.empty());
  EXPECT_EQ(first.back() + 15, kMargin + 192 - 50);
  EXPECT_EQ(third.back() + 15, kMargin + 192);
}

TEST(BookViewer, LeavesAPictureThatIsTooWideToBeADropCapInItsLine) {
  Fixture fixture;
  // The chapter records the picture as 200 pixels wide.
  PutBookWithAPicture(fixture, DroppingAPicture(200, 300, 12));
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  // No line is narrower: the second begins at the margin, and the first with
  // the mark for the picture, which is one glyph more than the words' letters.
  EXPECT_LT(fixture.LeftsAt(TopOfLine(0)).front(), kMargin + 40);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)).front(), kMargin);
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 25U);
  EXPECT_EQ(PictureTop(fixture, kMargin, 40, 60), -1);
}

TEST(BookViewer, SetsTheTextOfAParagraphShorterThanItsDropCapAtTheTopOfItsLine) {
  Fixture fixture;
  fixture.image = ImageWithAW();
  const ExpectedW w = WBesideTwoLines(fixture.image);
  // One line of text beside a capital two lines high: the line is as high as
  // the two, and the paragraph after it begins below them.
  fixture.Book("book", {{.imported = true, .blocks = {DroppingAW(1), BookParagraph("xx")}}});
  fixture.Start();
  fixture.Settle();
  ASSERT_NE(OwnPicture(*fixture.viewer), nullptr);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{kMargin + w.width, kMargin + w.width + 15}));
  EXPECT_TRUE(fixture.LeftsAt(TopOfLine(1)).empty());
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(2)), (std::vector<int>{kMargin, kMargin + 15}));
}

TEST(BookViewer, LogsWhenThereIsNoRoomLeftForTheLettersOfADropCap) {
  Fixture fixture;
  // A W as wide as it is high, 100 to 800 units across.
  bn::test::ImageOutlines serif;
  serif.role = kSerif;
  serif.style = kRegular;
  serif.glyphs['W'] = {.advance = 800, .bytes = bn::test::OutlineOf({bn::test::BoxContour(100, 0, 800, 700)})};
  fixture.image = bn::test::WithOutlines(bn::test::FontImageBytes(TestFaces()), {serif});
  // A page of 752 by 1152, and paragraphs whose lines are 60 pixels apart, each
  // beginning with a capital of three W. Beside three such lines the capital is
  // over 140 pixels high, so one paragraph's capital uses nearly all the room
  // for a page's letters, and the next has none left.
  fixture.display.Resize({.width = 800, .height = 1200});
  ASSERT_LE(60 * 1000, 30 * kSpacing.mostLineHeight);
  BlockStyle tall;
  tall.has = bn::epub::kBlockLineHeight;
  tall.lineHeight = Ems(128);
  BookBlock first = DroppingAW(2, tall);
  RunStyle larger;
  larger.size = 5000;
  first.pieces[0] = BookStyle(larger);
  first.pieces[1] = BookText("WWW");
  first.style.breaking = static_cast<std::uint16_t>(3U << bn::epub::kBreakDroppedShift);
  BookBlock second = first;
  fixture.Book("book", {{.imported = true, .blocks = {first, second}}});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  std::size_t own = 0;
  std::size_t bytes = 0;
  for (const BookViewer::Placed& placed : fixture.viewer->Glyphs()) {
    if (placed.own) {
      ++own;
      bytes += bn::draw::PictureBytes(placed.width, placed.height);
    }
  }
  EXPECT_EQ(own, 3U);
  EXPECT_LE(bytes, BookViewer::kLetterBytes);
  EXPECT_GT(bytes * 2, BookViewer::kLetterBytes);
  EXPECT_TRUE(fixture.Said("3 letters not drawn, no room left")) << fixture.AllLines();
}

TEST(BookViewer, LaysOutInItsLineACapitalTheFaceSettingCannotMakeADropCap) {
  Fixture fixture;
  // The same paragraph in an image with no outlines.
  fixture.Book("book", {{.imported = true, .blocks = {DroppingAW(12)}}});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(OwnPicture(*fixture.viewer), nullptr);
  EXPECT_FALSE(fixture.Said("book: a drop cap"));
  // No face has the W, so it is the fallback's mark for a character that a face
  // lacks, and the words follow it on the same line.
  EXPECT_FALSE(fixture.viewer->Glyphs().empty());
  EXPECT_EQ(fixture.viewer->Glyphs().front().x, kMargin);
}

// ---- Where a book was left ----

TEST(BookViewer, SavesWhereABookWasLeftOnceAPageHasBeenShownHalfASecond) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.LeftAt("book"), "nowhere");
  fixture.Wait(BookViewer::kSaveAfterUs - 20'000);
  EXPECT_EQ(fixture.LeftAt("book"), "nowhere");
  fixture.Wait(40'000);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.viewer->PlacesSaved(), 1U);
  const std::expected<SavedPlace, bn::epub::PlaceStatus> left = fixture.Left("book");
  ASSERT_TRUE(left.has_value());
  const SavedPlace& place = *left;
  // The tenth paragraph, which began 1,000 bytes into the source.
  EXPECT_EQ(place.source, 1000U);
  EXPECT_EQ(place.into, 0U);
  EXPECT_TRUE(fixture.Said("book: its place is saved, chapter 1 at 9+0, in ")) << fixture.AllLines();
  // Only once: the viewer saves nothing more while the page stays longer.
  const int writes = fixture.storage.writes;
  fixture.Wait(5'000'000);
  EXPECT_EQ(fixture.storage.writes, writes);
  EXPECT_EQ(fixture.viewer->PlacesSaved(), 1U);
}

TEST(BookViewer, SavesNoneOfThePagesTurnedThroughBeforeHalfASecond) {
  Fixture fixture;
  fixture.Book("book", {Short(60)});
  fixture.Start();
  fixture.Settle();
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_EQ(fixture.LeftAt("book"), "chapter 1 at 0+0");
  for (int page = 0; page < 3; ++page) {
    fixture.Go(Button::kDown);
    fixture.Wait(100'000);
  }
  ASSERT_EQ(fixture.Where(), "chapter 1 at 27+0");
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->PlacesSaved(), 1U);
  fixture.Wait(BookViewer::kSaveAfterUs);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 27+0");
  EXPECT_EQ(fixture.viewer->PlacesSaved(), 2U);
}

TEST(BookViewer, OpensABookWhereItWasLeftAtTheNextStart) {
  Fixture fixture;
  fixture.Book("a", {Short(5), Short(30)});
  fixture.Book("b", {Short(1)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kRight);
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_EQ(fixture.LeftAt("a"), "chapter 2 at 9+0");

  fixture.StartAgain();
  // The folder of places is not a book.
  EXPECT_EQ(fixture.viewer->Books(), (std::vector<std::string>{"a.epub", "b.epub"}));
  EXPECT_EQ(fixture.viewer->Book(), 0U);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 9+0");
  EXPECT_EQ(fixture.PagesSaid(), (std::vector<std::string>{"chapter 2 at 9+0"}));
  EXPECT_TRUE(fixture.Said("book: where it was left: chapter 2 at 9+0")) << fixture.AllLines();
  // The viewer saves nothing again for the page where the book was left.
  const int writes = fixture.storage.writes;
  fixture.Wait(BookViewer::kSaveAfterUs * 2);
  EXPECT_EQ(fixture.storage.writes, writes);
  EXPECT_EQ(fixture.viewer->PlacesSaved(), 0U);
  // The pages around it are the same as before.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
}

TEST(BookViewer, OpensABookWhereItWasLeftPartOfTheWayDownABlock) {
  Fixture fixture;
  std::string text;
  for (int word = 0; word < 60; ++word) {
    text += "xxxx ";
  }
  fixture.Book("book", {{.imported = true, .blocks = {BookParagraph(text), BookParagraph(text)}}});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.Go(Button::kDown);
  const std::string where = fixture.Where();
  ASSERT_NE(fixture.viewer->First().into, 0U) << where;
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_EQ(fixture.LeftAt("book"), where);
  fixture.StartAgain();
  EXPECT_EQ(fixture.Where(), where);
}

TEST(BookViewer, SavesThePageShownBeforeItSleeps) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  // At once, before enough time has passed for the viewer to save its place.
  fixture.viewer->Sleep();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->CurrentState(), State::kAsleep);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 9+0");

  // With a page under way, the viewer shows it first and saves its place.
  Fixture under;
  under.Book("book", {Short(30)});
  under.Start();
  under.Settle();
  under.Press(Button::kDown);
  under.viewer->Tick();
  under.viewer->Sleep();
  under.Settle();
  ASSERT_EQ(under.viewer->CurrentState(), State::kAsleep);
  EXPECT_EQ(under.viewer->Shown(), 2U);
  EXPECT_EQ(under.LeftAt("book"), "chapter 1 at 9+0");
}

TEST(BookViewer, OpensABookFromItsStartWhenTheSavedPlaceBelongsToAnotherEpub) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  const bn::epub::BundleBook about = fixture.AboutOf("book");
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  const std::expected<SavedPlace, bn::epub::PlaceStatus> left = fixture.Left("book");
  ASSERT_TRUE(left.has_value());
  SavedPlace place = *left;
  EXPECT_EQ(place.epubBytes, about.epubBytes);
  EXPECT_EQ(place.epubModified, about.epubModified);
  EXPECT_EQ(place.epubDirectoryChecksum, about.epubDirectoryChecksum);

  // The bundle is rebuilt from another EPUB of the same name.
  fixture.viewer.reset();
  fixture.storage.Put(Fixture::EpubOf("book"), bn::test::Epub(bn::test::BookOfChapters(1, 1, "yy")));
  fixture.Book("book", {Short(30)});
  ASSERT_NE(fixture.AboutOf("book").epubDirectoryChecksum, about.epubDirectoryChecksum);
  fixture.StartAgain();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_TRUE(fixture.Said("book: the saved place is not in this bundle's EPUB; the viewer opens it from its start"))
      << fixture.AllLines();

  // A file that holds no place: the book opens from its start, and the viewer
  // logs nothing.
  fixture.viewer.reset();
  fixture.storage.Put(Fixture::PlaceOf("book"), std::vector<std::uint8_t>(1024, 0x33));
  fixture.StartAgain();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_FALSE(fixture.Said("left")) << fixture.AllLines();

  // A chapter that the book does not have.
  fixture.viewer.reset();
  bn::epub::PlaceTheBook(fixture.AboutOf("book"), place);
  place.chapter = 1;
  bn::epub::PlaceFile file(fixture.storage);
  ASSERT_EQ(file.Write(Fixture::PlaceOf("book"), place), bn::epub::PlaceStatus::kOk);
  fixture.StartAgain();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_TRUE(fixture.Said("book: the saved place is not in this bundle's EPUB; the viewer opens it from its start"));
}

TEST(BookViewer, FindsTheSavedPlaceByItsPositionInTheSourceUnderOtherTextRules) {
  bn::epub::BundleBook about;
  about.textRules = 1;
  Fixture fixture;
  // Paragraphs 100 bytes apart in the source; the tenth begins at 1,000.
  fixture.Book("book", {Short(30)}, 700, about);
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_EQ(fixture.LeftAt("book"), "chapter 1 at 9+0");

  // Imported again under other rules, which made two blocks of the first
  // paragraph. Every block after it is one further on, and began at the same
  // place in the source.
  BookChapter chapter = Short(31);
  for (std::size_t block = 0; block < chapter.blocks.size(); ++block) {
    chapter.blocks[block].source =
        block < 2 ? static_cast<std::uint32_t>(100 + (50 * block)) : static_cast<std::uint32_t>(100 * block);
  }
  fixture.viewer.reset();
  about.textRules = 2;
  fixture.Book("book", {chapter}, 700, about);
  fixture.StartAgain();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 10+0");
  EXPECT_TRUE(
      fixture.Said("book: where it was left: chapter 1 at 9+0, imported under other text rules, so the finder finds "
                   "it by where it began in the source (1000)"))
      << fixture.AllLines();
  // And the viewer saves the place again as it is under these rules.
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  const std::expected<SavedPlace, bn::epub::PlaceStatus> left = fixture.Left("book");
  ASSERT_TRUE(left.has_value());
  SavedPlace place = *left;
  EXPECT_EQ(place.textRules, 2);
  EXPECT_EQ(place.block, 10U);
  EXPECT_EQ(place.source, 1000U);

  // Under the same rules, the viewer uses the block as it is, wherever the
  // place states that it began in the source.
  fixture.viewer.reset();
  place.source = 5;
  place.block = 20;
  bn::epub::PlaceFile file(fixture.storage);
  ASSERT_EQ(file.Write(Fixture::PlaceOf("book"), place), bn::epub::PlaceStatus::kOk);
  fixture.StartAgain();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 20+0");
}

TEST(BookViewer, OpensTheNextChapterWhenTheOneItWasLeftInNowHasNothing) {
  Fixture fixture;
  fixture.Book("book", {Short(5), Short(30), Short(5)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kRight);
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_EQ(fixture.LeftAt("book"), "chapter 2 at 9+0");
  fixture.viewer.reset();
  fixture.Book("book", {Short(5), {.imported = true, .blocks = {}}, Short(5)});
  fixture.StartAgain();
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0");
}

TEST(BookViewer, OpensABookAtItsStartWhenNothingFromWhereItWasLeftHasAnythingToShow) {
  Fixture fixture;
  fixture.Book("book", {Short(5), Short(30), Short(5)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kRight);
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_EQ(fixture.LeftAt("book"), "chapter 2 at 9+0");
  fixture.viewer.reset();
  // The book made again, with nothing in the chapter where it was left or in
  // the chapter after it.
  fixture.Book("book", {Short(5), {.imported = true, .blocks = {}}, {.imported = true, .blocks = {}}});
  fixture.StartAgain();
  EXPECT_TRUE(fixture.viewer->HasPage());
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_TRUE(fixture.Said("book: nothing to show from where it was left: the viewer opens it at its start"))
      << fixture.AllLines();
  // The place saved next is the page shown.
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 0+0");

  // A book with nothing in any chapter still has its note, and the viewer
  // looks once only.
  fixture.viewer.reset();
  fixture.Book("book",
               {{.imported = true, .blocks = {}}, {.imported = true, .blocks = {}}, {.imported = true, .blocks = {}}});
  bn::epub::PlaceFile file(fixture.storage);
  ASSERT_EQ(file.Write(Fixture::PlaceOf("book"), SavedPlace{.chapter = 1, .block = 9, .source = 1000}),
            bn::epub::PlaceStatus::kOk);
  fixture.StartAgain();
  EXPECT_FALSE(fixture.viewer->HasPage());
  EXPECT_EQ(fixture.viewer->WhyNotOpened(), BookViewer::NotOpened::kNothingToShow);
}

TEST(BookViewer, NeitherReadsNorSavesAPlaceOnATour) {
  Fixture fixture;
  fixture.Book("a", {Short(30), Short(30)});
  ASSERT_EQ(bn::core::MakeDirectories(fixture.storage, bn::reader::kPlaceFolder), bn::core::StorageStatus::kOk);
  bn::epub::PlaceFile file(fixture.storage);
  ASSERT_EQ(file.Write(Fixture::PlaceOf("a"), SavedPlace{.chapter = 1, .block = 9, .source = 1000}),
            bn::epub::PlaceStatus::kOk);
  const int writes = fixture.storage.writes;
  fixture.tour = true;
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->TourDone());
  EXPECT_EQ(fixture.PagesSaid().front(), "chapter 1 at 0+0");
  fixture.Wait(BookViewer::kSaveAfterUs * 4);
  EXPECT_EQ(fixture.storage.writes, writes);
  EXPECT_EQ(fixture.viewer->PlacesSaved(), 0U);
  EXPECT_EQ(fixture.LeftAt("a"), "chapter 2 at 9+0");
}

TEST(BookViewer, KeepsWorkingWhenItCannotSaveAPlace) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.storage.failWrites = bn::core::StorageStatus::kNoSpace;
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_TRUE(fixture.Said("book: the shelf could not save its place (store failed, ")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kReady);
  EXPECT_EQ(fixture.viewer->PlacesSaved(), 0U);
  fixture.storage.failWrites = bn::core::StorageStatus::kOk;
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 18+0");
}

// ---- The page before, as it was shown ----

// Where each of the page's glyphs was placed, and what it is.
std::vector<std::array<int, 5>> PlacedOf(const Fixture& fixture) {
  std::vector<std::array<int, 5>> placed;
  for (const BookViewer::Placed& glyph : fixture.viewer->Glyphs()) {
    placed.push_back({glyph.x, glyph.y, glyph.width, glyph.height, static_cast<int>(glyph.picture)});
  }
  return placed;
}

TEST(BookViewer, GoesBackToThePageShownBeforeRatherThanOneFilledUpAnew) {
  Fixture fixture;
  fixture.Book("book", {EndsEarly()});
  fixture.Start();
  fixture.Settle();
  // Down through the chapter, keeping each page as it was shown. The second
  // page is four lines, because the block kept together does not fit below.
  std::vector<std::string> where = {fixture.Where()};
  std::vector<std::vector<std::array<int, 5>>> glyphs = {PlacedOf(fixture)};
  for (int page = 0; page < 3; ++page) {
    fixture.Go(Button::kDown);
    where.push_back(fixture.Where());
    glyphs.push_back(PlacedOf(fixture));
  }
  ASSERT_EQ(where, (std::vector<std::string>{"chapter 1 at 0+0", "chapter 1 at 9+0", "chapter 1 at 13+0",
                                             "chapter 1 at 17+0"}));
  // Back up through them, each as it was, and each page's log line reports it.
  // Filled up anew, the page above that block would be nine lines from 4+0.
  for (std::size_t page = where.size() - 1; page-- > 0;) {
    fixture.Go(Button::kUp);
    EXPECT_EQ(fixture.Where(), where[page]);
    EXPECT_EQ(PlacedOf(fixture), glyphs[page]) << where[page];
  }
  // And down again, the same pages.
  for (std::size_t page = 1; page < where.size(); ++page) {
    fixture.Go(Button::kDown);
    EXPECT_EQ(fixture.Where(), where[page]);
    EXPECT_EQ(PlacedOf(fixture), glyphs[page]) << where[page];
  }
  const std::vector<std::string> pages = fixture.LinesThatBegin("book: chapter 1 at ");
  ASSERT_EQ(pages.size(), 10U) << fixture.AllLines();
  for (std::size_t page = 0; page < pages.size(); ++page) {
    const bool up = page >= 4 && page < 7;
    EXPECT_EQ(pages[page].find(" (as it was shown), drawn ") != std::string::npos, up) << pages[page];
  }
  for (const std::string& line : fixture.Lines()) {
    EXPECT_LT(line.size(), bn::core::kMaxTextLength) << line;
  }
}

TEST(BookViewer, FillsUpThePageBeforeTheFirstPageShownAndShowsThatPageAgainAsItWas) {
  Fixture fixture;
  fixture.Book("book", {EndsEarly()});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 13+0");
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  // Started again at its place: no page before it has been shown, so the viewer
  // fills up the page above, nine lines from 4+0.
  fixture.StartAgain();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 13+0");
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 4+0");
  EXPECT_EQ(fixture.viewer->Lines().size(), 9U);
  EXPECT_FALSE(fixture.Said("(as it was shown)"));
  const std::vector<std::array<int, 5>> filled = PlacedOf(fixture);
  // Down, and back to it: the page as it was shown, which was filled up.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 13+0");
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 4+0");
  EXPECT_EQ(PlacedOf(fixture), filled);
  EXPECT_TRUE(fixture.Said("(as it was shown)"));
}

TEST(BookViewer, ShowsTheLastPageOfTheChapterBeforeAsItWasShown) {
  Fixture fixture;
  // A chapter of a page of nine lines and one of two, and another chapter.
  fixture.Book("book", {Short(11), Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0");
  // Back: the page of two lines, not one filled up to nine from 2+0.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.viewer->Lines().size(), 2U);
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0");
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  // Started again there, the viewer fills up the previous chapter's last page.
  fixture.StartAgain();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0");
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 2+0");
  EXPECT_EQ(fixture.viewer->Lines().size(), 9U);
}

TEST(BookViewer, GoesBackToTheNoteOfACutShortChapterAndThenToItsLastPageAsItWasShown) {
  Fixture fixture;
  fixture.Book("book", {CutShort(11, ImportReason::kNoMemory), Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kCutShort);
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0");
  // Back: the note, which the chapter's last page shown does not end.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kCutShort);
  // And back from the note: that page, of two lines, as it was shown.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.viewer->Lines().size(), 2U);
  EXPECT_TRUE(fixture.Said("(as it was shown)"));
}

TEST(BookViewer, ForgetsThePagesShownWhenTheSizeChanges) {
  Fixture fixture;
  fixture.Book("book", {EndsEarly()});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 13+0");
  // Another size and back: the page about the same place, and the viewer has
  // forgotten the pages shown in the size before.
  ASSERT_TRUE(fixture.Choose({"Font", "Size", "20 px"}));
  ASSERT_TRUE(fixture.Choose({"Font", "Size", "30 px"}));
  ASSERT_EQ(fixture.Where(), "chapter 1 at 13+0");
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 4+0");
  EXPECT_FALSE(fixture.Said("(as it was shown)"));
}

TEST(BookViewer, KeepsTheLastPagesShownEachOnce) {
  Fixture fixture;
  fixture.Book("book", {Short(400)});
  fixture.Start();
  fixture.Settle();
  // Forty pages down, and forty back: each page back is as it was shown, as far
  // as the kept pages reach, and going back does not use them up.
  for (int page = 0; page < 40; ++page) {
    fixture.Go(Button::kDown);
  }
  ASSERT_EQ(fixture.Where(), "chapter 1 at 360+0");
  for (int page = 0; page < 40; ++page) {
    fixture.Go(Button::kUp);
  }
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  const std::vector<std::string> pages = fixture.LinesThatBegin("book: chapter 1 at ");
  const auto asShown = std::ranges::count_if(
      pages, [](const std::string& line) { return line.find(" (as it was shown)") != std::string::npos; });
  EXPECT_EQ(asShown, static_cast<std::ptrdiff_t>(BookViewer::kPagesRemembered - 1)) << fixture.AllLines();
}

// ---- The page after drawn and written ahead ----

TEST(BookViewer, DrawsAndWritesThePageAfterAheadSoThatDownOnlyStartsItsRefresh) {
  Fixture fixture;
  fixture.drawAhead = true;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");

  const std::size_t from = fixture.display.calls.size();
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  // The first call that the panel received after the press was its refresh.
  ASSERT_LT(from, fixture.display.calls.size());
  EXPECT_EQ(fixture.display.calls[from].op, Op::kRefresh);
  EXPECT_EQ(fixture.display.calls[from].mode, RefreshMode::kFast);
  const std::vector<std::string> pages = fixture.LinesThatBegin("book: chapter 1 at ");
  ASSERT_EQ(pages.size(), 2U) << fixture.AllLines();
  EXPECT_EQ(pages[0].find(" ahead in "), std::string::npos) << pages[0];
  EXPECT_NE(pages[1].find(", drawn 0 ms (drawn ahead in "), std::string::npos) << pages[1];
  const std::vector<std::string> panel = fixture.LinesThatBegin("book: the panel: ");
  ASSERT_EQ(panel.size(), 2U) << fixture.AllLines();
  EXPECT_NE(panel[1].find(" (written ahead in "), std::string::npos) << panel[1];
  for (const std::string& line : fixture.Lines()) {
    EXPECT_LT(line.size(), bn::core::kMaxTextLength) << line;
  }
}

TEST(BookViewer, ShowsThePagesItDrawsAheadAsItShowsThemDrawnAfterThePress) {
  // The same presses, with drawing ahead and without: the same pages, and the
  // same panel after each press, grays included.
  std::array<std::vector<std::string>, 2> where;
  std::array<std::vector<std::vector<std::uint8_t>>, 2> glass;
  for (std::size_t run = 0; run < 2; ++run) {
    Fixture fixture;
    fixture.drawAhead = run == 1;
    fixture.Book("book", {Short(30), Short(30), Short(30)});
    fixture.Start();
    fixture.Settle();
    const auto keep = [&] {
      where[run].push_back(fixture.Where());
      glass[run].push_back(fixture.display.shownLevels);
    };
    keep();
    for (const Button button : {Button::kDown, Button::kDown, Button::kUp, Button::kDown, Button::kRight, Button::kDown,
                                Button::kLeft, Button::kDown}) {
      fixture.Go(button);
      keep();
    }
    // Another size, chosen in the menu, in which the page drawn ahead was not
    // laid out: the viewer shows the page about where the page shown began, in
    // the new size.
    ASSERT_TRUE(fixture.Choose({"Font", "Size", "20 px"}));
    fixture.Settle();
    keep();
    fixture.Go(Button::kDown);
    keep();
  }
  ASSERT_EQ(where[0].size(), where[1].size());
  for (std::size_t i = 0; i < where[0].size(); ++i) {
    EXPECT_EQ(where[1][i], where[0][i]) << "after press " << i;
    EXPECT_TRUE(glass[1][i] == glass[0][i]) << "after press " << i << ", at " << where[0][i];
  }
}

// A chapter of a page of nine lines, and after it a page that begins with a
// picture.
BookChapter WithAPictureAfter() {
  BookChapter chapter = Short(9);
  chapter.blocks.push_back(BookPictureBlock(0, 40, 30));
  for (int block = 0; block < 16; ++block) {
    chapter.blocks.push_back(BookParagraph("xx"));
  }
  return chapter;
}

bool PutWithAPictureAfter(Fixture& fixture, const std::vector<BookChapter>& after = {}) {
  std::vector<BookChapter> chapters = {WithAPictureAfter()};
  chapters.insert(chapters.end(), after.begin(), after.end());
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(40, 30)}};
  return bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters);
}

TEST(BookViewer, ShowsThePageAfterForADownPressedAtAnyStageOfDrawingItAhead) {
  // The page Down shows, with nothing drawn ahead.
  Fixture plain;
  ASSERT_TRUE(PutWithAPictureAfter(plain));
  plain.Start();
  plain.Settle();
  plain.Go(Button::kDown);
  const std::vector<std::uint8_t> wanted = plain.display.shownLevels;
  ASSERT_EQ(plain.Where(), "chapter 1 at 9+0");
  ASSERT_EQ(PictureTop(plain, 24, 40, 30), 24);
  // Down after more and more turns of the work ahead, on a clock slow enough to
  // spread the work over many turns. The viewer lays out the page after while
  // the page before is shown. Down comes once it has, then while the viewer
  // draws the page, while the viewer makes its picture, while the panel writes
  // it ahead, and once the panel has written it.
  std::set<std::string> depths;
  for (int turns = 0; turns < 150; turns += 3) {
    Fixture fixture;
    fixture.drawAhead = true;
    ASSERT_TRUE(PutWithAPictureAfter(fixture));
    fixture.Start();
    fixture.TickUntilShown();
    fixture.clock.step = 2000;
    for (int turn = 0; turn < turns; ++turn) {
      fixture.display.busy = false;
      fixture.viewer->Tick();
    }
    fixture.clock.step = 10;
    fixture.Go(Button::kDown);
    EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0") << turns;
    EXPECT_TRUE(fixture.display.shownLevels == wanted) << "Down after " << turns << " turns";
    EXPECT_EQ(fixture.viewer->Shown(), 2U) << turns;
    const std::vector<std::string> pages = fixture.LinesThatBegin("book: chapter 1 at ");
    const std::vector<std::string> panel = fixture.LinesThatBegin("book: the panel: ");
    const std::vector<std::string> pictures = fixture.LinesThatBegin("book: 1 picture on the page, ");
    ASSERT_EQ(pages.size(), 2U) << fixture.AllLines();
    ASSERT_EQ(panel.size(), 2U) << fixture.AllLines();
    ASSERT_EQ(pictures.size(), 1U) << fixture.AllLines();
    if (panel[1].find(" (written ahead in ") != std::string::npos) {
      depths.insert("written");
    } else if (pictures[0].find(" (made ahead in ") != std::string::npos) {
      depths.insert("made");
    } else if (pages[1].find(" (drawn ahead in ") != std::string::npos) {
      depths.insert("drawn");
    } else if (pages[1].find(" (laid out ahead in ") != std::string::npos) {
      depths.insert("set");
    }
  }
  EXPECT_EQ(depths, (std::set<std::string>{"drawn", "made", "set", "written"}));
}

TEST(BookViewer, LogsThePicturesOfAPageDrawnAheadWhenItUsesThePageAndNotWhenItDiscardsIt) {
  Fixture fixture;
  fixture.drawAhead = true;
  ASSERT_TRUE(PutWithAPictureAfter(fixture, {Short(1)}));
  fixture.Start();
  fixture.Settle();
  // The viewer draws the page after ahead, picture included, and logs nothing
  // about it. It logs nothing either when it abandons that page for the chapter
  // after, and on the way back.
  EXPECT_TRUE(fixture.LinesThatBegin("book: picture ").empty()) << fixture.AllLines();
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  fixture.Go(Button::kLeft);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_TRUE(fixture.LinesThatBegin("book: picture ").empty()) << fixture.AllLines();
  // Once the viewer uses the page, it logs the picture before the page's own
  // line, as it logs a page's pictures made after the press.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(PictureTop(fixture, 24, 40, 30), 24);
  const std::vector<std::string> lines = fixture.Lines();
  const auto at = [&lines](const std::string& begins) {
    return std::find_if(lines.begin(), lines.end(),
                        [&begins](const std::string& line) { return line.starts_with(begins); }) -
           lines.begin();
  };
  EXPECT_EQ(fixture.LinesThatBegin("book: picture 1 of 1, 40x30: ").size(), 1U) << fixture.AllLines();
  EXPECT_EQ(fixture.LinesThatBegin("book: 1 picture on the page, ready in 0 ms (made ahead in ").size(), 1U)
      << fixture.AllLines();
  EXPECT_LT(at("book: picture 1 of 1, "), at("book: chapter 1 at 9+0")) << fixture.AllLines();
}

TEST(BookViewer, LogsThatAPageWasDrawnAheadOnlyForThePageItDrewAhead) {
  // Down, and Down again at once, after more and more turns of the work ahead.
  // The page after the page after was not drawn ahead, whether the viewer
  // showed the page after first or gave it up for that page while drawing it.
  std::size_t givenUp = 0;
  for (int turns = 0; turns < 150; turns += 3) {
    Fixture fixture;
    fixture.drawAhead = true;
    fixture.Book("book", {Short(60)});
    fixture.Start();
    fixture.TickUntilShown();
    fixture.clock.step = 2000;
    for (int turn = 0; turn < turns; ++turn) {
      fixture.display.busy = false;
      fixture.viewer->Tick();
    }
    fixture.Press(Button::kDown);
    fixture.viewer->Tick();
    fixture.Press(Button::kDown);
    fixture.clock.step = 10;
    fixture.Settle();
    EXPECT_EQ(fixture.Where(), "chapter 1 at 18+0") << turns;
    const std::vector<std::string> pages = fixture.LinesThatBegin("book: chapter 1 at ");
    ASSERT_FALSE(pages.empty());
    EXPECT_EQ(pages.back().find(" (drawn ahead in "), std::string::npos) << turns << ": " << pages.back();
    givenUp += pages.size() == 2 ? 1 : 0;
  }
  EXPECT_GT(givenUp, 0U);
}

TEST(BookViewer, StopsWritingThePageAfterAheadAtOnceWhenAPressRequestsAnotherPage) {
  // Counts the bands written from call `from` onward, before the next refresh.
  const auto writtenBefore = [](const Fixture& fixture, std::size_t from) {
    std::size_t count = 0;
    for (std::size_t i = from; i < fixture.display.calls.size() && fixture.display.calls[i].op != Op::kRefresh; ++i) {
      count += fixture.display.calls[i].op == Op::kWrite ? 1 : 0;
    }
    return count;
  };
  // Up from the second page, with nothing written ahead.
  Fixture plain;
  plain.Book("book", {Short(30)});
  plain.Start();
  plain.Settle();
  plain.Go(Button::kDown);
  const std::size_t plainFrom = plain.display.calls.size();
  plain.Go(Button::kUp);
  ASSERT_EQ(plain.Where(), "chapter 1 at 0+0");
  const std::size_t wanted = writtenBefore(plain, plainFrom);
  ASSERT_GT(wanted, 2U);

  // Up while the panel writes ahead the page after the second, with a band or
  // two of it written. The panel writes no more of it, and writes and shows the
  // first page as it does with nothing written ahead.
  Fixture fixture;
  fixture.drawAhead = true;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
  fixture.clock.step = 30000;
  const std::size_t written = fixture.display.Count(Op::kWrite);
  for (int turn = 0; turn < 1000 && fixture.display.Count(Op::kWrite) == written; ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_GT(fixture.display.Count(Op::kWrite), written);
  ASSERT_LT(fixture.display.Count(Op::kWrite), written + wanted);
  const std::size_t from = fixture.display.calls.size();
  fixture.Press(Button::kUp);
  fixture.clock.step = 10;
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_TRUE(fixture.display.shownLevels == plain.display.shownLevels);
  // The panel may write one band more of it in the turn in which the viewer
  // handles the press.
  EXPECT_GE(writtenBefore(fixture, from), wanted);
  EXPECT_LE(writtenBefore(fixture, from), wanted + 1);
}

TEST(BookViewer, WritesThePageAfterOnceWhenDownComesWhileThePanelWritesItAhead) {
  // Counts the bands written from call `from` onward, before the next refresh.
  const auto writtenBefore = [](const Fixture& fixture, std::size_t from) {
    std::size_t count = 0;
    for (std::size_t i = from; i < fixture.display.calls.size() && fixture.display.calls[i].op != Op::kRefresh; ++i) {
      count += fixture.display.calls[i].op == Op::kWrite ? 1 : 0;
    }
    return count;
  };
  // Down from the second page, with nothing drawn ahead.
  Fixture plain;
  plain.Book("book", {Short(30)});
  plain.Start();
  plain.Settle();
  plain.Go(Button::kDown);
  const std::size_t plainFrom = plain.display.calls.size();
  plain.Go(Button::kDown);
  ASSERT_EQ(plain.Where(), "chapter 1 at 18+0");
  const std::size_t wanted = writtenBefore(plain, plainFrom);
  ASSERT_GT(wanted, 2U);

  // Down while the panel writes ahead the page after the second, with a band or
  // two of it written. The panel writes the rest of that page, and each band
  // of it once.
  Fixture fixture;
  fixture.drawAhead = true;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
  fixture.clock.step = 30000;
  const std::size_t from = fixture.display.calls.size();
  const std::size_t written = fixture.display.Count(Op::kWrite);
  for (int turn = 0; turn < 1000 && fixture.display.Count(Op::kWrite) == written; ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_GT(fixture.display.Count(Op::kWrite), written);
  ASSERT_LT(fixture.display.Count(Op::kWrite), written + wanted);
  fixture.Press(Button::kDown);
  fixture.clock.step = 10;
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 18+0");
  EXPECT_TRUE(fixture.display.shownLevels == plain.display.shownLevels);
  EXPECT_EQ(writtenBefore(fixture, from), wanted);
  const std::vector<std::string> panel = fixture.LinesThatBegin("book: the panel: ");
  ASSERT_EQ(panel.size(), 3U) << fixture.AllLines();
  EXPECT_NE(panel[2].find(" (written ahead in "), std::string::npos) << panel[2];
  EXPECT_NE(panel[2].find(", fast refresh "), std::string::npos) << panel[2];
}

TEST(BookViewer, LaysOutThePageBeforeAheadSoThatUpOnlyDrawsAndWritesIt) {
  Fixture fixture;
  fixture.drawAhead = true;
  fixture.Book("book", {Short(9), EndsEarly()});
  fixture.Start();
  fixture.Settle();
  // Down into the second chapter and through three of its pages, then Up back
  // through them. Each page up was laid out ahead, as it was shown, except the
  // last page of the chapter before, which the viewer does not lay out ahead.
  for (int page = 0; page < 3; ++page) {
    fixture.Go(Button::kDown);
  }
  ASSERT_EQ(fixture.Where(), "chapter 2 at 13+0");
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 9+0");
  EXPECT_NE(fixture.LinesThatBegin("book: chapter 2 at 9+0").back().find(" (as it was shown) (laid out ahead in "),
            std::string::npos)
      << fixture.AllLines();
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_NE(fixture.LinesThatBegin("book: chapter 2 at 0+0").back().find(" (as it was shown) (laid out ahead in "),
            std::string::npos)
      << fixture.AllLines();
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  const std::string before = fixture.LinesThatBegin("book: chapter 1 at 0+0").back();
  EXPECT_NE(before.find(" (as it was shown)"), std::string::npos) << before;
  EXPECT_EQ(before.find(" (laid out ahead in "), std::string::npos) << before;
  // With the pages shown forgotten, as after a change of justification, the
  // viewer fills up the page up, and lays it out ahead too.
  fixture.Go(Button::kDown);
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 2 at 9+0");
  ASSERT_TRUE(fixture.Choose({"Alignment", "Justified"}));
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 2 at 9+0");
  fixture.Go(Button::kUp);
  const std::string filled = fixture.LinesThatBegin("book: chapter 2 at ").back();
  EXPECT_NE(filled.find(" (laid out ahead in "), std::string::npos) << filled;
  EXPECT_EQ(filled.find(" (as it was shown)"), std::string::npos) << filled;
  for (const std::string& line : fixture.Lines()) {
    EXPECT_LT(line.size(), bn::core::kMaxTextLength) << line;
  }
}

TEST(BookViewer, ShowsThePreviousPagesItLaysOutAheadAsItShowsThemLaidOutAfterThePress) {
  // The same presses, with drawing ahead, and so laying out the page before
  // ahead, and without: the same pages, and the same panel after each press,
  // grays included. The list of glyphs holds the page after once the viewer
  // draws it ahead.
  std::array<std::vector<std::string>, 2> where;
  std::array<std::vector<std::vector<std::uint8_t>>, 2> glass;
  for (std::size_t run = 0; run < 2; ++run) {
    Fixture fixture;
    fixture.drawAhead = run == 1;
    fixture.Book("book", {Short(9), EndsEarly(), Short(20)});
    fixture.Start();
    fixture.Settle();
    const auto keep = [&] {
      where[run].push_back(fixture.Where());
      glass[run].push_back(fixture.display.shownLevels);
    };
    keep();
    for (const Button button : {Button::kDown, Button::kDown, Button::kDown, Button::kDown, Button::kUp, Button::kUp,
                                Button::kDown, Button::kUp, Button::kUp, Button::kUp, Button::kRight, Button::kRight,
                                Button::kDown, Button::kUp, Button::kLeft, Button::kDown, Button::kDown, Button::kUp}) {
      fixture.Go(button);
      keep();
    }
    // The viewer forgets the pages shown, and fills up the pages up.
    ASSERT_TRUE(fixture.Choose({"Font", "Size", "20 px"}));
    fixture.Settle();
    keep();
    for (const Button button : {Button::kDown, Button::kDown, Button::kUp, Button::kUp, Button::kUp}) {
      fixture.Go(button);
      keep();
    }
  }
  ASSERT_EQ(where[0].size(), where[1].size());
  for (std::size_t i = 0; i < where[0].size(); ++i) {
    EXPECT_EQ(where[1][i], where[0][i]) << "after press " << i;
    EXPECT_TRUE(glass[1][i] == glass[0][i]) << "after press " << i << ", at " << where[0][i];
  }
}

TEST(BookViewer, LaysOutThePageBeforeAheadOnlyWhereItReleasesNoFaceThePageAfterIsDrawnIn) {
  // Two pages of the serif at 30, and a page after them in its four styles
  // at both sizes: eight faces and the two fallback faces.
  BookBlock large;
  BookBlock small;
  small.style.has = bn::epub::kBlockSize;
  small.style.size = 667;
  for (std::uint16_t bits = 0; bits < 4; ++bits) {
    large.pieces.push_back(BookStyle(RunOf(bits)));
    large.pieces.push_back(BookText("x "));
    small.pieces.push_back(BookStyle(RunOf(bits)));
    small.pieces.push_back(BookText("x "));
  }
  BookChapter chapter = Short(18);
  chapter.blocks.push_back(large);
  chapter.blocks.push_back(small);
  // The same presses, with drawing ahead and without. Once the viewer has drawn
  // the page after the second ahead in its ten faces, laying out the page
  // before ahead would release them, so the viewer leaves that page until the
  // press. The page after then holds its ten faces when it is shown. On the
  // desktop, a released face stays readable, so the faces held would show the
  // mistake and the panel might not.
  std::array<std::vector<std::uint8_t>, 2> glass;
  std::array<std::string, 2> faces;
  for (std::size_t run = 0; run < 2; ++run) {
    Fixture fixture;
    fixture.drawAhead = run == 1;
    fixture.Book("book", {chapter});
    fixture.Start();
    fixture.Settle();
    fixture.Go(Button::kDown);
    ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
    fixture.Go(Button::kDown);
    ASSERT_EQ(fixture.Where(), "chapter 1 at 18+0");
    glass[run] = fixture.display.shownLevels;
    for (const std::string& line : fixture.Lines()) {
      if (line.find(" faces held, ") != std::string::npos) {
        faces[run] = line;
      }
    }
    fixture.Go(Button::kUp);
    EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  }
  EXPECT_TRUE(glass[1] == glass[0]);
  EXPECT_EQ(faces[1], faces[0]);
}

TEST(BookViewer, ShowsThePageBeforeForAnUpPressedAtAnyStageOfLayingItOutAhead) {
  // The page Up shows, with nothing laid out ahead.
  Fixture plain;
  plain.Book("book", {Short(30)});
  plain.Start();
  plain.Settle();
  plain.Go(Button::kDown);
  plain.Go(Button::kUp);
  ASSERT_EQ(plain.Where(), "chapter 1 at 0+0");
  const std::vector<std::uint8_t> wanted = plain.display.shownLevels;
  // Up after more and more turns of the work ahead, on a clock slow enough to
  // spread the work over many turns: before the viewer begins the page before,
  // while it lays that page out, and once it has.
  std::set<std::string> depths;
  for (int turns = 0; turns < 150; turns += 3) {
    Fixture fixture;
    fixture.drawAhead = true;
    fixture.Book("book", {Short(30)});
    fixture.Start();
    fixture.Settle();
    fixture.Press(Button::kDown);
    fixture.TickUntilShown();
    fixture.clock.step = 2000;
    for (int turn = 0; turn < turns; ++turn) {
      fixture.display.busy = false;
      fixture.viewer->Tick();
    }
    fixture.clock.step = 10;
    fixture.Go(Button::kUp);
    EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0") << turns;
    EXPECT_TRUE(fixture.display.shownLevels == wanted) << "Up after " << turns << " turns";
    const std::string up = fixture.LinesThatBegin("book: chapter 1 at 0+0").back();
    depths.insert(up.find(" (laid out ahead in ") != std::string::npos ? "set" : "not set");
  }
  EXPECT_EQ(depths, (std::set<std::string>{"not set", "set"}));
}

TEST(BookViewer, DrawsAheadButDoesNotWriteAheadThePageTheCadenceShowsByAHalfRefresh) {
  Fixture fixture;
  fixture.drawAhead = true;
  fixture.Book("book", {Short(200)});
  fixture.Start();
  fixture.Settle();
  // The first page with a full refresh, the fourteen turned after it with fast
  // ones, and the fifteenth with a half one.
  for (std::uint32_t turn = 1; turn <= bn::reader::GlyphPanel::kHalfEvery; ++turn) {
    fixture.Go(Button::kDown);
  }
  const std::vector<RefreshMode> modes = fixture.Refreshes();
  ASSERT_EQ(modes.size(), bn::reader::GlyphPanel::kHalfEvery + 1);
  EXPECT_EQ(modes.back(), RefreshMode::kHalf);
  const std::vector<std::string> pages = fixture.LinesThatBegin("book: chapter 1 at ");
  const std::vector<std::string> panel = fixture.LinesThatBegin("book: the panel: ");
  ASSERT_EQ(pages.size(), modes.size());
  ASSERT_EQ(panel.size(), modes.size());
  for (std::size_t page = 1; page < modes.size(); ++page) {
    EXPECT_NE(pages[page].find(" (drawn ahead in "), std::string::npos) << pages[page];
    EXPECT_EQ(panel[page].find(" (written ahead in ") != std::string::npos, modes[page] == RefreshMode::kFast)
        << panel[page];
  }
}

TEST(BookViewer, TurnsThePagesOfATourOnceThePageAfterIsDrawnAhead) {
  Fixture touring;
  touring.tour = true;
  touring.drawAhead = true;
  touring.Book("book", {Short(70)});
  touring.Start();
  touring.Settle();
  ASSERT_TRUE(touring.viewer->TourDone()) << touring.AllLines();
  // Six pages forward from the start and two back: the viewer drew the five
  // forward after the first ahead, and not the two back.
  const std::vector<std::string> pages = touring.LinesThatBegin("book: chapter 1 at ");
  ASSERT_EQ(pages.size(), 8U) << touring.AllLines();
  for (std::size_t page = 0; page < pages.size(); ++page) {
    const bool ahead = page >= 1 && page < 6;
    EXPECT_EQ(pages[page].find(" (drawn ahead in ") != std::string::npos, ahead) << pages[page];
  }
}

TEST(BookViewer, DrawsAheadInChaptersItImportsAsItReachesThemWithItsPageMemoryFreedForEach) {
  // The same presses, with drawing ahead and without, through chapters of three
  // pages each, which the viewer imports as the presses reach them: the same
  // pages, and the same panel after each press.
  std::array<std::vector<std::string>, 2> where;
  std::array<std::vector<std::vector<std::uint8_t>>, 2> glass;
  for (std::size_t run = 0; run < 2; ++run) {
    Fixture fixture;
    fixture.drawAhead = run == 1;
    fixture.giveUpMemory = true;
    fixture.EpubBook("book", "/books/book.epub", 3, 12);
    fixture.Start();
    fixture.Settle();
    const auto keep = [&] {
      where[run].push_back(fixture.Where());
      glass[run].push_back(fixture.display.shownLevels);
    };
    keep();
    for (const Button button : {Button::kDown, Button::kDown, Button::kDown, Button::kDown, Button::kUp, Button::kUp,
                                Button::kDown, Button::kDown, Button::kDown, Button::kDown}) {
      fixture.Go(button);
      keep();
    }
    EXPECT_EQ(fixture.viewer->ChaptersImported(), 3U) << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->PagesGivenUp(), 3U) << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->MemoryGivenUp(), 0U) << fixture.AllLines();
    const std::vector<std::string> pages = fixture.LinesThatBegin("book: chapter ");
    EXPECT_EQ(std::ranges::any_of(
                  pages, [](const std::string& line) { return line.find(" (drawn ahead in ") != std::string::npos; }),
              run == 1)
        << fixture.AllLines();
  }
  ASSERT_EQ(where[0].size(), where[1].size());
  for (std::size_t i = 0; i < where[0].size(); ++i) {
    EXPECT_EQ(where[1][i], where[0][i]) << "after press " << i;
    EXPECT_TRUE(glass[1][i] == glass[0][i]) << "after press " << i << ", at " << where[0][i];
  }
}

}  // namespace

namespace {

// ---- Chapters not imported yet ----

TEST(BookViewer, ImportsAChapterWhenItReachesIt) {
  Fixture fixture;
  // Chapters of a page each: an EPUB's paragraphs have space between them, so
  // five fill a page.
  fixture.EpubBook("book", "/books/book.epub", 3, 5);
  fixture.Start();
  fixture.Settle();
  // The viewer imports the first chapter as it opens the book, and does not
  // list the EPUB beside the bundle as a separate book.
  ASSERT_EQ(fixture.viewer->Books(), (std::vector<std::string>{"book.epub"}));
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Lines().size(), 5U);
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
  EXPECT_TRUE(fixture.Said("book: chapter 1 has not been imported: the viewer imports it"));
  EXPECT_TRUE(fixture.Said("book: chapter 1: the viewer imports it from /books/book.epub"));
  EXPECT_TRUE(fixture.Said("book: chapter 1 imported in "));
  EXPECT_EQ(fixture.viewer->MemoryGivenUp(), 0U);
  EXPECT_EQ(fixture.StateOf("book", 0), ChapterState::kWhole);
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported);

  // Turning the page into the next chapter imports it.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 2U);
  // Back, and forward again: the viewer imports nothing more.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 2U);
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
  EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kNotImported);
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, read.
}

TEST(BookViewer, ImportsAChapterIntoTheBundleItHasOpenWithoutCheckingTheEpubAgain) {
  Fixture fixture;
  // The EPUB with its files spread out, so that the importer reads the card
  // for each file it opens, and for its directory apart from them.
  const std::string epub = Fixture::EpubOf("book");
  const std::string bundle = Fixture::BundleOf("book");
  fixture.storage.Put(epub, bn::test::Epub(bn::test::SpreadOut(bn::test::BookOfChapters(3, 5))));
  fixture.EpubBook("book", epub, 3, 5);
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
  // The reads of the file at `path` among those of `storage` after the first
  // `from`, all of them or those at `offset`.
  const auto readsOf = [](const bn::test::FakeStorage& storage, const std::string& path, std::size_t from,
                          std::optional<std::uint32_t> offset = std::nullopt) {
    return std::count_if(storage.reads.begin() + static_cast<std::ptrdiff_t>(from), storage.reads.end(),
                         [&](const bn::test::FakeStorage::ReadCall& call) {
                           return call.path == path && (!offset || call.offset == *offset);
                         });
  };

  // What an importer reads of the EPUB to add chapter 2 to a bundle that is
  // open already, where it opens the EPUB by its length alone and does not
  // compute the checksum of its directory: on a card of its own, with the
  // same EPUB and bundle.
  bn::test::FakeStorage card;
  ASSERT_EQ(card.Start(), bn::core::StorageStatus::kOk);
  card.Put(epub, fixture.storage.Contents(epub));
  card.Put(bundle, fixture.storage.Contents(bundle));
  std::ptrdiff_t lengthOnly = 0;
  {
    alignas(4) std::array<std::uint8_t, 4096> fileBuffer{};
    alignas(4) std::array<std::uint8_t, 4096> page{};
    bn::core::BlockFile file{fileBuffer};
    bn::epub::Bundle opened{page};
    ASSERT_EQ(file.Open(card, bundle, bn::core::OpenMode::kUpdate), bn::core::StorageStatus::kOk);
    ASSERT_EQ(opened.Open(file), bn::epub::BundleStatus::kOk);
    bn::reader::BookImporter importer(card, bn::epub::kBudgetWithoutPsram);
    const std::size_t from = card.reads.size();
    ASSERT_TRUE(importer.OpenBookOf(epub, opened.Book(), bn::reader::BookImporter::Check::kLengthOnly));
    while (importer.Step()) {
    }
    ASSERT_TRUE(importer.BeginAddingTo(opened, file));
    ASSERT_TRUE(importer.BeginChapter(1));
    while (importer.Step()) {
    }
    ASSERT_EQ(importer.CurrentState(), bn::reader::BookImporter::State::kAdding);
    lengthOnly = readsOf(card, epub, from);
  }
  ASSERT_GT(lengthOnly, 0);

  // Turning the page into the next chapter imports it. The shelf checked the
  // EPUB's directory as it opened the book, so the viewer's importer reads
  // what that importer read of the EPUB, and no more. It adds the chapter to
  // the bundle that the shelf has open, so that neither reads the bundle's
  // first page again.
  const std::size_t before = fixture.storage.reads.size();
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 2U);
  EXPECT_EQ(readsOf(fixture.storage, epub, before), lengthOnly);
  EXPECT_EQ(readsOf(fixture.storage, bundle, before, 0), 0);
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, read.

  // The bundle the viewer reads is up to date: back, and forward again.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 2U);
}

TEST(BookViewer, ChecksTheEpubAsItImportsAChapterWhereTheShelfCouldNotCheckIt) {
  const std::string epub = Fixture::EpubOf("book");
  // The reads of the EPUB as the viewer opens the book, all of them the shelf's
  // check of the EPUB, counted among all the card's reads from the start on.
  std::vector<int> checkReads;
  {
    Fixture fixture;
    fixture.EpubBook("book", epub, 3, 3, {0});
    const std::size_t before = fixture.storage.reads.size();
    fixture.Start();
    fixture.Settle();
    ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");
    for (std::size_t read = before; read < fixture.storage.reads.size(); ++read) {
      if (fixture.storage.reads[read].path == epub) {
        checkReads.push_back(static_cast<int>(read - before));
      }
    }
  }
  ASSERT_FALSE(checkReads.empty());

  // The EPUB is then the same files in another order: an EPUB of the same
  // length, but not the one the bundle was made from. The card fails each read
  // of the shelf's check in turn, so the shelf uses the bundle as it is, and
  // the importer must check the EPUB itself: it must not import the chapter
  // from this one.
  for (const int failed : checkReads) {
    Fixture fixture;
    fixture.EpubBook("book", epub, 3, 3, {0});
    const std::vector<std::uint8_t> reordered = bn::test::Epub(bn::test::BookOfChapters(3, 3, "xx", true));
    ASSERT_EQ(reordered.size(), fixture.storage.Contents(epub).size());
    fixture.storage.Put(epub, reordered);
    fixture.storage.failReadAfter = failed;
    fixture.storage.failReadCount = 1;
    fixture.Start();
    fixture.Settle();
    ASSERT_TRUE(fixture.Said("book: the card failed to read the EPUB of its bundle")) << "read " << failed << "\n"
                                                                                      << fixture.AllLines();
    ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0") << "read " << failed;

    fixture.Go(Button::kDown);
    EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNotImported) << "read " << failed;
    EXPECT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kNoEpub) << "read " << failed;
    EXPECT_TRUE(fixture.Said("book: chapter 2: the viewer could not import it (its EPUB is not on the card)"))
        << "read " << failed << "\n"
        << fixture.AllLines();
    EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported) << "read " << failed;
  }
}

TEST(BookViewer, ReadsItsBundleAgainAfterTheCardFailsAWriteOfAChaptersImport) {
  // The writes to the bundle that importing chapter 2 makes, none failing,
  // counted among all the card's writes from the press on.
  std::vector<int> bundleWrites;
  {
    Fixture fixture;
    fixture.EpubBook("book", "/books/book.epub", 3, 3, {0});
    fixture.Start();
    fixture.Settle();
    const std::size_t before = fixture.storage.written.size();
    fixture.Go(Button::kDown);
    ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0");
    for (std::size_t write = before; write < fixture.storage.written.size(); ++write) {
      if (fixture.storage.written[write].path == Fixture::BundleOf("book")) {
        bundleWrites.push_back(static_cast<int>(write - before));
      }
    }
  }
  ASSERT_GT(bundleWrites.size(), 2U);

  // The card fails each of those writes in turn: the chapter's segment, or
  // the commit, where the bundle that the shelf has open stops matching the
  // card. The viewer must read the bundle again, and show the page before
  // the chapter and the chapter itself once the reader reaches it again.
  for (const int failed : bundleWrites) {
    Fixture fixture;
    fixture.EpubBook("book", "/books/book.epub", 3, 3, {0});
    fixture.Start();
    fixture.Settle();
    fixture.storage.failWriteAfter = failed;
    fixture.Go(Button::kDown);
    EXPECT_EQ(fixture.storage.writesFailed, 1) << "write " << failed;
    EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNotImported) << "write " << failed;
    fixture.Go(Button::kUp);
    EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0") << "write " << failed << "\n" << fixture.AllLines();
    fixture.Go(Button::kDown);
    EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << "write " << failed << "\n" << fixture.AllLines();
    EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole) << "write " << failed;
  }
}

TEST(BookViewer, ImportsFirstTheChapterWhereABookWasLeft) {
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 3, 12, {0, 1, 2});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kRight);
  fixture.Go(Button::kRight);
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_EQ(fixture.LeftAt("book"), "chapter 3 at 5+0");
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 0U);

  // The bundle rebuilt from the same EPUB, with nothing imported: the place
  // still belongs to that EPUB, and the viewer imports only its chapter.
  fixture.viewer.reset();
  fixture.EpubBook("book", "/books/book.epub", 3, 12);
  fixture.StartAgain();
  EXPECT_EQ(fixture.Where(), "chapter 3 at 5+0") << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
  EXPECT_EQ(fixture.StateOf("book", 0), ChapterState::kNotImported);
  EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kWhole);
}

TEST(BookViewer, ShowsANoteForAChapterThatCannotBeImportedAndTriesAgainWhenItNextReachesIt) {
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 3, 3, {0});
  // The EPUB is removed once the viewer has listed the books.
  fixture.Start();
  ASSERT_EQ(fixture.storage.Remove("/books/book.epub"), bn::core::StorageStatus::kOk);
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");

  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNotImported);
  EXPECT_EQ(fixture.viewer->Chapter(), 1U);
  EXPECT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kNoEpub);
  EXPECT_EQ(fixture.viewer->NoteTitle(), "Chapter 2 of 3 cannot be opened");
  EXPECT_EQ(fixture.viewer->NoteText(),
            "To open this chapter, the device needs the book's EPUB file, which is not on the memory card. Copy it "
            "back to the card to keep reading.");
  EXPECT_TRUE(fixture.Said("book: chapter 2: the viewer could not import it (its EPUB is not on the card)"));
  EXPECT_TRUE(fixture.Said("book: chapter 2: the note that it is not imported (its EPUB is not on the card)"));
  // Past it, as past any note, and back to it, where the viewer tries the
  // import again.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNotImported);
  EXPECT_EQ(fixture.viewer->Chapter(), 2U);
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->Chapter(), 1U);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2 has not been imported").size(), 2U);
  // Back before it, to the chapter that is imported.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 0U);
}

TEST(BookViewer, ShowsANoteForAChapterWhereItCannotOpenTheBundleToAddToIt) {
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 3, 3, {0});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");
  // Something else has the bundle open, and a card opens a file that is open
  // for no writer.
  bn::core::FileHandle other = bn::core::kNoFile;
  ASSERT_EQ(fixture.storage.Open(Fixture::BundleOf("book"), bn::core::OpenMode::kRead, other),
            bn::core::StorageStatus::kOk);

  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNotImported);
  EXPECT_EQ(fixture.viewer->Chapter(), 1U);
  EXPECT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kFailed);
  EXPECT_EQ(fixture.viewer->NoteTitle(), "Chapter 2 of 3 cannot be opened");
  EXPECT_TRUE(fixture.Said("book: chapter 2: the viewer cannot open its bundle to add to it (failed)"))
      << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: chapter 2: the viewer could not import it (the import failed)"));
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported);

  // Once nothing else has the bundle open, the viewer imports the chapter when
  // it next reaches it.
  fixture.storage.Close(other);
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
}

// Opens a book whose first chapter is imported, and pages on into the second,
// once for each read of storage that this makes. Each time, the card fails
// `count` reads in a row, beginning with that read. The book's files are
// spread out, so that importing the chapter reads the card. Calls `check` with
// the fixture and which read failed first, and returns how many times a read
// failed.
template <typename Check>
int FailEachReadOfImportingAChapter(int count, Check check) {
  int failed = 0;
  for (int after = 0; after < 1000; ++after) {
    Fixture fixture;
    fixture.storage.Put("/books/book.epub", bn::test::Epub(bn::test::SpreadOut(bn::test::BookOfChapters(3, 5))));
    fixture.EpubBook("book", "/books/book.epub", 3, 5, {0});
    fixture.Start();
    fixture.Settle();
    EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
    fixture.storage.failReadAfter = after;
    fixture.storage.failReadCount = count;
    fixture.Go(Button::kDown);
    fixture.storage.failReadAfter = -1;
    fixture.storage.failReadCount = 1;
    if (fixture.storage.readsFailed == 0) {
      break;  // Paging on makes no more reads than `after`.
    }
    ++failed;
    // Whichever read failed, the bundle records nothing false about the chapter.
    const ChapterState state = fixture.StateOf("book", 1);
    EXPECT_TRUE(state == ChapterState::kNotImported || state == ChapterState::kWhole)
        << "read " << after << ": " << bn::epub::ChapterStateName(state);
    check(fixture, after);
  }
  return failed;
}

TEST(BookViewer, ImportsAChapterAgainWhenTheCardFailsOneReadOfItsEpub) {
  int again = 0;
  FailEachReadOfImportingAChapter(1, [&](Fixture& fixture, int after) {
    if (!fixture.Said("book: chapter 2: the card failed a read, and the importer began the chapter again")) {
      return;  // The read that failed was not of the chapter's import.
    }
    ++again;
    EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << "read " << after << "\n" << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone) << "read " << after;
    EXPECT_EQ(fixture.viewer->Lines().size(), 5U) << "read " << after;
    EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole) << "read " << after;
    EXPECT_FALSE(fixture.Said("could not")) << "read " << after << "\n" << fixture.AllLines();
  });
  EXPECT_GE(again, 1);
}

TEST(BookViewer, ShowsANoteAndRecordsNothingAboutAChapterWhenTheCardFailsTwoReadsOfItsEpub) {
  int notes = 0;
  FailEachReadOfImportingAChapter(2, [&](Fixture& fixture, int after) {
    if (fixture.viewer->PageNote() != BookViewer::Note::kNotImported ||
        fixture.viewer->WhyNotImported() != BookViewer::NotImported::kCardFailed) {
      return;  // The reads that failed were not of the chapter's import.
    }
    ++notes;
    EXPECT_EQ(fixture.viewer->Chapter(), 1U) << "read " << after;
    EXPECT_EQ(fixture.viewer->NoteTitle(), "Chapter 2 of 3 cannot be opened");
    EXPECT_EQ(fixture.viewer->NoteText(),
              "The device could not read the book's EPUB file from the memory card. Open and close the menu to try "
              "again.");
    EXPECT_TRUE(
        fixture.Said("book: chapter 2: the viewer could not import it (the card failed to read the book: failed)"))
        << "read " << after << "\n"
        << fixture.AllLines();
    EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported) << "read " << after;

    // Opening and closing the menu tries again, as the note states.
    EXPECT_TRUE(fixture.Choose({}));
    EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << "read " << after << "\n" << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone) << "read " << after;
    EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole) << "read " << after;
  });
  EXPECT_GE(notes, 1);
}

// Returns the index of the first logged line that begins with `begins`, or
// the number of lines if no line does.
std::size_t SaidAt(const Fixture& fixture, const std::string& begins) {
  const std::vector<std::string> lines = fixture.Lines();
  return static_cast<std::size_t>(
      std::find_if(lines.begin(), lines.end(),
                   [&begins](const std::string& line) { return line.starts_with(begins); }) -
      lines.begin());
}

TEST(BookViewer, FreesItsPagesMemoryToImportWhenToldToGiveItUpAndShowsNoNoteForAQuickImport) {
  // The test calls GiveUpMemoryToImport(), as the application does on a device
  // where the importer does not fit beside the viewer.
  Fixture fixture;
  fixture.giveUpMemory = true;
  fixture.EpubBook("book", "/books/book.epub", 2, 12);
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
  // The viewer frees its pages' memory, keeps the panel's, and imports the
  // chapter beside it. The import takes less than a second, so the viewer
  // shows no note before the page.
  EXPECT_EQ(fixture.viewer->PagesGivenUp(), 1U);
  EXPECT_EQ(fixture.viewer->MemoryGivenUp(), 0U);
  EXPECT_TRUE(fixture.viewer->ImportTitle().empty());
  const std::size_t givenUp = SaidAt(fixture, "book: the viewer frees its pages' memory to import the chapter");
  const std::size_t imported = SaidAt(fixture, "book: chapter 1 imported in ");
  EXPECT_LT(givenUp, imported) << fixture.AllLines();
  EXPECT_LT(imported, fixture.Lines().size()) << fixture.AllLines();
  EXPECT_EQ(fixture.Refreshes().size(), 1U);
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.viewer->PagesGivenUp(), 2U);
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 2U);
  // The panel shows the chapter's first page with a half refresh, and
  // nothing before it.
  const std::vector<RefreshMode> modes = fixture.Refreshes();
  ASSERT_EQ(modes.size(), 2U);
  EXPECT_EQ(modes[1], RefreshMode::kHalf);
  // The viewer lays out and draws pages as before.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 5+0");
  EXPECT_EQ(fixture.viewer->Lines().size(), 5U);
}

TEST(BookViewer, ShowsTheImportNoteOnceTheImportHasTakenASecondWithItsPagesMemoryFreed) {
  Fixture fixture;
  fixture.giveUpMemory = true;
  fixture.EpubBook("book", "/books/book.epub", 2, 12, {0});
  fixture.Start();
  fixture.Settle();
  // Each reading of the clock advances it a tenth of a second, so the import
  // takes seconds.
  fixture.clock.step = 100'000;
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  // The viewer draws the note with the panel's memory, which it kept.
  EXPECT_EQ(fixture.viewer->ImportTitle(), "Preparing chapter 2 of 2");
  const std::size_t givenUp = SaidAt(fixture, "book: the viewer frees its pages' memory to import the chapter");
  const std::size_t noted = SaidAt(
      fixture, "book: chapter 2: importing it is taking a while: the viewer shows the note that it is being imported");
  EXPECT_LT(givenUp, noted) << fixture.AllLines();
  EXPECT_LT(noted, fixture.Lines().size()) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->PagesGivenUp(), 1U);
  EXPECT_EQ(fixture.viewer->MemoryGivenUp(), 0U);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.viewer->Lines().size(), 5U);
}

TEST(BookViewer, StartsThePanelAgainAtThePressAfterItFailsAndShowsThePageThatWasOnItsWay) {
  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);

  // The panel accepts no rows of the page after, and fails.
  fixture.display.failWrites = true;
  fixture.Go(Button::kDown);
  const std::string after = fixture.Where();
  ASSERT_NE(after, "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kReady);
  EXPECT_FALSE(fixture.viewer->Resting());
  EXPECT_FALSE(fixture.viewer->WorkWaiting());
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(fixture.display.Count(Op::kStop), 1U);
  EXPECT_TRUE(fixture.Said("book: the panel failed: the next press starts it again")) << fixture.AllLines();
  // The viewer saves no place for the page that it did not show.
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  EXPECT_NE(fixture.LeftAt("book"), after);

  // The next press, whatever its button, starts the panel again and shows the
  // page that was on its way, with a full refresh.
  fixture.display.failWrites = false;
  const std::size_t starts = fixture.display.Count(Op::kStart);
  fixture.Go(Button::kRight);
  EXPECT_TRUE(fixture.Said("book: the panel started again")) << fixture.AllLines();
  EXPECT_EQ(fixture.display.Count(Op::kStart), starts + 1);
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_EQ(fixture.Where(), after);
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kFull);
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  EXPECT_EQ(fixture.LeftAt("book"), after);

  // Then the buttons work as before.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->Shown(), 3U);
  EXPECT_NE(fixture.Where(), after);
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kFast);
}

TEST(BookViewer, StartsThePanelAgainAtOnceForAPressMadeWhileARefreshNeverEnded) {
  Fixture reference;
  reference.Book("book", {LongChapter(), LongChapter()});
  reference.Start();
  reference.Settle();
  reference.Go(Button::kDown);

  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  // The refresh of the page after begins, and the panel never reports its end.
  fixture.Press(Button::kDown);
  fixture.TickUntilRefreshing();
  ASSERT_TRUE(fixture.display.busy);
  // The reader presses again, and sees nothing happen.
  fixture.Press(Button::kDown);
  fixture.TickWhileBusy();
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  // Once the panel gives up, it stops its controller, and the press that
  // waited starts it again.
  fixture.clock.now += bn::hw::PlanePanel::kGiveUpUs;
  fixture.TickWhileBusy();
  fixture.Settle();
  EXPECT_EQ(fixture.display.Count(Op::kStop), 1U);
  EXPECT_TRUE(fixture.Said("book: the panel failed: the next press starts it again")) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: the panel started again")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_EQ(fixture.Where(), reference.Where());
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kFull);
}

TEST(BookViewer, StartsThePanelAgainWhenAFingerOnTheTopEdgeLiftsAfterThePanelFailed) {
  Fixture reference;
  reference.Book("book", {LongChapter(), LongChapter()});
  reference.Start();
  reference.Settle();
  reference.Go(Button::kDown);

  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  // The refresh of the page after begins, and a finger lands on the top edge
  // while it is on its way.
  fixture.Press(Button::kDown);
  fixture.TickUntilRefreshing();
  ASSERT_TRUE(fixture.display.busy);
  fixture.Touch(900, 20);
  // The panel never reports the refresh's end, and gives up.
  fixture.TickWhileBusy();
  fixture.clock.now += bn::hw::PlanePanel::kGiveUpUs;
  fixture.TickWhileBusy();
  fixture.Settle();
  ASSERT_TRUE(fixture.Said("book: the panel failed: the next press starts it again")) << fixture.AllLines();
  EXPECT_FALSE(fixture.Said("book: the panel started again")) << fixture.AllLines();
  // The finger lifts: it starts the panel again, which shows the page that
  // was on its way, and turns no page more.
  fixture.Touch(900, 20, InputEventKind::kTouchLift);
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("book: the panel started again")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_EQ(fixture.Where(), reference.Where());
}

TEST(BookViewer, LaysThePageOutAgainAtTheSizeChosenWhenThePanelFailsWithTheMenuOpen) {
  // The page about the place two pages in, at the serif at 20, as closing the
  // menu with Back lays it out.
  Fixture reference;
  reference.Book("book", {LongChapter(), LongChapter()});
  reference.Start();
  reference.Settle();
  reference.Go(Button::kDown);
  reference.Go(Button::kDown);
  const std::string place = reference.Where();
  ASSERT_TRUE(reference.Choose({"Font", "Size", "20"}));

  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), place);
  ASSERT_EQ(fixture.viewer->Size(), 30);
  // The reader chooses a size, and the menu stays open.
  fixture.Go(Button::kConfirm);
  for (const std::string wanted : {"Font", "Size", "20"}) {
    for (std::size_t tries = 0; tries < fixture.viewer->ShownMenuCount() &&
                                !fixture.viewer->ShownMenuLabel(fixture.viewer->TheMenu().Mark()).starts_with(wanted);
         ++tries) {
      fixture.Go(Button::kDown);
    }
    fixture.Go(Button::kConfirm);
  }
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  ASSERT_EQ(fixture.viewer->Size(), 20);
  const std::size_t shown = fixture.viewer->Shown();

  // The panel fails to show the menu with its mark moved.
  fixture.display.failWrites = true;
  fixture.Go(Button::kDown);
  EXPECT_TRUE(fixture.Said("book: the panel failed: the next press starts it again")) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_TRUE(fixture.Said("book: the menu is closed")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Shown(), shown);

  // The next press shows the page laid out at the size chosen, not the menu.
  fixture.display.failWrites = false;
  fixture.Go(Button::kDown);
  EXPECT_TRUE(fixture.Said("book: the panel started again")) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->Shown(), shown + 1);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.viewer->Size(), 20);
  EXPECT_EQ(fixture.Where(), reference.Where());
  // The serif at 20 sets more lines to the page than the serif at 30's nine.
  EXPECT_GT(fixture.viewer->Lines().size(), 9U);
}

TEST(BookViewer, TriesToStartThePanelAgainAtEachPressUntilItStarts) {
  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  fixture.display.failWrites = true;
  fixture.Go(Button::kDown);
  ASSERT_TRUE(fixture.Said("book: the panel failed: the next press starts it again")) << fixture.AllLines();
  // The panel does not start.
  fixture.display.failWrites = false;
  fixture.display.present = false;
  fixture.Go(Button::kDown);
  EXPECT_TRUE(fixture.Said("book: the panel did not start again: the next press tries again")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kReady);
  EXPECT_FALSE(fixture.viewer->WorkWaiting());
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  // Nothing more happens until a press.
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  EXPECT_FALSE(fixture.Said("book: the panel started again")) << fixture.AllLines();
  // It starts at the next.
  fixture.display.present = true;
  fixture.Go(Button::kDown);
  EXPECT_TRUE(fixture.Said("book: the panel started again")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_NE(fixture.Where(), "chapter 1 at 0+0");
}

TEST(BookViewer, SleepsWithThePanelDownAndKeepsThePlaceOfThePageShown) {
  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  const std::string where = fixture.Where();
  ASSERT_NE(where, "chapter 1 at 0+0");
  fixture.display.failWrites = true;
  fixture.Go(Button::kDown);
  ASSERT_TRUE(fixture.Said("book: the panel failed: the next press starts it again")) << fixture.AllLines();
  // While the panel is down, the viewer saves the place of the page shown
  // when it is due.
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  EXPECT_EQ(fixture.LeftAt("book"), where);
  // Power, with no panel to put to sleep.
  const std::size_t sleeps = fixture.display.Count(Op::kSleep);
  fixture.viewer->Sleep();
  EXPECT_TRUE(fixture.viewer->WorkWaiting());
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kAsleep);
  EXPECT_TRUE(fixture.viewer->Resting());
  EXPECT_EQ(fixture.display.Count(Op::kSleep), sleeps);
  EXPECT_TRUE(fixture.Said("book: the panel is down: the device sleeps without it")) << fixture.AllLines();
  EXPECT_EQ(fixture.LeftAt("book"), where);
}

TEST(BookViewer, FinishesAnImportWhoseNoteThePanelFailedToShowAndShowsItsPageAtTheNextPress) {
  Fixture fixture;
  fixture.giveUpMemory = true;
  fixture.EpubBook("book", "/books/book.epub", 2, 12, {0});
  fixture.Start();
  fixture.Settle();
  // The import takes seconds, so the viewer shows its note, which the panel
  // fails to show.
  fixture.clock.step = 100'000;
  fixture.display.failWrites = true;
  fixture.Go(Button::kRight);
  const std::size_t failed = SaidAt(fixture, "book: the panel failed: the next press starts it again");
  const std::size_t noted = SaidAt(
      fixture, "book: chapter 2: importing it is taking a while: the viewer shows the note that it is being imported");
  EXPECT_LT(noted, failed) << fixture.AllLines();
  EXPECT_LT(failed, fixture.Lines().size()) << fixture.AllLines();
  // The import continued, and the chapter is imported.
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kReady);
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(fixture.LinesThatBegin("book: the panel failed").size(), 1U) << fixture.AllLines();
  fixture.display.failWrites = false;
  fixture.Go(Button::kDown);
  EXPECT_TRUE(fixture.Said("book: the panel started again")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
}

TEST(BookViewer, FreesAllItsMemoryAfterShowingTheNoteWhereTheImporterDoesNotFitBesideThePanel) {
  Fixture fixture;
  fixture.giveUpMemory = true;
  // A budget that no heap can provide, so that the importer fits neither
  // beside the panel's memory nor in all the memory the viewer can free. It
  // is far more than the address space of any desktop, so the allocation
  // fails at once on every one. A smaller size that one system reserves
  // without backing it, as macOS does, would succeed there, and the
  // importer would then fill it with zeros until the system stopped it.
  constexpr std::size_t kNoHeapHasIt = std::size_t{1} << 62U;
  fixture.budget = bn::epub::MemoryBudget{.packageBytes = kNoHeapHasIt, .xmlBytes = 24576, .rulesBytes = 24576};
  fixture.EpubBook("book", "/books/book.epub", 2, 12, {0});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kRight);
  // The viewer frees its pages' memory and tries the importer beside the
  // panel; then shows the note at once, frees all its memory and tries
  // again; and then shows the note that there is not the memory.
  const std::size_t pages = SaidAt(fixture, "book: the viewer frees its pages' memory to import the chapter");
  const std::size_t noted =
      SaidAt(fixture, "book: chapter 2: the viewer shows the note before it frees its memory to import the chapter");
  const std::size_t all = SaidAt(fixture, "book: the viewer frees all the memory it can to import the chapter");
  EXPECT_LT(pages, noted) << fixture.AllLines();
  EXPECT_LT(noted, all) << fixture.AllLines();
  EXPECT_LT(all, fixture.Lines().size()) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->PagesGivenUp(), 1U);
  EXPECT_EQ(fixture.viewer->MemoryGivenUp(), 1U);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNotImported);
  EXPECT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kNoMemory);
  // The viewer allocated its memory again, and lays out and draws the
  // chapter before as before.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.viewer->Chapter(), 0U);
  EXPECT_FALSE(fixture.viewer->Lines().empty());
}

TEST(BookViewer, ReportsThatAChapterIsBeingImportedOnceTheImportHasTakenASecond) {
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 2, 12, {0});
  fixture.Start();
  fixture.Settle();
  // Each reading of the clock advances it a tenth of a second, so the import
  // takes seconds.
  fixture.clock.step = 100'000;
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.viewer->ImportTitle(), "Preparing chapter 2 of 2");
  EXPECT_TRUE(fixture.Said(
      "book: chapter 2: importing it is taking a while: the viewer shows the note that it is being imported"));
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.viewer->Lines().size(), 5U);
}

TEST(BookViewer, CancelsAChapterImportForAPressTheOtherWay) {
  Fixture fixture;
  // Chapters of a page each.
  fixture.EpubBook("book", "/books/book.epub", 2, 5, {0});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");
  const std::size_t shown = fixture.viewer->Shown();
  fixture.clock.step = 100'000;
  fixture.Press(Button::kDown);
  // Runs turns of the viewer until it has drawn the note that the chapter is
  // being imported.
  for (int turn = 0; turn < 1000 && fixture.viewer->ImportTitle().empty(); ++turn) {
    fixture.viewer->Tick();
  }
  ASSERT_TRUE(fixture.viewer->Importing());
  ASSERT_FALSE(fixture.viewer->ImportTitle().empty());
  fixture.Press(Button::kUp);
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->Importing());
  EXPECT_TRUE(fixture.Said("book: a press the other way cancels the chapter's import"));
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 0U);
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported);
  // The note that the chapter was being imported was on the panel, so the
  // viewer shows the page shown before it again.
  EXPECT_EQ(fixture.viewer->Shown(), shown + 1);
  // And the viewer imports it when a press next reaches it.
  fixture.clock.step = SteppingClock{}.step;
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
}

// ---- Chapters imported ahead ----

using ImportReach = BookViewer::ImportReach;

// Lets the page shown rest until the viewer may import ahead, and runs turns
// of the loop, with the panel at rest, until the viewer has begun importing.
void RestUntilImportingAhead(Fixture& fixture) {
  fixture.clock.now += BookViewer::kImportAheadAfterUs;
  for (int turn = 0; turn < 100000 && !fixture.viewer->ImportingAhead(); ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
}

// Runs `turns` turns of the loop, with the panel at rest, where each reading
// of the clock advances it 10 ms: one step of the importer to a turn.
void TickSlowly(Fixture& fixture, int turns) {
  fixture.clock.step = 10'000;
  for (int turn = 0; turn < turns; ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  fixture.clock.step = SteppingClock{}.step;
}

// Runs turns of the loop, as TickSlowly() does, until the importer has written
// part of a chapter into the bundle of the book `name`, whose size was `made`.
void TickUntilWritten(Fixture& fixture, const std::string& name, std::size_t made) {
  const std::string bundle = Fixture::BundleOf(name);
  fixture.clock.step = 10'000;
  for (int turn = 0; turn < 10000 && fixture.storage.Contents(bundle).size() == made; ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  fixture.clock.step = SteppingClock{}.step;
}

// How many of the lines logged are `line`, and nothing more.
std::size_t CountSaid(const Fixture& fixture, const std::string& line) {
  const std::vector<std::string> lines = fixture.Lines();
  return static_cast<std::size_t>(std::count(lines.begin(), lines.end(), line));
}

TEST(BookViewer, ImportsTheNextChapterAheadOnceThePageHasRestedAndReachesItWithNoImportAtThePress) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kNextChapter;
  // Chapters of a page each, of which only the first is imported.
  fixture.EpubBook("book", "/books/book.epub", 3, 5, {0});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
  // The viewer imports nothing ahead until the page has rested for
  // kImportAheadAfterUs, and has no work waiting meanwhile.
  fixture.Wait(BookViewer::kImportAheadAfterUs / 2);
  EXPECT_FALSE(fixture.Said("imports it ahead")) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->WorkWaiting());
  fixture.Wait(BookViewer::kImportAheadAfterUs / 2);
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: chapter 2 has not been imported: the viewer imports it ahead"));
  EXPECT_TRUE(fixture.Said("book: chapter 2 imported in "));
  // Only the chapter that Down reaches.
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
  EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kNotImported);
  EXPECT_FALSE(fixture.viewer->ImportingAhead());
  // The page stays, the panel shows nothing more, and the importer fits beside
  // the viewer's memory.
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.Refreshes().size(), 1U);
  EXPECT_EQ(fixture.viewer->PagesGivenUp(), 0U);
  EXPECT_EQ(fixture.viewer->MemoryGivenUp(), 0U);
  // Down shows the chapter's first page with no import at the press.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(CountSaid(fixture, "book: chapter 2 has not been imported: the viewer imports it"), 0U);
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
  // The viewer imports the chapter after it ahead in turn.
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 2U) << fixture.AllLines();
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0");
  // From the book's last chapter there is nothing to import ahead.
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 2U);
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, read.
}

TEST(BookViewer, ImportsTheRestOfTheBookAheadOutwardFromTheChapterShownWithTheEpubOpenedOnce) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  // Chapters of a page each, of which only the third is imported, where the
  // book was left.
  fixture.EpubBook("book", "/books/book.epub", 5, 5, {2});
  SavedPlace place;
  bn::epub::PlaceTheBook(fixture.AboutOf("book"), place);
  place.chapter = 2;
  ASSERT_EQ(bn::core::MakeDirectories(fixture.storage, bn::reader::kPlaceFolder), bn::core::StorageStatus::kOk);
  bn::epub::PlaceFile file(fixture.storage);
  ASSERT_EQ(file.Write(Fixture::PlaceOf("book"), place), bn::epub::PlaceStatus::kOk);
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 3 at 0+0") << fixture.AllLines();
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 4U) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->ImportingAhead());
  // The chapters after the one shown, nearest first, then those before it,
  // with the EPUB opened once.
  std::vector<std::string> imports;
  for (const std::string& line : fixture.LinesThatBegin("book: chapter ")) {
    // The time that each import took differs from one run to the next.
    if (const std::size_t took = line.find(" imported in "); took != std::string::npos) {
      imports.push_back(line.substr(0, took + 12));
    } else if (line.find(" the viewer imports it ") != std::string::npos) {
      imports.push_back(line);
    }
  }
  EXPECT_EQ(imports, (std::vector<std::string>{
                         "book: chapter 4 has not been imported: the viewer imports it ahead",
                         "book: chapter 4: the viewer imports it from /books/book.epub",
                         "book: chapter 4 imported in",
                         "book: chapter 5 has not been imported: the viewer imports it ahead",
                         "book: chapter 5 imported in",
                         "book: chapter 2 has not been imported: the viewer imports it ahead",
                         "book: chapter 2 imported in",
                         "book: chapter 1 has not been imported: the viewer imports it ahead",
                         "book: chapter 1 imported in",
                     }))
      << fixture.AllLines();
  for (std::size_t chapter = 0; chapter < 5; ++chapter) {
    EXPECT_EQ(fixture.StateOf("book", chapter), ChapterState::kWhole) << "chapter " << chapter + 1;
  }
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0");
  EXPECT_EQ(fixture.Refreshes().size(), 1U);
  // Every chapter is imported: the viewer has nothing more to do ahead.
  EXPECT_FALSE(fixture.viewer->WorkWaiting());
  const std::size_t said = fixture.Lines().size();
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.Lines().size(), said) << fixture.AllLines();
  // Down and Up reach chapters with no import at the press.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 4 at 0+0");
  fixture.Go(Button::kUp);
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 4U);
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, read.
}

TEST(BookViewer, ShowsThePageWrittenAheadForDownDuringAnImportAheadWithItsPagesMemoryFreed) {
  // The same presses with an import ahead and without one: the same pages,
  // and the same panel after each press.
  std::array<std::vector<std::string>, 2> where;
  std::array<std::vector<std::vector<std::uint8_t>>, 2> glass;
  for (std::size_t run = 0; run < 2; ++run) {
    Fixture fixture;
    fixture.importAhead = run == 1 ? ImportReach::kRestOfBook : ImportReach::kNothing;
    fixture.drawAhead = true;
    fixture.giveUpMemory = true;
    // A first chapter, imported, and a second that is not, each long enough
    // that the importer writes pages of its segment before it commits it.
    fixture.EpubBook("book", "/books/book.epub", 2, 600, {0});
    const std::size_t made = fixture.storage.Contents(Fixture::BundleOf("book")).size();
    fixture.Start();
    fixture.Settle();
    const auto keep = [&] {
      where[run].push_back(fixture.Where());
      glass[run].push_back(fixture.display.shownLevels);
    };
    keep();
    if (run == 1) {
      RestUntilImportingAhead(fixture);
      ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
      EXPECT_EQ(fixture.viewer->PagesGivenUp(), 1U);
      TickUntilWritten(fixture, "book", made);
      ASSERT_GT(fixture.storage.Contents(Fixture::BundleOf("book")).size(), made);
      ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
    }
    fixture.Go(Button::kDown);
    keep();
    if (run == 1) {
      // The panel showed the page that it had written ahead, and the import
      // waits for the next rest.
      EXPECT_TRUE(fixture.Said("book: Down shows the page written ahead, and the import ahead waits"))
          << fixture.AllLines();
      EXPECT_TRUE(fixture.viewer->ImportingAhead());
      fixture.Wait(BookViewer::kImportAheadAfterUs);
      EXPECT_FALSE(fixture.viewer->ImportingAhead());
      EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
      EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), 0U);
      EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
    }
    for (const Button button : {Button::kDown, Button::kRight, Button::kUp, Button::kDown, Button::kDown}) {
      fixture.Go(button);
      keep();
    }
    EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U) << fixture.AllLines();
    EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
    EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, read.
  }
  ASSERT_EQ(where[0].size(), where[1].size());
  for (std::size_t i = 0; i < where[0].size(); ++i) {
    EXPECT_EQ(where[1][i], where[0][i]) << "after press " << i;
    EXPECT_TRUE(glass[1][i] == glass[0][i]) << "after press " << i << ", at " << where[0][i];
  }
}

TEST(BookViewer, FreesTheImporterBeforeTheNextChapterOnceDownHasShownThePageWrittenAhead) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  fixture.drawAhead = true;
  fixture.giveUpMemory = true;
  // A first chapter, imported, and two that are not, each long enough that
  // the importer writes pages of its segment before it commits it.
  fixture.EpubBook("book", "/books/book.epub", 3, 600, {0});
  const std::size_t made = fixture.storage.Contents(Fixture::BundleOf("book")).size();
  fixture.Start();
  fixture.Settle();
  RestUntilImportingAhead(fixture);
  TickUntilWritten(fixture, "book", made);
  ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
  fixture.Go(Button::kDown);
  ASSERT_TRUE(fixture.Said("book: Down shows the page written ahead, and the import ahead waits"))
      << fixture.AllLines();
  // At the next rest, the viewer imports the rest of chapter 2, frees the
  // importer and allocates its pages' memory again before chapter 3, lays out
  // the pages around the page shown ahead again, and then imports chapter 3
  // with its pages' memory freed again.
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 2U) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->PagesGivenUp(), 2U);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2: the viewer imports it from ").size(), 1U);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 3: the viewer imports it from ").size(), 1U);
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
  EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kWhole);
  // With every chapter imported, the viewer allocated its pages' memory
  // again, and Down shows the page after, laid out and drawn ahead.
  EXPECT_FALSE(fixture.viewer->ImportingAhead());
  ASSERT_EQ(fixture.Where(), "chapter 1 at 5+0");
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 10+0");
  const std::string page = fixture.LinesThatBegin("book: chapter 1 at 10+0").back();
  EXPECT_NE(page.find("(laid out ahead in "), std::string::npos) << page;
  EXPECT_NE(page.find("(drawn ahead in "), std::string::npos) << page;
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
}

TEST(BookViewer, AbandonsAnImportAheadForUpWithItsPagesMemoryFreedAndBeginsItAgainAtTheNextRest) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  fixture.drawAhead = true;
  fixture.giveUpMemory = true;
  fixture.EpubBook("book", "/books/book.epub", 2, 12, {0});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 5+0");
  RestUntilImportingAhead(fixture);
  TickSlowly(fixture, 5);
  ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_TRUE(fixture.Said("book: chapter 2: a press abandons its import ahead")) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->ImportingAhead());
  EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), 1U);
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 0U);
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported);
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, read.
  // The viewer begins the import again at the next rest, from its start.
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
}

TEST(BookViewer, GoesOnWithAnImportAheadForDownFromTheChaptersLastPage) {
  for (const bool giveUp : {false, true}) {
    Fixture fixture;
    fixture.importAhead = ImportReach::kRestOfBook;
    fixture.drawAhead = true;
    fixture.giveUpMemory = giveUp;
    // Chapters of a page each.
    fixture.EpubBook("book", "/books/book.epub", 2, 5, {0});
    fixture.Start();
    fixture.Settle();
    ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");
    RestUntilImportingAhead(fixture);
    TickSlowly(fixture, 5);
    ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
    fixture.Go(Button::kDown);
    // The reader waits only for what is left of the import.
    EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
    EXPECT_TRUE(fixture.Said("book: chapter 2: the viewer goes on with its import ahead")) << fixture.AllLines();
    EXPECT_TRUE(fixture.Said("book: chapter 2 imported in ")) << fixture.AllLines();
    EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2 has not been imported").size(), 1U);
    EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), 0U);
    EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
    EXPECT_EQ(fixture.viewer->PagesGivenUp(), giveUp ? 1U : 0U);
    EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kHalf);
    EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
    EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, read.
  }
}

TEST(BookViewer, ShowsNothingWhenAnImportAheadFailsAndTheNoteWhenTheReaderReachesTheChapter) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  fixture.EpubBook("book", "/books/book.epub", 3, 3, {0});
  // The EPUB is removed once the viewer has listed the books.
  fixture.Start();
  ASSERT_EQ(fixture.storage.Remove("/books/book.epub"), bn::core::StorageStatus::kOk);
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");
  const std::size_t shown = fixture.viewer->Shown();
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_TRUE(fixture.Said("book: chapter 2: the viewer could not import it (its EPUB is not on the card)"))
      << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Shown(), shown);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  // Without its EPUB, no chapter of the book can be imported: the viewer
  // imports nothing more ahead while the book is open.
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2 has not been imported").size(), 1U);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 3 has not been imported").size(), 0U);
  // The import at the press fails too, and shows its note at the chapter.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNotImported);
  EXPECT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kNoEpub);
  EXPECT_EQ(
      fixture.LinesThatBegin("book: chapter 2: the viewer could not import it (its EPUB is not on the card)").size(),
      2U);
}

TEST(BookViewer, ImportsTheOtherChaptersAheadWhereOneFailsAndThatOneWhenTheReaderReachesIt) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  // Chapters of a page each, of which only the first is imported.
  fixture.EpubBook("book", "/books/book.epub", 3, 5, {0});
  fixture.Start();
  fixture.Settle();
  // Once the viewer has saved the page's place and its settings, the card
  // fails the next write, which is the import's.
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_FALSE(fixture.viewer->ImportingAhead());
  fixture.storage.failWriteAfter = 0;
  const std::size_t shown = fixture.viewer->Shown();
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.storage.writesFailed, 1);
  EXPECT_TRUE(fixture.Said("book: chapter 2: the viewer could not import it (")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Shown(), shown);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  // The viewer goes on with the next chapter, and does not try chapter 2
  // ahead again.
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
  EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kWhole);
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2 has not been imported").size(), 1U) << fixture.AllLines();
  // The import at the press imports it.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 2U);
}

TEST(BookViewer, HoldsAPressUntilTheShelfHasOpenedTheBundleAgainAfterACommitAheadFails) {
  for (const bool giveUp : {false, true}) {
    Fixture fixture;
    fixture.importAhead = ImportReach::kRestOfBook;
    fixture.giveUpMemory = giveUp;
    // Chapters of a page each, of which only the first is imported.
    fixture.EpubBook("book", "/books/book.epub", 3, 5, {0});
    fixture.Start();
    fixture.Settle();
    // Once the viewer has saved the page's place and its settings, the card
    // fails every sync, the first of which is the commit's.
    fixture.Wait(BookViewer::kSaveAfterUs + 1000);
    ASSERT_FALSE(fixture.viewer->ImportingAhead());
    fixture.storage.failSyncs = true;
    RestUntilImportingAhead(fixture);
    ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
    const std::string failed = "book: chapter 2: the viewer could not import it (";
    for (int turn = 0; turn < 10000 && !fixture.Said(failed); ++turn) {
      fixture.display.busy = false;
      fixture.viewer->Tick();
    }
    ASSERT_TRUE(fixture.Said(failed)) << fixture.AllLines();
    fixture.storage.failSyncs = false;
    // The commit that failed closed the bundle, and the shelf opens it again:
    // a press made meanwhile waits until it has.
    EXPECT_FALSE(fixture.viewer->ImportingAhead());
    EXPECT_TRUE(fixture.viewer->WorkWaiting());
    EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
    fixture.Go(Button::kDown);
    // The bundle records nothing of the chapter, which the viewer imports at
    // the press.
    EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
    EXPECT_EQ(CountSaid(fixture, "book: chapter 2 has not been imported: the viewer imports it"), 1U)
        << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
    EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
    // The viewer goes on with the next chapter ahead at the next rest.
    fixture.Wait(BookViewer::kImportAheadAfterUs);
    EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
    EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kWhole);
    EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2: the viewer could not import it").size(), 1U);
    EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, read.
  }
}

TEST(BookViewer, ImportsNothingMoreAheadForABookTooLargeForTheImportersMemory) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  fixture.budget = bn::epub::MemoryBudget{.packageBytes = 64, .xmlBytes = 24576, .rulesBytes = 64};
  // A bundle made elsewhere, with the first and the third chapters imported.
  fixture.EpubBook("book", "/books/book.epub", 4, 5, {0, 2});
  fixture.Start();
  fixture.Settle();
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_TRUE(
      fixture.Said("book: chapter 2: the viewer could not import it (the book is too large for the "
                   "importer's memory: the importer cannot read the book's package, no memory)"))
      << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  // Past chapter 2, whose import at the press fails the same way, to chapter
  // 3: the viewer does not try chapter 4 ahead.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kTooLarge);
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0") << fixture.AllLines();
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 4 has not been imported").size(), 0U) << fixture.AllLines();
}

TEST(BookViewer, AbandonsAnImportAheadToSleep) {
  for (const bool giveUp : {false, true}) {
    Fixture fixture;
    fixture.importAhead = ImportReach::kRestOfBook;
    fixture.giveUpMemory = giveUp;
    fixture.EpubBook("book", "/books/book.epub", 2, 12, {0});
    fixture.Start();
    fixture.Settle();
    RestUntilImportingAhead(fixture);
    TickSlowly(fixture, 5);
    ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
    fixture.viewer->Sleep();
    fixture.Settle();
    EXPECT_EQ(fixture.viewer->CurrentState(), State::kAsleep);
    EXPECT_TRUE(fixture.Said("book: sleep abandons the import ahead")) << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), 1U);
    EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported);
    EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, read.
  }
}

TEST(BookViewer, IsIdleWhileAPageRestsBeforeAnImportAheadAndNotWhileItImports) {
  for (const bool giveUp : {false, true}) {
    Fixture fixture;
    fixture.importAhead = ImportReach::kRestOfBook;
    fixture.giveUpMemory = giveUp;
    // A first chapter, imported, and a second that is not, long enough that
    // its import takes many steps.
    fixture.EpubBook("book", "/books/book.epub", 2, 600, {0});
    fixture.Start();
    fixture.Settle();
    // Once the page's place is saved, the page rests: the device may sleep
    // lightly until the viewer begins to import ahead.
    fixture.Wait(BookViewer::kSaveAfterUs + 1000);
    ASSERT_FALSE(fixture.viewer->ImportingAhead());
    EXPECT_TRUE(fixture.viewer->Idle()) << "giveUp " << giveUp;
    // While the viewer imports ahead, it is not idle.
    RestUntilImportingAhead(fixture);
    ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
    EXPECT_FALSE(fixture.viewer->Idle()) << "giveUp " << giveUp;
    TickSlowly(fixture, 5);
    ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
    EXPECT_FALSE(fixture.viewer->Idle()) << "giveUp " << giveUp;
    // Once every chapter is imported, and without PSRAM the finder has opened
    // the chapter shown again, it is idle again.
    fixture.Settle();
    EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
    EXPECT_TRUE(fixture.viewer->Idle()) << "giveUp " << giveUp;
  }
}

TEST(BookViewer, AbandonsAnImportAheadForAnotherBookChosenInTheMenu) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  // A book whose second chapter is long enough that the importer writes pages
  // of its segment before it commits it, and a book with every chapter
  // imported.
  fixture.EpubBook("a-book", "/books/a-book.epub", 2, 600, {0});
  fixture.EpubBook("b-book", "/books/b-book.epub", 2, 5, {0, 1});
  const std::size_t made = fixture.storage.Contents(Fixture::BundleOf("a-book")).size();
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Book(), 0U);
  RestUntilImportingAhead(fixture);
  TickUntilWritten(fixture, "a-book", made);
  ASSERT_GT(fixture.storage.Contents(Fixture::BundleOf("a-book")).size(), made);
  ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
  // The importer fits beside the viewer's memory, so the press that opens the
  // menu pauses the import, and choosing the other book abandons it.
  ASSERT_TRUE(fixture.Choose({"Books", "b-book"}));
  EXPECT_EQ(fixture.viewer->Book(), 1U);
  EXPECT_TRUE(fixture.Said("book: chapter 2: a press pauses its import ahead")) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: another book abandons the import ahead")) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->ImportingAhead());
  EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), 1U);
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 0U);
  // The first book's bundle counts nothing that the importer wrote, and the
  // only file open is the other book's bundle.
  EXPECT_EQ(fixture.StateOf("a-book", 1), ChapterState::kNotImported);
  EXPECT_EQ(fixture.storage.OpenCount(), 1);
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
}

TEST(BookViewer, AbandonsAnImportAheadWhereAPressReachesAnotherChapterThatHasNotBeenImported) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  // Chapters long enough that the importer writes pages of the segment before
  // it commits the chapter, of which only the third is imported, where the
  // book was left.
  fixture.EpubBook("book", "/books/book.epub", 4, 600, {2});
  const std::size_t made = fixture.storage.Contents(Fixture::BundleOf("book")).size();
  SavedPlace place;
  bn::epub::PlaceTheBook(fixture.AboutOf("book"), place);
  place.chapter = 2;
  ASSERT_EQ(bn::core::MakeDirectories(fixture.storage, bn::reader::kPlaceFolder), bn::core::StorageStatus::kOk);
  bn::epub::PlaceFile file(fixture.storage);
  ASSERT_EQ(file.Write(Fixture::PlaceOf("book"), place), bn::epub::PlaceStatus::kOk);
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 3 at 0+0") << fixture.AllLines();
  // The viewer imports chapter 4 ahead first.
  RestUntilImportingAhead(fixture);
  TickUntilWritten(fixture, "book", made);
  ASSERT_GT(fixture.storage.Contents(Fixture::BundleOf("book")).size(), made);
  ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
  // Up from the chapter's first page reaches chapter 2, which has not been
  // imported either. The viewer has one importer: it abandons the import
  // ahead, and imports chapter 2 at the press.
  fixture.Go(Button::kUp);
  EXPECT_TRUE(
      fixture.Said("book: chapter 2 has not been imported either: the viewer abandons the import ahead of chapter 4"))
      << fixture.AllLines();
  EXPECT_TRUE(fixture.Where().starts_with("chapter 2 at ")) << fixture.Where();
  EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), 1U);
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 0U);
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
  EXPECT_EQ(fixture.StateOf("book", 3), ChapterState::kNotImported);
  // At the next rest, the viewer imports chapter 4 ahead again, from its
  // start, and then chapter 1.
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 2U) << fixture.AllLines();
  EXPECT_EQ(fixture.StateOf("book", 3), ChapterState::kWhole);
  EXPECT_EQ(fixture.StateOf("book", 0), ChapterState::kWhole);
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, read.
}

TEST(BookViewer, TurnsPagesWhileAPressPausesAnImportAheadThatHasWrittenPartOfTheChapter) {
  // The importer fits beside the viewer's memory, so a press pauses the import
  // ahead, and the finder reads the chapter shown through the file that the
  // importer writes the next chapter through. The pages are those that a
  // viewer shows of the same book imported at the press.
  std::array<std::vector<std::string>, 2> where;
  std::array<std::vector<std::vector<std::uint8_t>>, 2> glass;
  for (std::size_t run = 0; run < 2; ++run) {
    Fixture fixture;
    fixture.importAhead = run == 1 ? ImportReach::kRestOfBook : ImportReach::kNothing;
    fixture.drawAhead = true;
    // Chapters long enough that the importer writes pages of the segment
    // before it commits the chapter.
    fixture.EpubBook("book", "/books/book.epub", 2, 600, {0});
    const std::size_t made = fixture.storage.Contents(Fixture::BundleOf("book")).size();
    fixture.Start();
    fixture.Settle();
    const auto keep = [&] {
      where[run].push_back(fixture.Where());
      glass[run].push_back(fixture.display.shownLevels);
    };
    keep();
    if (run == 1) {
      RestUntilImportingAhead(fixture);
      TickUntilWritten(fixture, "book", made);
      ASSERT_GT(fixture.storage.Contents(Fixture::BundleOf("book")).size(), made);
      ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
    }
    for (const Button button : {Button::kDown, Button::kDown, Button::kUp}) {
      fixture.Go(button);
      keep();
    }
    if (run == 1) {
      // The viewer has the bundle open for update meanwhile, so the test cannot
      // open it to read the chapter's record.
      EXPECT_TRUE(fixture.Said("book: chapter 2: a press pauses its import ahead")) << fixture.AllLines();
      EXPECT_TRUE(fixture.viewer->ImportingAhead());
      // At the next rest, the import goes on and commits the chapter.
      fixture.Wait(BookViewer::kImportAheadAfterUs);
      EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
      EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), 0U);
      EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
    }
    for (const Button button : {Button::kDown, Button::kRight, Button::kDown, Button::kDown, Button::kUp}) {
      fixture.Go(button);
      keep();
    }
    EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U) << fixture.AllLines();
    EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
    EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, read.
  }
  ASSERT_EQ(where[0].size(), where[1].size());
  for (std::size_t i = 0; i < where[0].size(); ++i) {
    EXPECT_EQ(where[1][i], where[0][i]) << "after press " << i;
    EXPECT_TRUE(glass[1][i] == glass[0][i]) << "after press " << i << ", at " << where[0][i];
  }
}

TEST(BookViewer, ImportsTheRestOfTheBookAheadOfATour) {
  Fixture touring;
  touring.tour = true;
  touring.importAhead = ImportReach::kRestOfBook;
  touring.drawAhead = true;
  touring.giveUpMemory = true;
  // Chapters of a page each, of which only the first is imported: the tour's
  // six pages forward reach each of them.
  touring.EpubBook("book", "/books/book.epub", 4, 5, {0});
  touring.Start();
  touring.Settle();
  ASSERT_TRUE(touring.viewer->TourDone()) << touring.AllLines();
  // The tour waits for no rest before an import ahead, and requests the next
  // page only once the import is over: the viewer imports every chapter
  // before the tour's first page turn, with the EPUB opened once.
  EXPECT_EQ(touring.viewer->ChaptersImportedAhead(), 3U) << touring.AllLines();
  EXPECT_EQ(touring.viewer->ChaptersImported(), 3U);
  EXPECT_EQ(touring.viewer->ImportsAheadAbandoned(), 0U);
  EXPECT_EQ(touring.viewer->PagesGivenUp(), 1U);
  EXPECT_EQ(touring.LinesThatBegin("book: chapter 2: the viewer imports it from ").size(), 1U);
  for (const int chapter : {2, 3, 4}) {
    EXPECT_EQ(CountSaid(touring,
                        "book: chapter " + std::to_string(chapter) + " has not been imported: the viewer imports it"),
              0U);
  }
}

TEST(BookViewer, MakesTheBundleOfAnEpubThatHasNoneAsItOpensTheBook) {
  Fixture fixture;
  // Chapters of a page each.
  fixture.storage.Put("/books/book.epub", bn::test::Epub(bn::test::BookOfChapters(3, 5)));
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Books(), (std::vector<std::string>{"book.epub"}));
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Lines().size(), 5U);
  EXPECT_EQ(fixture.viewer->BooksMade(), 1U);
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
  EXPECT_TRUE(fixture.Said("book: book.epub: no bundle yet: the viewer makes a bundle from its EPUB"));
  EXPECT_TRUE(fixture.Said("book: book.epub: the viewer makes its bundle from /books/book.epub"));
  EXPECT_TRUE(fixture.Said("book: book.epub: its bundle made in ")) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said(" ms, of 3 documents, none imported yet"));
  EXPECT_EQ(fixture.StateOf("book", 0), ChapterState::kWhole);
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported);
  // What made it, and when its EPUB was last written, as the card records it.
  const bn::epub::BundleBook about = fixture.AboutOf("book");
  EXPECT_EQ(std::string(about.madeBy.data()), "book viewer");
  EXPECT_EQ(about.epubModified, fixture.storage.entries.at("/books/book.epub").modified);
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, read.

  // Forward into the next chapter, which the viewer imports when the press
  // reaches it.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  // At the next start it is a book like any other: the viewer opens it where it
  // was left and does not rebuild it.
  fixture.StartAgain();
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.viewer->BooksMade(), 0U);
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
}

TEST(BookViewer, RebuildsABundleOfAnotherVersionFromItsEpubAndOpensItWhereItWasLeft) {
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 3, 12, {0, 1, 2});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kRight);
  fixture.Go(Button::kRight);
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_EQ(fixture.LeftAt("book"), "chapter 3 at 5+0");

  // The bundle is of another version of the format, and the EPUB has been
  // copied to the card again, so that the card records another time for it than
  // the bundle and the place do.
  fixture.viewer.reset();
  fixture.OtherVersion("book");
  fixture.storage.entries.at("/books/book.epub").modified += 510;
  fixture.StartAgain();
  EXPECT_EQ(fixture.Where(), "chapter 3 at 5+0") << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->BooksMade(), 1U);
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
  EXPECT_TRUE(
      fixture.Said("book: book.epub: the viewer cannot use its bundle (unsupported version): the viewer makes a bundle "
                   "from its EPUB"));
  EXPECT_TRUE(fixture.Said("book: where it was left: chapter 3 at 5+0"));
  EXPECT_EQ(fixture.StateOf("book", 0), ChapterState::kNotImported);
  EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kWhole);
}

TEST(BookViewer, RebuildsTheBundleWhereItsEpubHasChanged) {
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 2, 5, {0, 1});
  // Another book, of four chapters, in its place.
  fixture.storage.Put("/books/book.epub", bn::test::Epub(bn::test::BookOfChapters(4, 5)));
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->BooksMade(), 1U);
  EXPECT_TRUE(
      fixture.Said("book: book.epub: its EPUB has changed since its bundle was made: the viewer makes a bundle from "
                   "its EPUB"))
      << fixture.AllLines();
  for (int chapter = 0; chapter < 3; ++chapter) {
    fixture.Go(Button::kRight);
  }
  EXPECT_EQ(fixture.Where(), "chapter 4 at 0+0");
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 4U);
}

TEST(BookViewer, RebuildsABundleWithATableThatDoesNotMatchItsChecksum) {
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 3, 5, {0, 1});
  // One bit changes of the checksum that the bundle records for the third
  // chapter's file in the EPUB. The importer would find that the file does not
  // match it, and record the chapter as cut short, for good.
  ASSERT_TRUE(bn::test::FlipTableBit(fixture.storage, Fixture::BundleOf("book"), bn::epub::BundleTable::kSpine,
                                     (2 * bn::epub::kBundleFileBytes) + 12));
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->BooksMade(), 1U);
  EXPECT_TRUE(
      fixture.Said("book: the spine table of its bundle does not match its checksum; the bundle must be made again"))
      << fixture.AllLines();
  EXPECT_TRUE(
      fixture.Said("book: book.epub: the viewer cannot use its bundle (damaged): the viewer makes a bundle from its "
                   "EPUB"));
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  fixture.Go(Button::kRight);
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0");
  EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kWhole);
}

TEST(BookViewer, TellsTheReaderToMakeRoomWhenTheCardIsFull) {
  // A book with its first chapter imported, on a card with no room for more.
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 3, 5, {0});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->HasPage());
  fixture.storage.failWrites = bn::core::StorageStatus::kNoSpace;
  fixture.Go(Button::kRight);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kCardFull);
  EXPECT_EQ(fixture.viewer->NoteTitle(), "Chapter 2 of 3 cannot be opened");
  EXPECT_EQ(fixture.viewer->NoteText(),
            "The memory card is full. To open this chapter, delete files that you no longer need from the card.");
  EXPECT_TRUE(fixture.Said("book: chapter 2: the viewer could not import it (the card is full: "))
      << fixture.AllLines();

  // With room again, closing the menu imports the chapter.
  fixture.storage.failWrites = bn::core::StorageStatus::kOk;
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kBack);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");

  // A book that has no bundle yet, on a full card.
  Fixture full;
  full.storage.Put("/books/new.epub", bn::test::Epub(bn::test::BookOfChapters(2, 5)));
  full.storage.failWrites = bn::core::StorageStatus::kNoSpace;
  full.Start();
  full.Settle();
  EXPECT_EQ(full.viewer->PageNote(), BookViewer::Note::kBookNotImported);
  EXPECT_EQ(full.viewer->WhyNotImported(), BookViewer::NotImported::kCardFull);
  EXPECT_EQ(full.viewer->NoteTitle(), "new cannot be opened");
  EXPECT_EQ(full.viewer->NoteText(),
            "The memory card is full. To open this book, delete files that you no longer need from the card.");

  // A book that has no bundle yet, on a card with no room for the folder of
  // bundles.
  Fixture noFolder;
  const std::string bundles(bn::reader::kBundleFolder);
  noFolder.storage.entries.erase(bundles);
  noFolder.storage.refusedDirectory = bundles;
  noFolder.storage.refusedDirectoryStatus = bn::core::StorageStatus::kNoSpace;
  noFolder.storage.Put("/books/new.epub", bn::test::Epub(bn::test::BookOfChapters(2, 5)));
  noFolder.Start();
  noFolder.Settle();
  EXPECT_EQ(noFolder.viewer->PageNote(), BookViewer::Note::kBookNotImported);
  EXPECT_EQ(noFolder.viewer->WhyNotImported(), BookViewer::NotImported::kCardFull);
  EXPECT_FALSE(noFolder.storage.Has(bundles));
  EXPECT_TRUE(noFolder.Said("book: the viewer could not create /.biblionaut/bundles (no space)"))
      << noFolder.AllLines();
}

TEST(BookViewer, ShowsANoteForABookThatCannotBeImportedAndTriesAgainWhenTheMenuCloses) {
  Fixture fixture;
  // A ZIP file with no package in it.
  fixture.storage.Put("/books/a-book.epub", bn::test::Epub({{.name = "a.txt", .contents = "xx"}}));
  fixture.Book("b-book", {Short(3)});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kBookNotImported);
  EXPECT_FALSE(fixture.viewer->HasPage());
  EXPECT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kFailed);
  EXPECT_EQ(fixture.viewer->NoteTitle(), "a-book cannot be opened");
  EXPECT_EQ(fixture.viewer->NoteText(), "Something went wrong while preparing it from its EPUB file.");
  EXPECT_FALSE(fixture.viewer->Glyphs().empty());
  EXPECT_TRUE(fixture.Said("book: a-book.epub: the viewer could not make its bundle (the import failed: "))
      << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: a-book.epub: the note that it could not be imported (the import failed)"));
  EXPECT_FALSE(fixture.storage.Has(Fixture::BundleOf("a-book")));
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  // The buttons that move through a book do nothing.
  fixture.Go(Button::kDown);
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  // Closing the menu on the note tries again.
  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  fixture.Go(Button::kBack);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.LinesThatBegin("book: a-book.epub: no bundle yet").size(), 2U);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kBookNotImported);
  // The menu opens another book as usual.
  ASSERT_TRUE(fixture.Choose({"Books", "b-book"}));
  EXPECT_TRUE(fixture.viewer->HasPage());
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.viewer->BooksMade(), 0U);
}

TEST(BookViewer, ShowsThatABookIsTooLargeWhereItsPackageNeedsMoreMemoryThanTheImporterHas) {
  Fixture fixture;
  // The package reader shares one piece with the table of rules, as large as
  // the larger of their budgets, and the book's package needs more than this.
  fixture.budget = bn::epub::MemoryBudget{.packageBytes = 64, .xmlBytes = 24576, .rulesBytes = 64};
  fixture.storage.Put("/books/a-large-book.epub", bn::test::Epub(bn::test::BookOfChapters(12, 5)));
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kBookNotImported);
  EXPECT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kTooLarge);
  EXPECT_EQ(fixture.viewer->NoteTitle(), "a-large-book cannot be opened");
  EXPECT_EQ(fixture.viewer->NoteText(), "This book is too large for this device to open.");
  EXPECT_TRUE(
      fixture.Said("book: a-large-book.epub: the viewer could not make its bundle (the book is too large for "
                   "the importer's memory: the importer cannot read the book's package, no memory)"))
      << fixture.AllLines();
}

TEST(BookViewer, ShowsThatABookIsTooLargeWhereItsPackageNeedsMoreMemoryThanTheImporterHasToImportAChapter) {
  Fixture fixture;
  fixture.budget = bn::epub::MemoryBudget{.packageBytes = 64, .xmlBytes = 24576, .rulesBytes = 64};
  // A bundle made elsewhere, with only the first chapter imported.
  fixture.EpubBook("book", "/books/book.epub", 2, 12, {0});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNotImported);
  EXPECT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kTooLarge);
  EXPECT_EQ(fixture.viewer->NoteTitle(), "Chapter 2 of 2 cannot be opened");
  EXPECT_EQ(fixture.viewer->NoteText(), "This book is too large for this device to prepare its chapters.");
  EXPECT_TRUE(
      fixture.Said("book: chapter 2: the viewer could not import it (the book is too large for the "
                   "importer's memory: the importer cannot read the book's package, no memory)"))
      << fixture.AllLines();
}

TEST(BookViewer, ShowsANoteForABundleOfAnotherVersionWhoseEpubIsNotOnTheCardAndRebuildsItOnceTheEpubIsBack) {
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 2, 5, {0, 1});
  fixture.OtherVersion("book");
  const std::vector<std::uint8_t> epub = fixture.storage.Contents("/books/book.epub");
  // The EPUB is removed once the viewer has listed the books.
  fixture.Start();
  ASSERT_EQ(fixture.storage.Remove("/books/book.epub"), bn::core::StorageStatus::kOk);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kBookNotImported);
  EXPECT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kNoEpub);
  EXPECT_EQ(fixture.viewer->NoteTitle(), "book cannot be opened");
  EXPECT_EQ(fixture.viewer->NoteText(),
            "To open this book, the device needs to prepare it again from its EPUB file, which is not on the memory "
            "card. Copy it back to the card to read this book.");
  EXPECT_TRUE(fixture.Said("book: book.epub: the viewer could not make its bundle (its EPUB is not on the card)"))
      << fixture.AllLines();
  // The viewer leaves the bundle as it was.
  EXPECT_TRUE(fixture.storage.Has(Fixture::BundleOf("book")));

  // Once the EPUB is back, the viewer rebuilds the bundle from it when the menu
  // is closed on the note.
  fixture.storage.Put("/books/book.epub", epub);
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.viewer->BooksMade(), 1U);
  EXPECT_TRUE(fixture.Said("book: book.epub: the viewer makes its bundle from /books/book.epub"));
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
}

TEST(BookViewer, ReportsThatABookIsBeingImportedOnceMakingItsBundleHasTakenASecond) {
  Fixture fixture;
  fixture.storage.Put("/books/book.epub", bn::test::Epub(bn::test::BookOfChapters(40, 5)));
  // Each reading of the clock advances it a tenth of a second.
  fixture.clock.step = 100'000;
  fixture.Start();
  for (int turn = 0; turn < 10000 && fixture.viewer->ImportTitle().empty(); ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  const std::string title = fixture.viewer->ImportTitle();
  // The book's title, once the importer has read its package.
  EXPECT_TRUE(title == "Preparing the book" || title == "Preparing Chapters") << title;
  EXPECT_TRUE(fixture.Said(
      "book: book.epub: making its bundle is taking a while: the viewer shows the note that it is being made"));
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.viewer->BooksMade(), 1U);
}

TEST(BookViewer, CancelsMakingABundleToSleepAndLeavesNoneHalfMade) {
  Fixture fixture;
  fixture.storage.Put("/books/book.epub", bn::test::Epub(bn::test::BookOfChapters(40, 5)));
  fixture.clock.step = 100'000;
  fixture.Start();
  for (int turn = 0; turn < 10000 && !fixture.storage.Has(Fixture::BundleOf("book")); ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_TRUE(fixture.viewer->Importing());
  ASSERT_TRUE(fixture.storage.Has(Fixture::BundleOf("book")));
  fixture.viewer->Sleep();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kAsleep);
  EXPECT_TRUE(fixture.Said("book: sleep cancels the bundle being made")) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: book.epub: the viewer removes the unfinished bundle (ok)"));
  EXPECT_FALSE(fixture.storage.Has(Fixture::BundleOf("book")));
  EXPECT_EQ(fixture.viewer->BooksMade(), 0U);
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
}

TEST(BookViewer, ShowsThePageShownAgainWhenAPressTheOtherWayAbandonsThePageAfterAnImport) {
  Fixture fixture;
  fixture.giveUpMemory = true;
  fixture.EpubBook("book", "/books/book.epub", 2, 12, {0});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");
  const std::vector<std::uint8_t> shown = fixture.display.shownLevels;
  // Right imports the chapter after, with its note on the panel. Left comes
  // once the import is over, while the viewer finds the chapter's first page,
  // one step of that page to each turn.
  fixture.clock.step = 30000;
  fixture.Press(Button::kRight);
  for (int turn = 0; turn < 2000 && (!fixture.Said("book: chapter 2 imported in ") || fixture.viewer->Importing());
       ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_TRUE(fixture.Said("book: chapter 2 imported in ")) << fixture.AllLines();
  fixture.Press(Button::kLeft);
  fixture.clock.step = 10;
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("book: a press the other way abandons the pending page")) << fixture.AllLines();
  // The panel shows the page shown before again, in place of the note.
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_TRUE(fixture.display.shownLevels == shown);
}

TEST(BookViewer, FreesItsPagesMemoryToMakeABundleWhenToldToGiveItUpAndShowsNoNoteForAQuickOne) {
  // The test calls GiveUpMemoryToImport(), as the application does on a device
  // where the importer does not fit beside the viewer.
  Fixture fixture;
  fixture.giveUpMemory = true;
  fixture.storage.Put("/books/book.epub", bn::test::Epub(bn::test::BookOfChapters(2, 12)));
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
  // The viewer frees its pages' memory once for the bundle and once for its
  // first chapter, keeps the panel's, and shows no note: both take less
  // than a second.
  EXPECT_EQ(fixture.viewer->PagesGivenUp(), 2U);
  EXPECT_EQ(fixture.viewer->MemoryGivenUp(), 0U);
  const std::size_t givenUp = SaidAt(fixture, "book: the viewer frees its pages' memory to make the book's bundle");
  const std::size_t made = SaidAt(fixture, "book: book.epub: its bundle made in ");
  EXPECT_LT(givenUp, made) << fixture.AllLines();
  EXPECT_LT(made, fixture.Lines().size()) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: the viewer frees its pages' memory to import the chapter"));
  EXPECT_TRUE(fixture.viewer->ImportTitle().empty());
  EXPECT_EQ(fixture.Refreshes().size(), 1U) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Lines().size(), 5U);
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 5+0");
}

TEST(BookViewer, CancelsAChapterImportToSleep) {
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 2, 12, {0});
  fixture.Start();
  fixture.Settle();
  fixture.clock.step = 100'000;
  fixture.Press(Button::kRight);
  for (int turn = 0; turn < 1000 && !fixture.viewer->Importing(); ++turn) {
    fixture.viewer->Tick();
  }
  ASSERT_TRUE(fixture.viewer->Importing());
  fixture.viewer->Sleep();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kAsleep);
  EXPECT_TRUE(fixture.Said("book: sleep cancels the chapter's import"));
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported);
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, read.
}

TEST(BookViewer, StartsInTheBookSizeTypefaceAndAlignmentThatItKeptInItsSettings) {
  Fixture fixture;
  fixture.Book("a", {Short(12)});
  fixture.Book("b", {Short(12)});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Books", "b"}));
  ASSERT_TRUE(fixture.Choose({"Font", "Size", "20 px"}));
  ASSERT_TRUE(fixture.Choose({"Font", "Typeface", "Sans"}));
  ASSERT_TRUE(fixture.Choose({"Alignment", "Justified"}));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_TRUE(fixture.Said("book: its settings are saved")) << fixture.AllLines();
  ASSERT_TRUE(fixture.storage.Has(std::string(bn::reader::kSettingsPath)));

  fixture.StartAgain();
  EXPECT_TRUE(fixture.Said("book: its settings are read: size 1 of the image's, the sans, justified"))
      << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Book(), 1U);
  EXPECT_EQ(fixture.viewer->Size(), 20);
  EXPECT_EQ(fixture.viewer->Role(), bn::draw::FaceRole::kSans);
  EXPECT_EQ(fixture.viewer->Justification(), bn::layout::Justification::kJustified);
  // Nothing changed, so the viewer does not save the settings again.
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_FALSE(fixture.Said("book: its settings are saved")) << fixture.AllLines();
}

TEST(BookViewer, SavesItsSettingsOnlyWhenTheyChange) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  // The first page of the first book, in the first size: the settings are
  // saved once, since none were.
  EXPECT_EQ(fixture.LinesThatBegin("book: its settings are saved").size(), 1U) << fixture.AllLines();
  for (int page = 0; page < 3; ++page) {
    fixture.Go(Button::kDown);
    fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  }
  EXPECT_EQ(fixture.LinesThatBegin("book: its settings are saved").size(), 1U) << fixture.AllLines();
  ASSERT_TRUE(fixture.Choose({"Font", "Size", "20 px"}));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_EQ(fixture.LinesThatBegin("book: its settings are saved").size(), 2U) << fixture.AllLines();
}

TEST(BookViewer, KeepsTheAlignmentItIsGivenWhateverItsSettingsKeepButDoesNotSaveIt) {
  Fixture fixture;
  fixture.Book("a", {Short(12)});
  fixture.Book("b", {Short(12)});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Alignment", "Justified"}));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  fixture.justification = bn::layout::Justification::kAsTheBook;
  fixture.StartAgain();
  EXPECT_EQ(fixture.viewer->Justification(), bn::layout::Justification::kAsTheBook);
  // The settings are saved with another book, and with their own alignment.
  ASSERT_TRUE(fixture.Choose({"Books", "b"}));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_TRUE(fixture.Said("book: its settings are saved")) << fixture.AllLines();
  fixture.justification.reset();
  fixture.StartAgain();
  EXPECT_EQ(fixture.viewer->Book(), 1U);
  EXPECT_EQ(fixture.viewer->Justification(), bn::layout::Justification::kJustified);

  // An alignment that the reader chooses in the menu is saved, even the one
  // the viewer was given.
  fixture.justification = bn::layout::Justification::kAsTheBook;
  fixture.StartAgain();
  ASSERT_TRUE(fixture.Choose({"Alignment", "As in the book"}));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_TRUE(fixture.Said("book: its settings are saved")) << fixture.AllLines();
  fixture.justification.reset();
  fixture.StartAgain();
  EXPECT_EQ(fixture.viewer->Justification(), bn::layout::Justification::kAsTheBook);
}

TEST(BookViewer, OpensTheFirstBookWhenTheBookItKeptIsNoLongerOnTheCard) {
  Fixture fixture;
  fixture.Book("a", {Short(12)});
  fixture.Book("b", {Short(12)});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Books", "b"}));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_EQ(fixture.storage.Remove(Fixture::EpubOf("b")), bn::core::StorageStatus::kOk);
  fixture.StartAgain();
  EXPECT_EQ(fixture.viewer->Book(), 0U);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_TRUE(fixture.Said("book: the book it had open is not on the card: it opens the first")) << fixture.AllLines();
}

TEST(BookViewer, NeitherReadsNorSavesItsSettingsOnATour) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Font", "Size", "20 px"}));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  const auto saved = fixture.storage.entries.at(std::string(bn::reader::kSettingsPath)).durable;

  fixture.tour = true;
  fixture.StartAgain();
  fixture.Wait(5'000'000);
  EXPECT_EQ(fixture.viewer->Size(), BookViewer::kFirstSize);
  EXPECT_FALSE(fixture.Said("book: its settings are")) << fixture.AllLines();
  EXPECT_EQ(fixture.storage.entries.at(std::string(bn::reader::kSettingsPath)).durable, saved);
}

TEST(BookViewer, StartsAsItAlwaysHasWhereTheCardHasNoSettingsOrTheyCannotBeRead) {
  Fixture fixture;
  fixture.Book("a", {Short(12)});
  fixture.Book("b", {Short(12)});
  // Bytes that are not settings.
  fixture.storage.Put(std::string(bn::reader::kSettingsPath), std::vector<std::uint8_t>(1024, 0x77));
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Book(), 0U);
  EXPECT_EQ(fixture.viewer->Size(), BookViewer::kFirstSize);
  EXPECT_EQ(fixture.viewer->Role(), bn::draw::FaceRole::kSerif);
  EXPECT_EQ(fixture.viewer->Justification(), bn::layout::Justification::kRagged);
  EXPECT_FALSE(fixture.Said("book: its settings are read")) << fixture.AllLines();

  // A card that fails to read them.
  fixture.storage.failReads = true;
  fixture.viewer.reset();
  fixture.sink.received.clear();
  fixture.Start();
  fixture.storage.failReads = false;
  EXPECT_TRUE(fixture.Said("book: the viewer could not read its settings (failed)")) << fixture.AllLines();
}

TEST(BookViewer, ReadsItsSettingsOnceTheCardIsPutBackAfterAStartWithoutIt) {
  Fixture fixture;
  fixture.Book("a", {Short(12)});
  fixture.Book("b", {Short(12)});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Books", "b"}));
  ASSERT_TRUE(fixture.Choose({"Font", "Size", "20 px"}));
  ASSERT_TRUE(fixture.Choose({"Font", "Typeface", "Sans"}));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_TRUE(fixture.Said("book: its settings are saved")) << fixture.AllLines();

  // The device starts with the card out. Once the card is back, closing the
  // menu makes the viewer read the settings and open the book they name, in
  // their size and typeface; it has nothing new to save.
  fixture.storage.TakeOut();
  fixture.StartAgain();
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNoCard);
  fixture.storage.PutBack();
  ASSERT_TRUE(fixture.Choose({}));
  EXPECT_TRUE(fixture.Said("book: its settings are read: size 1 of the image's, the sans, ragged"))
      << fixture.AllLines();
  EXPECT_TRUE(fixture.viewer->HasPage()) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Book(), 1U);
  EXPECT_EQ(fixture.viewer->Size(), 20);
  EXPECT_EQ(fixture.viewer->Role(), bn::draw::FaceRole::kSans);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_FALSE(fixture.Said("book: its settings are saved")) << fixture.AllLines();

  fixture.StartAgain();
  EXPECT_EQ(fixture.viewer->Book(), 1U);
  EXPECT_EQ(fixture.viewer->Size(), 20);
  EXPECT_EQ(fixture.viewer->Role(), bn::draw::FaceRole::kSans);
}

TEST(BookViewer, SavesNothingOverSettingsItCouldNotReadUntilTheReaderChoosesInTheMenu) {
  Fixture fixture;
  fixture.Book("a", {Short(12)});
  fixture.Book("b", {Short(12)});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Books", "b"}));
  ASSERT_TRUE(fixture.Choose({"Font", "Size", "20 px"}));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_TRUE(fixture.Said("book: its settings are saved")) << fixture.AllLines();
  // A start at which the card fails to read the settings, and reads again
  // after.
  const auto startFailing = [&fixture] {
    fixture.storage.failReads = true;
    fixture.viewer.reset();
    fixture.sink.received.clear();
    fixture.Start();
    fixture.storage.failReads = false;
    fixture.Settle();
  };

  // The viewer opens the first book in the first size, and does not save
  // them as the settings.
  startFailing();
  EXPECT_TRUE(fixture.Said("book: the viewer could not read its settings (failed)")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Book(), 0U);
  EXPECT_EQ(fixture.viewer->Size(), BookViewer::kFirstSize);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_FALSE(fixture.Said("book: its settings are saved")) << fixture.AllLines();
  fixture.StartAgain();
  EXPECT_EQ(fixture.viewer->Book(), 1U);
  EXPECT_EQ(fixture.viewer->Size(), 20);

  // What the reader chooses in the menu in such a run is saved.
  startFailing();
  ASSERT_TRUE(fixture.Choose({"Alignment", "Justified"}));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_TRUE(fixture.Said("book: its settings are saved")) << fixture.AllLines();
  fixture.StartAgain();
  EXPECT_EQ(fixture.viewer->Book(), 0U);
  EXPECT_EQ(fixture.viewer->Size(), BookViewer::kFirstSize);
  EXPECT_EQ(fixture.viewer->Justification(), bn::layout::Justification::kJustified);

  // So is a sleep screen that the reader chooses in such a run.
  startFailing();
  ASSERT_TRUE(fixture.Choose({"Sleep screen", "A plain page"}));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_TRUE(fixture.Said("book: its settings are saved")) << fixture.AllLines();
  fixture.StartAgain();
  EXPECT_EQ(fixture.viewer->SleepScreenChosen(), SleepScreen::kPlain);
}

// Whether `glyphs` holds a glyph placed as `glyph` is.
bool HasPlaced(std::span<const BookViewer::Placed> glyphs, const BookViewer::Placed& glyph) {
  return std::any_of(glyphs.begin(), glyphs.end(), [&glyph](const BookViewer::Placed& other) {
    return other.x == glyph.x && other.y == glyph.y && other.width == glyph.width && other.height == glyph.height &&
           other.own == glyph.own && other.picture == glyph.picture;
  });
}

// Puts the viewer to sleep and settles it, and returns whether it is asleep.
bool SleepNow(Fixture& fixture) {
  fixture.viewer->Sleep();
  fixture.Settle();
  return fixture.viewer->CurrentState() == State::kAsleep;
}

TEST(BookViewer, ShowsAPlainPageAsItSleepsWhenTheBookHasNoPictures) {
  Fixture fixture;
  fixture.Book("book", {Short(30), Short(30)});
  fixture.Start();
  fixture.Settle();
  const std::size_t refreshes = fixture.Refreshes().size();
  ASSERT_TRUE(SleepNow(fixture));
  EXPECT_TRUE(fixture.Said("book: asleep: no book with pictures is open, so the screen shows a plain page"))
      << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: asleep, the screen shows a plain page")) << fixture.AllLines();
  // The page shown gives way to the plain page, with a half refresh, before
  // the panel sleeps.
  ASSERT_EQ(fixture.Refreshes().size(), refreshes + 1);
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kHalf);
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  // The page's glyphs give way to the plain page's.
  EXPECT_FALSE(fixture.viewer->Glyphs().empty());
}

TEST(BookViewer, ShowsABandAcrossTheFootOfThePageAsItSleepsWhenTheMenuChoosesIt) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Sleep screen", "A band over the page"}));
  EXPECT_EQ(fixture.viewer->SleepScreenChosen(), SleepScreen::kBand);
  EXPECT_TRUE(fixture.Said("book: sleep screen chosen: a band over the page")) << fixture.AllLines();
  EXPECT_FALSE(fixture.Said("book: asleep")) << fixture.AllLines();
  const std::vector<BookViewer::Placed> page(fixture.viewer->Glyphs().begin(), fixture.viewer->Glyphs().end());
  ASSERT_FALSE(page.empty());
  ASSERT_TRUE(SleepNow(fixture));
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kFast);
  // The glyphs above the band are the page's, as they were; those in it are
  // the band's line, in bold, and none of the page's reaches into it.
  const std::span<const BookViewer::Placed> asleep = fixture.viewer->Glyphs();
  int bandTop = 400;
  for (const BookViewer::Placed& glyph : asleep) {
    if (!HasPlaced(page, glyph)) {
      bandTop = std::min<int>(bandTop, glyph.y);
    }
  }
  ASSERT_LT(bandTop, 400 - kMargin);
  std::size_t kept = 0;
  for (const BookViewer::Placed& glyph : asleep) {
    if (HasPlaced(page, glyph)) {
      EXPECT_LT(glyph.y + glyph.height, bandTop);
      ++kept;
    }
  }
  EXPECT_GT(kept, 0U);
  EXPECT_LT(kept, page.size());
  // The band's line is centered across the page.
  int left = 240;
  int right = 0;
  for (const BookViewer::Placed& glyph : asleep) {
    if (!HasPlaced(page, glyph)) {
      left = std::min<int>(left, glyph.x);
      right = std::max<int>(right, glyph.x + glyph.width);
    }
  }
  EXPECT_NEAR(left, 240 - right, 12) << left << " " << right;
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
}

// A PNG `width` by `height`, all of it black.
std::vector<std::uint8_t> BlackPng(std::uint32_t width, std::uint32_t height) {
  bn::test::PngPicture picture;
  picture.width = width;
  picture.height = height;
  picture.rows.assign(std::size_t{width} * height, 0);
  const std::vector<std::uint8_t> filters(height, 0);
  return bn::test::PngFor(picture, filters);
}

// The box that holds every pixel above row `below` that is not paper:
// left, top, width and height, all 0 if there is none.
std::array<int, 4> InkedBox(const Fixture& fixture, int below) {
  int left = 240;
  int top = 400;
  int right = -1;
  int bottom = -1;
  for (int y = 0; y < below; ++y) {
    for (int x = 0; x < 240; ++x) {
      if (fixture.display.LevelAt(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y)) != 3) {
        left = std::min(left, x);
        right = std::max(right, x);
        top = std::min(top, y);
        bottom = std::max(bottom, y);
      }
    }
  }
  return right < 0 ? std::array<int, 4>{} : std::array<int, 4>{left, top, right - left + 1, bottom - top + 1};
}

TEST(BookViewer, ShowsTheCoverAsLargeAsFitsAboveTheLineAsItSleepsAndFromTheCacheTheNextTime) {
  Fixture fixture;
  // A wide cover smaller than the room for it, which the viewer enlarges
  // until it is as wide as the page's text, and a picture that is not the
  // cover.
  const std::vector<PictureFile> files = {{.name = "OEBPS/other.png", .bytes = LevelsPng(30, 20)},
                                          {.name = "OEBPS/cover.png", .bytes = BlackPng(80, 40), .cover = true}};
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = {BookParagraph("xx")}}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(SleepNow(fixture));
  EXPECT_TRUE(fixture.Said("book: asleep, the screen shows the cover")) << fixture.AllLines();
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kHalf);
  // Enlarged with its proportions until it is as wide as the 192 pixels
  // between the margins, and so 96 pixels tall, well within the room above
  // the line.
  EXPECT_TRUE(fixture.Said("book: picture 2 of 2, 192x96: made from a PNG")) << fixture.AllLines();
  int lineTop = 400;
  for (const BookViewer::Placed& glyph : fixture.viewer->Glyphs()) {
    lineTop = std::min<int>(lineTop, glyph.y);
  }
  // Centered across the page, below the top margin and above the line.
  const std::array<int, 4> box = InkedBox(fixture, lineTop);
  EXPECT_EQ(box[0], (240 - 192) / 2);
  EXPECT_EQ(box[2], 192);
  EXPECT_EQ(box[3], 96);
  EXPECT_GE(box[1], kMargin);
  EXPECT_LT(box[1] + box[3], lineTop);

  // The next sleep, after a fresh start, finds the cover in the cache.
  fixture.StartAgain();
  ASSERT_TRUE(SleepNow(fixture));
  EXPECT_TRUE(fixture.Said("book: picture 2 of 2, 192x96: from the cache")) << fixture.AllLines();
  EXPECT_EQ(InkedBox(fixture, lineTop), box);
}

TEST(BookViewer, ScalesACoverDownToTheRoomAboveTheLineKeepingItsProportions) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "OEBPS/cover.png", .bytes = LevelsPng(400, 1000), .cover = true}};
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = {BookParagraph("xx")}}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(SleepNow(fixture));
  // Its height is about the room between the top margin and the line under
  // it, whose glyphs begin a little below the line's own top, and its width two
  // fifths of that.
  const std::vector<std::string> said = fixture.LinesThatBegin("book: picture 1 of 1, ");
  ASSERT_EQ(said.size(), 1U) << fixture.AllLines();
  const std::size_t by = said[0].find('x');
  const int width = std::stoi(said[0].substr(std::string("book: picture 1 of 1, ").size()));
  const int height = std::stoi(said[0].substr(by + 1));
  int lineTop = 400;
  for (const BookViewer::Placed& glyph : fixture.viewer->Glyphs()) {
    lineTop = std::min<int>(lineTop, glyph.y);
  }
  EXPECT_LE(height, lineTop - kMargin);
  EXPECT_GT(height, (lineTop - kMargin) * 4 / 5);
  EXPECT_NEAR(width * 5, height * 2, 5);
}

TEST(BookViewer, ShowsAPlainPageAsItSleepsWhenTheBooksPicturesHaveNoCover) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(40, 30)}};
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = {BookParagraph("xx")}}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(SleepNow(fixture));
  EXPECT_TRUE(fixture.Said("book: asleep: the book has no cover, so the screen shows a plain page"))
      << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: asleep, the screen shows a plain page")) << fixture.AllLines();
}

TEST(BookViewer, KeepsTheSleepScreenChosenInItsSettings) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->SleepScreenChosen(), SleepScreen::kCover);
  ASSERT_TRUE(fixture.Choose({"Sleep screen", "A plain page"}));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  fixture.StartAgain();
  EXPECT_EQ(fixture.viewer->SleepScreenChosen(), SleepScreen::kPlain);
  EXPECT_TRUE(fixture.Said("; asleep, a plain page")) << fixture.AllLines();
}

// How many of `glyphs` are placed as one of `in` is.
std::size_t CountPlaced(std::span<const BookViewer::Placed> glyphs, std::span<const BookViewer::Placed> in) {
  return static_cast<std::size_t>(std::count_if(
      glyphs.begin(), glyphs.end(), [in](const BookViewer::Placed& glyph) { return HasPlaced(in, glyph); }));
}

// Saves settings that choose `screen` for sleep, before the viewer starts.
void ChooseSleepScreen(Fixture& fixture, SleepScreen screen) {
  const bn::core::StorageStatus made = bn::core::MakeDirectories(fixture.storage, bn::reader::kReaderFolder);
  ASSERT_TRUE(made == bn::core::StorageStatus::kOk || made == bn::core::StorageStatus::kExists);
  bn::reader::ReaderSettings settings;
  settings.sizeStep = 1;  // 30 px, as at a start with no settings.
  settings.sleepScreen = screen;
  bn::reader::SettingsFile file(fixture.storage);
  ASSERT_EQ(file.Write(bn::reader::kSettingsPath, settings), bn::core::SlotStatus::kOk);
}

TEST(BookViewer, PutsTheBandOverThePageShownAndNotOverThePageDrawnAheadOfIt) {
  // Two pages of one-line paragraphs: "xx" on the first and "xxx" on the
  // second, whose third letters the first page does not have.
  BookChapter chapter;
  for (std::size_t i = 0; i < 18; ++i) {
    chapter.blocks.push_back(BookParagraph(i < 9 ? "xx" : "xxx"));
  }
  std::vector<BookViewer::Placed> first;
  std::vector<BookViewer::Placed> onlySecond;
  {
    Fixture pages;
    pages.Book("book", {chapter});
    pages.Start();
    pages.Settle();
    first.assign(pages.viewer->Glyphs().begin(), pages.viewer->Glyphs().end());
    pages.Go(Button::kDown);
    for (const BookViewer::Placed& glyph : pages.viewer->Glyphs()) {
      if (!HasPlaced(first, glyph)) {
        onlySecond.push_back(glyph);
      }
    }
  }
  ASSERT_EQ(onlySecond.size(), 9U);

  Fixture fixture;
  fixture.drawAhead = true;
  fixture.Book("book", {chapter});
  ChooseSleepScreen(fixture, SleepScreen::kBand);
  fixture.Start();
  fixture.Settle();
  // The viewer drew the second page ahead, into the list.
  ASSERT_EQ(CountPlaced(fixture.viewer->Glyphs(), onlySecond), 9U) << fixture.AllLines();
  ASSERT_TRUE(SleepNow(fixture));
  EXPECT_TRUE(fixture.Said("book: asleep, the screen shows a band over the page")) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  // Above the band, the first page's glyphs, and none of the second's.
  EXPECT_EQ(CountPlaced(fixture.viewer->Glyphs(), onlySecond), 0U) << fixture.AllLines();
  EXPECT_GT(CountPlaced(fixture.viewer->Glyphs(), first), 0U) << fixture.AllLines();
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
}

TEST(BookViewer, PutsTheBandOverThePageShownWhenItSleepsWithTheMenuOpen) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  ChooseSleepScreen(fixture, SleepScreen::kBand);
  fixture.Start();
  fixture.Settle();
  const std::vector<BookViewer::Placed> page(fixture.viewer->Glyphs().begin(), fixture.viewer->Glyphs().end());
  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  const std::vector<BookViewer::Placed> menu(fixture.viewer->Glyphs().begin(), fixture.viewer->Glyphs().end());
  ASSERT_TRUE(SleepNow(fixture));
  EXPECT_TRUE(fixture.Said("book: asleep, the screen shows a band over the page")) << fixture.AllLines();
  EXPECT_EQ(CountPlaced(fixture.viewer->Glyphs(), menu), 0U) << fixture.AllLines();
  EXPECT_GT(CountPlaced(fixture.viewer->Glyphs(), page), 0U) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
}

TEST(BookViewer, ShowsAPlainPageAsItSleepsWhenItCannotDrawThePageAgainForTheBand) {
  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  ChooseSleepScreen(fixture, SleepScreen::kBand);
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  // The reader chooses another size, and the menu stays open, so the page
  // shown must be laid out again for the band; and the card reads nothing.
  ASSERT_TRUE(fixture.Choose({"Font", "Size", "20 px"}, true));
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  fixture.storage.failReads = true;
  ASSERT_TRUE(SleepNow(fixture));
  EXPECT_TRUE(fixture.Said("book: asleep: the page shown could not be drawn again, so the screen shows a plain page"))
      << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: asleep, the screen shows a plain page")) << fixture.AllLines();
  EXPECT_FALSE(fixture.Said("book: asleep, the screen shows a band over the page")) << fixture.AllLines();
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
}

TEST(BookViewer, ShowsAPlainPageAndNoBandAsItSleepsWithANoteInPlaceOfAPage) {
  Fixture fixture;
  fixture.Book("book", {Short(2), Refused(ImportReason::kNoMemory), Short(2)});
  ChooseSleepScreen(fixture, SleepScreen::kBand);
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
  ASSERT_TRUE(SleepNow(fixture));
  EXPECT_TRUE(
      fixture.Said("book: asleep: no page of the book is shown to put the band over, so the screen shows a plain page"))
      << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: asleep, the screen shows a plain page")) << fixture.AllLines();
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
}

TEST(BookViewer, ShowsAPlainPageAsItSleepsWhenTheCoverCannotBeMade) {
  Fixture fixture;
  // A cover whose file is not a picture.
  const std::vector<PictureFile> files = {
      {.name = "OEBPS/cover.png", .bytes = {'n', 'o', 't', ' ', 'a', ' ', 'P', 'N', 'G'}, .cover = true}};
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = {BookParagraph("xx")}}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(SleepNow(fixture));
  EXPECT_TRUE(fixture.Said("book: asleep: the cover cannot be shown, so the screen shows a plain page"))
      << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: asleep, the screen shows a plain page")) << fixture.AllLines();
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
}

// ---- The light ----

// Opens the menu of a viewer that has a light, and its Light page.
void OpenLight(Fixture& fixture) {
  ASSERT_TRUE(fixture.Choose({"Light"}, true)) << fixture.AllLines();
  ASSERT_TRUE(fixture.viewer->LightOpen()) << fixture.AllLines();
}

// A finger's event of `kind` on the pixel at `x` and `y`, rounded up to the
// next thousandth of the page.
void FingerAt(Fixture& fixture, std::int32_t x, std::int32_t y, InputEventKind kind) {
  const std::int32_t width = fixture.viewer->PageWidth();
  const std::int32_t height = fixture.viewer->PageHeight();
  fixture.Touch(static_cast<std::uint16_t>(((x * 1000) + width - 1) / width),
                static_cast<std::uint16_t>(((y * 1000) + height - 1) / height), kind);
}

TEST(BookViewer, HasNoLightInItsMenuOnADeviceWithoutOne) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(fixture.viewer->ShownMenuCount(), 4U);
  for (std::size_t item = 0; item < 4; ++item) {
    EXPECT_FALSE(fixture.viewer->ShownMenuLabel(item).starts_with("Light"));
  }
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(3), "Books");
}

TEST(BookViewer, StepsTheLightWithTheButtonsOnItsPageAndGoesBackToTheMenu) {
  bn::test::FakeLight light;
  light.level = 250;  // Position 50.
  Fixture fixture;
  fixture.light = &light;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(fixture.viewer->ShownMenuCount(), 5U);
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(3), "Light: 50");
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(4), "Books");
  fixture.Go(Button::kBack);

  OpenLight(fixture);
  EXPECT_EQ(fixture.viewer->LightShown(), 50);
  EXPECT_TRUE(fixture.Said("book: menu: Light, at 50")) << fixture.AllLines();
  // The page draws one slider, with no mark before it.
  EXPECT_EQ(fixture.viewer->LightSpots().count, 1U);
  EXPECT_TRUE(light.sets.empty());

  fixture.Go(Button::kUp);
  EXPECT_EQ(light.level, bn::core::LightAt(55));
  EXPECT_TRUE(fixture.Said("book: light set to 55 by a button")) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: menu: Light, at 55")) << fixture.AllLines();
  fixture.Go(Button::kDown);
  fixture.Go(Button::kLeft);
  EXPECT_EQ(fixture.viewer->LightShown(), 45);
  EXPECT_EQ(light.level, bn::core::LightAt(45));

  // Back returns to the menu, whose Light shows the light now.
  fixture.Go(Button::kBack);
  EXPECT_FALSE(fixture.viewer->LightOpen());
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(3), "Light: 45");

  // The page opens where the light is, which the T5's key may have changed.
  light.level = 0;
  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->LightOpen());
  EXPECT_EQ(fixture.viewer->LightShown(), 0);
}

TEST(BookViewer, SetsTheLightAtEachMoveOfAFingerAndDrawsItsPageOnlyWhenTheFingerLifts) {
  bn::test::FakeLight light;
  Fixture fixture;
  fixture.light = &light;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  OpenLight(fixture);
  const bn::reader::ControlSpots::Row row = fixture.viewer->LightSpots().rows[0];
  const std::int32_t y = (row.top + row.bottom) / 2;
  const std::size_t shown = fixture.LinesThatBegin("book: menu: Light").size();

  // The finger lands at the track's start, where the slider already is, and
  // slides along the track: the light follows each move at once, and the
  // viewer draws nothing while the finger is down.
  FingerAt(fixture, row.from, y, InputEventKind::kTouch);
  fixture.Settle();
  EXPECT_TRUE(light.sets.empty());
  FingerAt(fixture, (row.from + row.to) / 2, y, InputEventKind::kTouchMove);
  EXPECT_GT(light.level, 0);
  EXPECT_EQ(light.level, bn::core::LightAt(fixture.viewer->LightShown()));
  fixture.Settle();
  FingerAt(fixture, row.to + 20, y + 200, InputEventKind::kTouchMove);
  EXPECT_EQ(light.level, bn::core::kLightWhole);
  fixture.Settle();
  EXPECT_EQ(light.sets.size(), 2U);
  EXPECT_EQ(fixture.LinesThatBegin("book: menu: Light").size(), shown) << fixture.AllLines();
  EXPECT_FALSE(fixture.Said("book: light set to")) << fixture.AllLines();

  // It lifts a quarter of the way along: the viewer logs the light and draws
  // the page once.
  FingerAt(fixture, row.from + ((row.to - row.from) / 4), y, InputEventKind::kTouchLift);
  const std::uint8_t lifted = fixture.viewer->LightShown();
  EXPECT_NEAR(lifted, 25, 1);
  EXPECT_EQ(light.level, bn::core::LightAt(lifted));
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("book: light set to " + std::to_string(lifted) + " by a finger")) << fixture.AllLines();
  EXPECT_EQ(fixture.LinesThatBegin("book: menu: Light").size(), shown + 1) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: menu: Light, at " + std::to_string(lifted))) << fixture.AllLines();

  // A touch on Back returns to the menu.
  fixture.TouchBack();
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->LightOpen());
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
}

TEST(BookViewer, OpensTheLightsPageFromATouchOnItsItemInTheMenu) {
  bn::test::FakeLight light;
  Fixture fixture;
  fixture.light = &light;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // A touch in the middle of the page opens the menu, drawn for a touch
  // screen.
  fixture.Touch(500, 500);
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  // The test's panel shows fewer items than the menu has: the mark brings
  // Light into the window shown.
  for (int item = 0; item < 3; ++item) {
    fixture.Go(Button::kDown);
  }
  fixture.TouchItem(3);
  fixture.Settle();
  EXPECT_TRUE(fixture.viewer->LightOpen()) << fixture.AllLines();
  EXPECT_TRUE(fixture.viewer->LightSpots().back);
}

TEST(BookViewer, KeepsTheLightInItsSettingsAndSetsItAsItStarts) {
  bn::test::FakeLight light;
  light.level = 300;
  Fixture fixture;
  fixture.light = &light;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // With no settings, the light stays as the device started it.
  EXPECT_TRUE(light.sets.empty());
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  OpenLight(fixture);
  EXPECT_EQ(fixture.viewer->LightShown(), 55);
  fixture.Go(Button::kDown);
  fixture.Go(Button::kBack);
  fixture.Go(Button::kBack);
  ASSERT_FALSE(fixture.viewer->MenuOpen());
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_EQ(fixture.LinesThatBegin("book: its settings are saved").size(), 2U) << fixture.AllLines();

  // The next start sets the light to the position kept.
  bn::test::FakeLight next;
  fixture.light = &next;
  fixture.StartAgain();
  EXPECT_TRUE(fixture.Said("; the light at 50")) << fixture.AllLines();
  EXPECT_EQ(next.sets, std::vector<std::uint16_t>{bn::core::LightAt(50)});

  // A device without a light keeps the position in the settings it saves.
  fixture.light = nullptr;
  fixture.StartAgain();
  ASSERT_TRUE(fixture.Choose({"Alignment", "Justified"}));
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  bn::reader::SettingsFile file(fixture.storage);
  const auto kept = file.Read(bn::reader::kSettingsPath);
  if (!kept) {
    FAIL() << "no settings read";
  }
  EXPECT_EQ(kept->light, std::optional<std::uint8_t>(50));
}

}  // namespace
