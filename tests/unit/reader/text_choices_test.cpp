#include "reader/text_choices.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string_view>

#include "books/book_shelf.h"
#include "core/byte_map.h"
#include "draw/font.h"
#include "layout/face_setting.h"
#include "layout/reading_choices.h"
#include "reader/page_chrome.h"
#include "settings/settings_session.h"
#include "ui/desk.h"
#include "viewer_fixture.h"

// TextChoices without the viewer: what each choice changes, and what it
// reports. The BookViewer tests in book_viewer_settings_test.cpp and
// book_viewer_body_class_test.cpp check which pages the viewer then discards.

namespace {

using bn::draw::FaceRole;
using bn::layout::BodyClass;
using bn::layout::Justification;
using bn::reader::TextChoices;
using bn::test::viewer::kMargin;
using Change = TextChoices::Change;

constexpr std::uint16_t kPanelWidth = 240;
constexpr std::uint16_t kPanelHeight = 400;

// The device and the faces of the viewer's tests, without the viewer.
struct Fixture {
  explicit Fixture(std::uint16_t margin = kMargin) : text(desk, settings, chrome, device.stream, margin) {
    EXPECT_TRUE(desk.Start(device.stream, "test"));
    text.PanelStarted();
    text.Reset();
    EXPECT_TRUE(text.UseSaved());
  }

  std::uint16_t PageWidth() const { return text.Current().pageWidth; }
  std::uint16_t PageHeight() const { return text.Current().pageHeight; }

