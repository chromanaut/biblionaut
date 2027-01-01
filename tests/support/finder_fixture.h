#pragma once

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "books/page_finder.h"
#include "bundle_builder.h"
#include "clock_fakes.h"
#include "core/block_file.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "draw/font.h"
#include "epub/bundle.h"
#include "font_image.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "trace_fakes.h"

// A page finder over a book on a simulated card, for the tests of the finder
// and of the classes that read its results.

namespace bn::test::finder {

// Returns a serif face at `size`. Its letters a to z each advance the pen by 10
// pixels, and its lines are 24 pixels high.
inline ImageFace SerifFace(std::uint16_t size) {
  ImageFace face = EmptyFace(0, 0, size);
  face.ascent = 16;
  face.descent = 5;
  face.lineHeight = 24;
  for (std::uint32_t letter = 'a'; letter <= 'z'; ++letter) {
    face.glyphs[letter] = Block(40, 8, 10, 3);
  }
  face.glyphs[' '] = Blank(20);
  return face;
}

// A finder with a serif face at size 20, and a page that is 400 pixels wide and
// five lines high. Open() writes a book onto the card and opens it.
struct Fixture {
  using Found = reader::PageFinder::Found;

  explicit Fixture(std::span<const std::uint8_t> families = {}) : setting(fonts, measure, families) {
    image = FontImageBytes({SerifFace(20)});
    EXPECT_EQ(fonts.Open(std::span<const std::uint8_t>(image)), draw::FontStatus::kOk);
    choices.size = 20;
    choices.pageWidth = 400;
    choices.pageHeight = 120;
    EXPECT_TRUE(setting.Choose(choices));
    EXPECT_EQ(storage.Start(), core::StorageStatus::kOk);
    EXPECT_TRUE(finder.Start({}));
  }

  void Open(const std::vector<BookChapter>& chapters) {
    ASSERT_TRUE(WriteBundle(storage, "/book.bundle", chapters));
    ASSERT_EQ(file.Open(storage, "/book.bundle", core::OpenMode::kRead), core::StorageStatus::kOk);
    ASSERT_EQ(bundle.Open(file), epub::BundleStatus::kOk);
    finder.Book(bundle, file, {});
  }

  // Steps the finder until it has laid out a page or the search has ended
  // without one.
  Found Look() {
    Found found = finder.SeekStep();
    for (int step = 0; step < 100000; ++step) {
      if (found == Found::kSeeking) {
        found = finder.SeekStep();
      } else if (found == Found::kPaging) {
        while (finder.PageStep()) {
        }
        found = finder.PagingDone();
      } else {
        return found;
      }
    }
    ADD_FAILURE() << "the search never finished";
    return found;
  }

  std::vector<std::uint8_t> image;
  draw::FontImage fonts;
  layout::FaceMeasure measure;
  layout::FaceSetting setting;
  layout::ReadingChoices choices;
  TraceFixture<64> trace;
  FakeSink sink;
  core::TraceStream stream{trace.tracer, sink};
  FakeStorage storage;
  SteppingClock clock;
  alignas(4) std::array<std::uint8_t, 4096> fileBuffer{};
  core::BlockFile file{fileBuffer};
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> bundlePage{};
  epub::Bundle bundle{bundlePage};
  reader::PageFinder finder{clock, stream, fonts, measure, setting, choices, "en"};
};

// Returns a chapter of `count` paragraphs of one line each.
inline BookChapter Paragraphs(std::size_t count) {
  BookChapter chapter;
  for (std::size_t i = 0; i < count; ++i) {
    chapter.blocks.push_back(BookParagraph("abcd abcd"));
  }
  return chapter;
}

}  // namespace bn::test::finder
