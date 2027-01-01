#include "reader/viewer_diagnostics.h"

#include <string_view>

#include "books/book_note.h"
#include "books/shelf_importer.h"
#include "core/log_line.h"
#include "core/trace_stream.h"
#include "draw/svg_render.h"
#include "epub/import_reason.h"

#if BN_TRACE_LEVEL >= 3
#include "books/trace_ids.h"
#endif

namespace bn::reader {

#if BN_TRACE_LEVEL >= 3
void ViewerDiagnostics::SampleMemory(std::string_view point) const noexcept {
  if (probe_ == nullptr) {
    return;
  }
  BN_TRACE_PROFILE_SCOPE(kSpanViewerMemory);
  const auto report = [this, point](std::string_view heap, const core::HeapStats& stats) {
    core::LogLine line;
    line.Text("book: memory ")
        .Text(point)
        .Text(" ")
        .Text(heap)
        .Text(" free=")
        .Number(stats.freeBytes)
        .Text(" largest=")
        .Number(stats.largestFreeBlock)
        .Text(" low=")
        .Number(stats.lowestFreeBytes);
    stream_.SendText(line.View());
  };
  if (const auto heap = probe_->Heap()) {
    report("heap", *heap);
  }
  if (const auto psram = probe_->Psram()) {
    report("psram", *psram);
  }
}
#endif

void ViewerDiagnostics::Pictures(const PagePictures& pictures, std::uint32_t total, const PageTimes& elapsed) noexcept {
  if (pictures.EpubFound() && !epubSaid_) {
    epubSaid_ = true;
    core::LogLine line;
    line.Text("book: the viewer reads its pictures from ").Text(pictures.EpubPath());
    stream_.SendText(line.View());
  }
  for (std::uint32_t i = 0; i < pictures.Count(); ++i) {
    core::LogLine line;
    line.Text("book: picture ")
        .Number(pictures.Number(i) + 1U)
        .Text(" of ")
        .Number(total)
        .Text(", ")
        .Number(pictures.Width(i))
        .Text("x")
        .Number(pictures.Height(i))
        .Text(": ");
    switch (pictures.StateOf(i)) {
      case PagePictures::State::kKept:
        if (!pictures.Made(i)) {
          line.Text("from the cache");
          break;
        }
        if (pictures.IsDrawing(i)) {
          const PagePictures::Drawn& drawn = pictures.Drawing(i);
          const draw::PictureMaker::Times& times = pictures.Timing(i);
          line.Text("made from an SVG, ").Text(pictures.KindName(i)).Text(", in ");
          line.Number(pictures.MakingUs(i) / 1000).Text(" ms: reading ").Number(times.reading / 1000);
          line.Text(" ms, drawing ").Number(times.scaling / 1000);
          line.Text(" ms, dithering ").Number(times.dithering / 1000);
          line.Text(" ms, caching ").Number(pictures.KeepingUs(i) / 1000).Text(" ms");
          stream_.SendText(line.View());
          // Keep each feature name whole, even when the list takes several lines.
          line.Clear();
          line.Text("book: SVG ").Number(pictures.Number(i) + 1U).Text(", ");
          line.Count(drawn.shapes, " shape", " shapes").Text(", ").Count(drawn.strokes, " stroke", " strokes");
          if (drawn.leftOut != 0) {
            line.Text("; left out, or not drawn as written:");
            for (std::uint32_t rest = drawn.leftOut; rest != 0; rest &= rest - 1) {
              const std::uint32_t bit = rest & (~rest + 1U);
              const std::string_view name = draw::SvgLeftOutName(static_cast<draw::SvgLeftOut>(bit));
              if (line.View().size() + 2 + name.size() > core::kMaxTextLength) {
                stream_.SendText(line.View());
                line.Clear();
                line.Text("book: SVG ").Number(pictures.Number(i) + 1U).Text(", continued:");
              } else if (rest != drawn.leftOut) {
                line.Text(",");
              }
              line.Text(" ").Text(name);
            }
          }
          break;
        }
        {
          const draw::PictureMaker::Times& times = pictures.Timing(i);
          line.Text("made from a ")
              .Text(pictures.FileName(i))
              .Text(", ")
              .Text(pictures.KindName(i))
              .Text(", read at ")
              .Number(pictures.ReadWidth(i))
              .Text("x")
              .Number(pictures.ReadHeight(i))
              .Text(" in ")
              .Number(pictures.MakingUs(i) / 1000)
              .Text(" ms: reading ")
              .Number(times.reading / 1000)
              .Text(" ms, scaling ")
              .Number(times.scaling / 1000)
              .Text(" ms, dithering ")
              .Number(times.dithering / 1000)
              .Text(" ms, caching ")
              .Number(pictures.KeepingUs(i) / 1000)
              .Text(" ms");
          if (pictures.Copied(i)) {
            // Keep the scan counts within the trace stream's line limit.
            stream_.SendText(line.View());
            line.Clear();
            line.Text("book: JPEG ")
                .Number(pictures.Number(i) + 1U)
                .Text(", copying ")
                .Number(pictures.CopyingUs(i) / 1000)
                .Text(" ms, ")
                .Count(pictures.Scans(i), " scan", " scans");
            if (pictures.ScansLeftOut(i) != 0) {
              line.Text(", ").Number(pictures.ScansLeftOut(i)).Text(" left out");
            }
          }
        }
        break;
      case PagePictures::State::kWaiting:
        line.Text("not shown, the viewer abandoned the page");
        break;
      case PagePictures::State::kNotShown:
        line.Text("not shown, ").Text(pictures.Note(i) != nullptr ? pictures.Note(i) : "?");
        break;
    }
    stream_.SendText(line.View());
  }
  for (std::size_t i = 0; i < pictures.BitmapCount(); ++i) {
    const PagePictures::BitmapRecord bitmap = pictures.Bitmap(i);
    core::LogLine line;
    line.Text("book: picture ")
        .Number(bitmap.number + 1U)
        .Text(" of ")
        .Number(total)
        .Text(", ")
        .Number(bitmap.width)
        .Text("x")
        .Number(bitmap.height)
        .Text(", inline: ");
    switch (bitmap.state) {
      case PagePictures::State::kKept:
        if (bitmap.made) {
          line.Text(bitmap.fileKind == core::PictureKind::kSvg ? "made from an " : "made from a ")
              .Text(PagePictures::FileNameOf(bitmap.fileKind))
              .Text(" in ")
              .Number(bitmap.makingUs / 1000)
              .Text(" ms");
        } else {
          line.Text("from the cache");
        }
        break;
      case PagePictures::State::kWaiting:
        line.Text("not shown, the viewer abandoned the page");
        break;
      case PagePictures::State::kNotShown:
        line.Text("not shown, ").Text(bitmap.note != nullptr ? bitmap.note : "?");
        break;
    }
    stream_.SendText(line.View());
  }
  core::LogLine line;
  line.Text("book: ")
      .Count(pictures.Count() + pictures.BitmapCount(), " picture", " pictures")
      .Text(" on the page, ready in ")
      .Number(elapsed.picturedUs / 1000)
      .Text(" ms");
  if (elapsed.ahead && elapsed.ahead->made) {
    line.Text(" (made ahead in ").Number(elapsed.ahead->madeUs / 1000).Text(" ms)");
  }
  stream_.SendText(line.View());
}

void ViewerDiagnostics::Shown(const Page& shown, const PageTimes& elapsed, const PageFinder& finder,
                              const PageDrawer& drawer, const ui::GlyphPanel& panel) const noexcept {
  const BookPage& page = shown.page;
  core::LogLine line;
  if (page.Note() == BookNote::kBookNotImported || page.Note() == BookNote::kBookNotOpened) {
    if (page.Note() == BookNote::kBookNotOpened) {
      line.Text("book: ")
          .Text(shown.book)
          .Text(": the note that it cannot be opened (")
          .Text(shown.notOpened)
          .Text(")");
    } else {
      line.Text("book: ")
          .Text(shown.book)
          .Text(": the note that it could not be imported (")
          .Text(ShelfImporter::NotImportedName(page.Reason().notImported))
          .Text(")");
    }
    stream_.SendText(line.View());
    line.Clear();
    line.Text("book: the panel: planes ");
  } else if (page.Note() != BookNote::kNone) {
    line.Text("book: chapter ")
        .Number(page.Chapter() + 1)
        .Text(": the note that it is ")
        .Text(page.Note() == BookNote::kRefused    ? "refused"
              : page.Note() == BookNote::kCutShort ? "cut short"
                                                   : "not imported")
        .Text(" (")
        .Text(page.Note() == BookNote::kNotImported ? ShelfImporter::NotImportedName(page.Reason().notImported)
                                                    : epub::ImportReasonName(page.Reason().chapter))
        .Text("), made in ")
        .Number(elapsed.openUs / 1000)
        .Text(" ms");
    stream_.SendText(line.View());
    line.Clear();
    line.Text("book: the panel: planes ");
  } else if (page.Exists()) {
    line.Text("book: chapter ")
        .Number(page.Chapter() + 1)
        .Text(" at ")
        .Number(page.First().block)
        .Text("+")
        .Number(page.First().into)
        .Text(", ")
        .Count(page.Layout().lines, " line, ", " lines, ")
        .Count(panel.Glyphs().size(), " glyph", " glyphs")
        .Text(": opened ")
        .Number(elapsed.openUs / 1000)
        .Text(" ms, paged ")
        .Number(elapsed.pagedUs / 1000)
        .Text(" ms");
    if (shown.asShown) {
      line.Text(" (as it was shown)");
    }
    if (finder.CameAhead()) {
      line.Text(" (laid out ahead in ").Number(finder.CameAheadUs() / 1000).Text(" ms)");
    }
    line.Text(", drawn ").Number(elapsed.drawnUs / 1000).Text(" ms");
    if (elapsed.ahead) {
      line.Text(" (drawn ahead in ").Number(elapsed.ahead->drawnUs / 1000).Text(" ms)");
    }
    // The panel's figures go on a separate line: with them, a page's line
    // would be longer than a line of log text can be.
    stream_.SendText(line.View());
    line.Clear();
    line.Text("book: the panel: planes ");
  } else {
    line.Text("book: an empty page: planes ");
  }
  line.Number(panel.PlanesUs() / 1000).Text(" ms");
  if (elapsed.ahead && elapsed.ahead->written) {
    line.Text(" (written ahead in ").Number(elapsed.ahead->writtenUs / 1000).Text(" ms)");
  }
  line.Text(", ").Text(panel.RefreshName()).Text(" ").Number(panel.RefreshUs() / 1000).Text(" ms");
  if (panel.GrayShown()) {
    line.Text(", gray planes ")
        .Number(panel.GrayPlanesUs() / 1000)
        .Text(" ms, gray pass ")
        .Number(panel.GrayPassUs() / 1000)
        .Text(" ms");
  }
  if (panel.OldPlaneWritten()) {
    line.Text(", old plane ").Number(panel.OldPlaneUs() / 1000).Text(" ms");
  }
  if (!panel.GrayShown() && panel.GrayNote() != nullptr) {
    line.Text("; no grays: ").Text(panel.GrayNote());
  }
  stream_.SendText(line.View());
  // What did not fit goes on a separate line, which the figures above leave no
  // room for. The page drawer did not draw a note, so its counts belong to
  // another page.
  const PageDrawer::LeftOut left = page.Note() == BookNote::kNone ? drawer.Left() : PageDrawer::LeftOut{};
  if (panel.LeftOut() > 0 || left.letters > 0 || left.markers > 0 || left.pictures > 0) {
    core::LogLine notes;
    notes.Text("book: of that page, ");
    bool first = true;
    const auto note = [&notes, &first](std::size_t count, const char* one, const char* many, const char* what) {
      if (count > 0) {
        notes.Text(first ? "" : "; ").Count(count, one, many).Text(what);
        first = false;
      }
    };
    note(panel.LeftOut(), " glyph", " glyphs", " left out");
    note(left.letters, " letter", " letters", " not drawn, no room left");
    note(left.markers, " marker", " markers", " not drawn, no room left");
    note(left.pictures, " picture", " pictures", " not placed");
    stream_.SendText(notes.View());
  }
  if (shown.press.atUs != 0) {
    core::LogLine pressed;
    pressed.Text(shown.press.asked ? "book: from the tour's request, " : "book: from the press, ")
        .Number(panel.PressToRefreshUs() / 1000)
        .Text(" ms to the refresh and ")
        .Number(panel.PressToShownUs() / 1000)
        .Text(" ms to the page");
    stream_.SendText(pressed.View());
  }
}

void ViewerDiagnostics::Faces(const ui::Desk& desk) noexcept {
  if (desk.fonts.Held() == facesSaid_) {
    return;
  }
  facesSaid_ = desk.fonts.Held();
  core::LogLine line;
  line.Text("book: ")
      .Count(desk.fonts.Held(), " face", " faces")
      .Text(" held, ")
      .Number(desk.fonts.HeldBytes() / 1024)
      .Text(" KB of the image; ")
      .Number(desk.fontMap.MappedBytes() / 1024)
      .Text(" KB mapped; ")
      .Count(desk.setting.RunsGivenUp(), " run", " runs")
      .Text(" in their block's own face with every number in use, ")
      .Number(desk.setting.RunsNotHeld())
      .Text(" with no room to hold their face");
  stream_.SendText(line.View());
}

}  // namespace bn::reader