  bn::test::viewer::Fixture device;
  bn::core::MemoryByteMap map{device.image};
  bn::ui::Desk desk{device.planes, device.clock, map};
  bn::reader::BookShelf shelf{device.storage, device.clock, device.stream};
  bn::reader::SettingsSession settings{device.storage, device.clock, device.stream};
  bn::reader::PageChrome chrome{shelf, device.storage, desk.drawer};
  TextChoices text;
};

TEST(TextChoices, BeginsInTheFirstSizeOfTheSerifWithRaggedLines) {
  const Fixture fixture;
  EXPECT_EQ(fixture.desk.setting.Size(), TextChoices::kFirstSize);
  EXPECT_EQ(fixture.text.Current().kind, FaceRole::kSerif);
  EXPECT_EQ(fixture.text.Current().justification, Justification::kRagged);
  EXPECT_EQ(fixture.text.Margin(), kMargin);
}

TEST(TextChoices, LeavesTheTextTheRoomInsideTheMarginsAndTheLinesAroundIt) {
  Fixture fixture;
  ASSERT_GT(fixture.chrome.Room(), 0U);
  EXPECT_EQ(fixture.PageWidth(), kPanelWidth - (2 * kMargin));
  EXPECT_EQ(fixture.PageHeight(), kPanelHeight - (2 * (kMargin + fixture.chrome.Room())));
  fixture.chrome.Show(false);
  ASSERT_TRUE(fixture.text.Apply());
  EXPECT_EQ(fixture.PageHeight(), kPanelHeight - (2 * kMargin));
}

TEST(TextChoices, LimitsTheDefaultMarginToAQuarterOfThePanelsNarrowerSide) {
  const Fixture fixture(200);
  EXPECT_EQ(fixture.text.DefaultMargin(), kPanelWidth / 4);
  EXPECT_EQ(fixture.text.Margin(), kPanelWidth / 4);
}

TEST(TextChoices, ReportsWhetherAChoiceChangesHowPagesAreLaidOut) {
  Fixture fixture;
  EXPECT_EQ(fixture.text.ChooseSize(TextChoices::kFirstSize), Change::kNone);
  EXPECT_EQ(fixture.text.ChooseSize(20), Change::kLayout);
  EXPECT_EQ(fixture.desk.setting.Size(), 20U);

  EXPECT_EQ(fixture.text.ChooseMargin(kMargin), Change::kNone);
  EXPECT_EQ(fixture.text.ChooseMargin(10), Change::kLayout);
  EXPECT_EQ(fixture.PageWidth(), kPanelWidth - 20);
  EXPECT_EQ(fixture.text.DefaultMargin(), kMargin);

  EXPECT_EQ(fixture.text.ChooseJustification(Justification::kRagged), Change::kNone);
  EXPECT_EQ(fixture.text.ChooseJustification(Justification::kJustified), Change::kLayout);
  EXPECT_EQ(fixture.desk.setting.Choices().justification, Justification::kJustified);

  EXPECT_EQ(fixture.text.ChooseFamily(fixture.desk.setting.Family()), Change::kNone);
  EXPECT_EQ(fixture.text.ChooseFamily({.kind = FaceRole::kSans, .number = 0}), Change::kLayout);
  EXPECT_EQ(fixture.text.Current().kind, FaceRole::kSans);
}

TEST(TextChoices, KeepsTheTypefaceWhereTheImageLacksTheOneChosen) {
  Fixture fixture;
  const bn::draw::FamilyId family = fixture.desk.setting.Family();
  EXPECT_EQ(fixture.text.ChooseFamily({.kind = FaceRole::kSerif, .number = 9}), Change::kRefused);
  EXPECT_EQ(fixture.desk.setting.Family(), family);
  EXPECT_EQ(fixture.text.Current().family, family.number);
  EXPECT_EQ(fixture.desk.setting.Size(), TextChoices::kFirstSize);
}

TEST(TextChoices, ReleasesTheFacesInUseWhereTheSizeTheTypefaceOrTheBookChanges) {
  Fixture fixture;
  bn::draw::FontImage& fonts = fixture.desk.fonts;
  // No choice holds the monospace face again, because no text on the page uses
  // it.
  const auto mono = [&fonts] { return fonts.Find(FaceRole::kMono, 0, 30); };
  const auto hold = [&fonts, &mono] {
    bn::draw::Face face = mono();
    return fonts.Hold(face) && mono().Held();
  };
  ASSERT_TRUE(hold());
  ASSERT_EQ(fixture.text.ChooseSize(20), Change::kLayout);
  EXPECT_FALSE(mono().Held());
  ASSERT_TRUE(hold());
  ASSERT_EQ(fixture.text.ChooseFamily({.kind = FaceRole::kSans, .number = 0}), Change::kLayout);
  EXPECT_FALSE(mono().Held());
  ASSERT_TRUE(hold());
  fixture.text.OpenBook(BodyClass::kUndetermined);
  EXPECT_FALSE(mono().Held());
  // A change of alignment moves lines but keeps their faces.
  ASSERT_TRUE(hold());
  ASSERT_EQ(fixture.text.ChooseJustification(Justification::kJustified), Change::kLayout);
  EXPECT_TRUE(mono().Held());
}

// A runtime face with every size from 20 to 30. It provides no glyphs.
struct RuntimeFace final : bn::layout::ParagraphFace {
  bn::layout::BodyRange BodySizes(bn::draw::FamilyId) const noexcept override { return {20, 30}; }
  bn::draw::Face For(std::string_view, std::uint16_t) const noexcept override { return {}; }
};

TEST(TextChoices, EmptiesThePageOfARuntimeFacesGlyphsBeforeItsSizeChanges) {
  RuntimeFace runtime;
  Fixture fixture;
  fixture.desk.setting.UseParagraphFace(runtime);
  ASSERT_TRUE(fixture.text.Apply());
  bn::draw::Face face = fixture.desk.fonts.Find(FaceRole::kSerif, 0, 30);
  ASSERT_TRUE(fixture.desk.fonts.Hold(face));
  bn::draw::Glyph glyph;
  ASSERT_TRUE(face.Find('x', glyph));
  fixture.desk.panel.Place(glyph, 20, 40);
  ASSERT_EQ(fixture.desk.panel.Glyphs().size(), 1U);
  ASSERT_EQ(fixture.text.ChooseSize(25), Change::kLayout);
  EXPECT_TRUE(fixture.desk.panel.Glyphs().empty());
}

TEST(TextChoices, LaysOutABookByItsBodyClass) {
  Fixture fixture;
  fixture.text.OpenBook(BodyClass::kSans);
  EXPECT_EQ(fixture.text.Current().body, BodyClass::kSans);
  EXPECT_EQ(fixture.text.Body(), BodyClass::kSans);
  EXPECT_FALSE(fixture.text.TryingBody());
}

TEST(TextChoices, TriesABodyClassBeforeItKeepsIt) {
  Fixture fixture;
  fixture.text.OpenBook(BodyClass::kUndetermined);
  EXPECT_FALSE(fixture.text.TryingBody());
  EXPECT_FALSE(fixture.text.KeepBody());

  fixture.text.TryBody(BodyClass::kSans);
  EXPECT_TRUE(fixture.text.TryingBody());
  EXPECT_EQ(fixture.text.Body(), BodyClass::kSans);
  EXPECT_EQ(fixture.text.Current().body, BodyClass::kUndetermined);

  fixture.text.TryBody(BodyClass::kUndetermined);
  EXPECT_FALSE(fixture.text.TryingBody());

  fixture.text.TryBody(BodyClass::kSans);
  EXPECT_TRUE(fixture.text.KeepBody());
  EXPECT_FALSE(fixture.text.TryingBody());
  EXPECT_EQ(fixture.text.Current().body, BodyClass::kSans);
}

}  // namespace
