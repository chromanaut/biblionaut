#include "reader/text_viewer.h"

#include <algorithm>
#include <new>

#include "reader/built_in_tables.h"
#include "reader/log_line.h"

namespace bn::reader {

namespace {

constexpr std::uint16_t kRegular = 0;
constexpr std::uint16_t kItalicStyle = 1;

}  // namespace

void TextViewer::LineKeeper::OnLine(const layout::TextLine& line) noexcept {
  if (into != nullptr) {
    into->push_back(line);
  }
}

TextViewer::TextViewer(core::Display& display, core::Clock& clock, core::Storage& storage, core::TraceStream& stream,
                       core::ByteMap& fonts, std::string_view defaultLanguage)
    : display_(display),
      clock_(clock),
      storage_(storage),
      stream_(stream),
      fontMap_(fonts),
      defaultLanguage_(defaultLanguage),
      panel_(display, clock, fonts_),
      placer_(measure_) {}

TextViewer::~TextViewer() = default;

void TextViewer::Start() noexcept {
  if (state_ != State::kNotStarted) {
    return;
  }
  const draw::FontStatus status = fonts_.Open(fontMap_);
  if (status != draw::FontStatus::kOk) {
    LogLine line;
    line.Text("text: the fonts image is not valid (").Text(draw::FontStatusName(status)).Text(").");
    stream_.SendText(line.View());
    Fail();
    return;
  }
  // The sizes: those the serif or the sans has in regular.
  for (std::size_t i = 0; i < fonts_.Faces(); ++i) {
    const draw::Face face = fonts_.FaceAt(i);
    if ((face.Role() == draw::FaceRole::kSerif || face.Role() == draw::FaceRole::kSans) && face.Style() == 0 &&
        std::find(sizes_.begin(), sizes_.end(), face.Size()) == sizes_.end()) {
      sizes_.push_back(face.Size());
    }
  }
  std::sort(sizes_.begin(), sizes_.end());
  if (sizes_.empty()) {
    stream_.SendText("text: the fonts image has no regular serif or sans face.");
    Fail();
    return;
  }
  // The middle size, in which the viewer first shows the text; a tour starts
  // from the smallest.
  sizeIndex_ = tour_ ? 0 : sizes_.size() / 2;
  if (!fonts_.Find(draw::FaceRole::kSerif, 0, sizes_[sizeIndex_]).Valid()) {
    role_ = draw::FaceRole::kSans;
  }
  // Plain text is in the default language.
  if (hyphenator_.Open(BuiltInTableOf(defaultLanguage_)) != layout::HyphenStatus::kOk) {
    stream_.SendText("text: the viewer cannot open a built-in hyphenation table for the default language.");
  }

  if (!panel_.Start()) {
    stream_.SendText("text: the panel did not start, or the viewer cannot allocate the memory for a page");
    Fail();
    return;
  }
  nodes_.reset(new (std::nothrow) layout::LineBreaker::Node[layout::LineBreaker::kUsualNodes]);
  records_.reset(new (std::nothrow) layout::ParagraphSetter::Record[layout::ParagraphSetter::kUsualRecords]);
  if (!nodes_ || !records_) {
    stream_.SendText("text: the viewer cannot allocate the memory to set the text");
    Fail();
    return;
  }
  setter_.reset(new (std::nothrow) layout::ParagraphSetter({nodes_.get(), layout::LineBreaker::kUsualNodes},
                                                           {records_.get(), layout::ParagraphSetter::kUsualRecords}));
  if (!setter_) {
    stream_.SendText("text: the viewer cannot allocate the memory to set the text");
    Fail();
    return;
  }
  setter_->UseHyphenator(hyphenator_.Status() == layout::HyphenStatus::kOk ? &hyphenator_ : nullptr);

  const core::StorageStatus opened = file_.Open(storage_, kTextPath, core::OpenMode::kRead);
  if (opened != core::StorageStatus::kOk) {
    LogLine line;
    line.Text("text: the viewer cannot open ")
        .Text(kTextPath)
        .Text(" (")
        .Text(core::StorageStatusName(opened))
        .Text(").");
    stream_.SendText(line.View());
  }
  state_ = State::kReady;
  UseFaces();
  pages_.assign(1, Place{});
  page_ = 0;
  fresh_ = 0;
  pageWanted_ = true;
}

void TextViewer::UseFaces() noexcept {
  const std::uint16_t size = sizes_[sizeIndex_];
  // The previous page's glyphs belong to the faces released here.
  panel_.Clear();
  fonts_.ReleaseFaces();
  draw::Face regular = fonts_.Nearest(role_, 0, size);
  draw::Face italic = fonts_.Nearest(role_, draw::kItalic, size);
  draw::Face fallback = fonts_.Find(draw::FaceRole::kFallback, 0, size);
  std::size_t refused = 0;
  for (draw::Face* face : {&regular, &italic, &fallback}) {
    if (face->Valid() && !fonts_.Hold(*face)) {
      ++refused;
    }
  }
  measure_.SetFace(kRegular, regular);
  measure_.SetFace(kItalicStyle, italic);
  measure_.SetFallback(fallback);
  lineHeight_ = std::max<std::uint16_t>(regular.LineHeight(), 1);
  ascent_ = static_cast<std::uint16_t>(std::max<std::int16_t>(regular.Ascent(), 0));
  paragraphSet_ = false;

  LogLine line;
  line.Text("text: ")
      .Text(role_ == draw::FaceRole::kSerif ? "serif " : "sans ")
      .Number(size)
      .Text(" px: ")
      .Count(fonts_.Held(), " face", " faces")
      .Text(" held, ")
      .Number(fonts_.HeldBytes() / 1024)
      .Text(" KB of the image; ")
      .Number(fontMap_.MappedBytes() / 1024)
      .Text(" KB mapped");
  if (refused > 0) {
    line.Text("; no room for ").Count(refused, " face", " faces");
  }
  stream_.SendText(line.View());
}

void TextViewer::TourOn() noexcept {
  ++tourPages_;
  if (tourPages_ < kTourPages && !atEnd_) {
    asked_ = Asked::kNext;
    return;
  }
  tourPages_ = 0;
  const draw::FaceRole other = role_ == draw::FaceRole::kSerif ? draw::FaceRole::kSans : draw::FaceRole::kSerif;
  if (!tourOtherFace_ && fonts_.Find(other, 0, sizes_[sizeIndex_]).Valid()) {
    tourOtherFace_ = true;
    asked_ = Asked::kFace;
    return;
  }
  tourOtherFace_ = false;
  ++tourSizes_;
  if (tourSizes_ < sizes_.size()) {
    asked_ = Asked::kSize;
    return;
  }
  tourDone_ = true;
  stream_.SendText("text: the tour is done.");
}

void TextViewer::OnInput(const core::InputEvent& event) noexcept {
  if (state_ != State::kReady || sleepAsked_) {
    return;
  }
  const auto input = menu_.Take(event);
  if (input.restore) {
    pageWanted_ = true;  // Also restore the page if there is only one size or face.
  }
  if (!input.button) {
    return;
  }
  const core::Button button = *input.button;
  switch (button) {
    case core::Button::kDown:
    case core::Button::kRight:
      asked_ = Asked::kNext;
      break;
    case core::Button::kUp:
    case core::Button::kLeft:
      asked_ = Asked::kPrevious;
      break;
    case core::Button::kConfirm:
      asked_ = Asked::kSize;
      break;
    case core::Button::kBack:
      asked_ = Asked::kFace;
      break;
    default:
      break;
  }
}

bool TextViewer::TakeAsked() noexcept {
  const Asked asked = asked_;
  asked_ = Asked::kNothing;
  bool again = false;  // Whether to lay out the pages again, from the one shown.
  switch (asked) {
    case Asked::kNothing:
      break;
    case Asked::kNext:
      // The last page of the text has none after it in the list.
      if (page_ + 1 < pages_.size()) {
        ++page_;
        pageWanted_ = true;
      }
      break;
    case Asked::kPrevious:
      if (page_ > 0) {
        --page_;
        if (page_ < fresh_) {
          // The page began here in other faces or another size: lay it out in
          // these, and the pages after it again from its end.
          pages_.resize(page_ + 1);
          fresh_ = page_;
        }
        pageWanted_ = true;
      }
      break;
    case Asked::kSize:
      if (sizes_.size() > 1) {
        sizeIndex_ = (sizeIndex_ + 1) % sizes_.size();
        // The face in use may not exist at every size.
        if (!fonts_.Find(role_, 0, sizes_[sizeIndex_]).Valid()) {
          role_ = role_ == draw::FaceRole::kSerif ? draw::FaceRole::kSans : draw::FaceRole::kSerif;
        }
        again = true;
      }
      break;
    case Asked::kFace: {
      const draw::FaceRole other = role_ == draw::FaceRole::kSerif ? draw::FaceRole::kSans : draw::FaceRole::kSerif;
      if (fonts_.Find(other, 0, sizes_[sizeIndex_]).Valid()) {
        role_ = other;
        again = true;
      }
      break;
    }
  }
  if (again) {
    // Lay out the page shown again from where it began, and the pages after it
    // from its end. Keep where the pages before it began, for going back.
    UseFaces();
    pages_.resize(page_ + 1);
    fresh_ = page_;
    pageWanted_ = true;
  }
  return pageWanted_;
}

bool TextViewer::WorkWaiting() const noexcept {
  if (state_ != State::kReady) {
    return false;
  }
  switch (phase_) {
    case Phase::kSetting:
      return true;
    case Phase::kIdle:
      return pageWanted_ || asked_ != Asked::kNothing || menu_.Requested();
    case Phase::kShowing:
      return panel_.WorkWaiting();
  }
  return false;
}

void TextViewer::Tick() noexcept {
  if (state_ != State::kReady) {
    return;
  }
  const std::uint64_t now = clock_.NowUs();
  switch (phase_) {
    case Phase::kIdle:
      if (panel_.Busy(now)) {
        if (panel_.Failed()) {
          Fail();
        }
        return;
      }
      if (sleepAsked_) {
        // The voltages, if they are on, go off first.
        if (display_.Sleep()) {
          state_ = State::kAsleep;
        } else if (display_.Failed()) {
          Fail();
        }
        return;
      }
      if (TakeAsked()) {
        BeginPage();
      } else if (menu_.Requested() && !menu_.Show(display_)) {
        Fail();
      }
      return;

    case Phase::kSetting: {
      bool set = false;
      do {
        set = SetStep();
      } while (!set && clock_.NowUs() < now + kSliceUs);
      const std::uint64_t after = clock_.NowUs();
      setUs_ += after - now;
      if (set) {
        PageSet();
      }
      return;
    }

    case Phase::kShowing:
      // A button requested something else while the panel writes the page's
      // rows: abandon this page for it.
      if (panel_.Writing() && asked_ != Asked::kNothing && TakeAsked()) {
        BeginPage();
        return;
      }
      switch (panel_.Tick(now + kSliceUs, asked_ != Asked::kNothing || sleepAsked_)) {
        case GlyphPanel::Turn::kShown:
          Finished();
          return;
        case GlyphPanel::Turn::kFailed:
          Fail();
          return;
        case GlyphPanel::Turn::kIdle:
        case GlyphPanel::Turn::kWorking:
        case GlyphPanel::Turn::kWaiting:
          return;
      }
      return;
  }
}

void TextViewer::Sleep() noexcept {
  if (state_ == State::kReady) {
    sleepAsked_ = true;
  }
}

// ---- Laying out a page ----

void TextViewer::BeginPage() noexcept {
  pageWanted_ = false;
  at_ = pages_[page_];
  top_ = kMargin;
  lineCount_ = 0;
  panel_.Clear();
  making_ = Making::kFinding;
  atEnd_ = false;
  setUs_ = 0;
  phase_ = Phase::kSetting;
}

bool TextViewer::SetStep() noexcept {
  switch (making_) {
    case Making::kFinding:
      if (paragraphSet_ && paragraph_.offset == at_.offset) {
        BeginPlacing();  // The paragraph already laid out: a page that begins inside it.
        return false;
      }
      paragraph_ = Paragraph{};
      paragraph_.offset = at_.offset;
      paragraph_.next = at_.offset;
      paragraphSet_ = false;
      readStyle_ = kRegular;
      readLineHasText_ = false;
      readLineBegun_ = false;
      readCrWaiting_ = false;
      if (!file_.IsOpen() || !file_.Seek(at_.offset)) {
        paragraphSet_ = true;  // There is none.
        BeginPlacing();
        return false;
      }
      making_ = Making::kReading;
      return false;

    case Making::kReading: {
      if (!ReadStep()) {
        return false;
      }
      layout::ParagraphSettings settings;
      settings.widths.rest = static_cast<std::uint16_t>(
          std::min<std::int32_t>(std::max<std::int32_t>((panel_.PageWidth() - (2 * kMargin)) * 4, 4), 0xFFFF));
      settings.hyphenPenalty = kHyphenPenalty;
      lines_.into = &paragraph_.lines;
      if (!paragraph_.found || setter_->Begin(settings, measure_, lines_) != layout::ParagraphStatus::kOk) {
        lines_.into = nullptr;
        paragraphSet_ = true;
        BeginPlacing();
        return false;
      }
      feedAt_ = 0;
      feedStyleAt_ = 0;
      feedBreakAt_ = 0;
      feedStyle_ = kRegular;
      making_ = Making::kFeeding;
      return false;
    }

    case Making::kFeeding:
      if (FeedStep()) {
        making_ = Making::kFinishing;
      }
      return false;

    case Making::kFinishing:
      if (setter_->Finish()) {
        lines_.into = nullptr;
        paragraphSet_ = true;
        BeginPlacing();
      }
      return false;

    case Making::kPlacing:
      if (!paragraph_.found) {
        atEnd_ = true;
        return true;
      }
      if (lineAt_ < paragraph_.lines.size()) {
        const layout::TextLine& line = paragraph_.lines[lineAt_];
        // A page has at least one line, however tall a line is.
        if (lineCount_ > 0 && top_ + lineHeight_ > panel_.PageHeight() - kMargin) {
          at_.byte = line.begin;  // The next page begins with this line.
          return true;
        }
        PlaceLine(line, top_ + ascent_);
        top_ += lineHeight_;
        ++lineCount_;
        ++lineAt_;
        return false;
      }
      // All of it is on the page: the next one begins a third of a line down.
      at_ = Place{.offset = paragraph_.next, .byte = 0};
      top_ += lineHeight_ / 3;
      making_ = Making::kFinding;
      return false;
  }
  return true;
}

void TextViewer::BeginPlacing() noexcept {
  // The first line that holds the byte, or that comes after it. The lines
  // are in order, so a binary search finds it.
  const std::uint32_t byte = at_.byte;
  const auto first =
      std::partition_point(paragraph_.lines.begin(), paragraph_.lines.end(),
                           [byte](const layout::TextLine& line) { return line.end <= byte && line.begin < byte; });
  lineAt_ = static_cast<std::size_t>(first - paragraph_.lines.begin());
  making_ = Making::kPlacing;
}

bool TextViewer::ReadStep() noexcept {
  for (std::size_t read = 0; read < kReadBytes; ++read) {
    std::uint8_t one = 0;
    if (file_.Read({&one, 1}) != 1) {
      paragraph_.next = file_.Position();
      return true;  // The end of the file.
    }
    const char byte = static_cast<char>(one);
    if (byte == '\r') {
      readCrWaiting_ = true;
      continue;
    }
    if (readCrWaiting_ && byte != '\n') {
      // A carriage return by itself is a character of the text.
      if (paragraph_.text.size() < kMostParagraphBytes) {
        paragraph_.text.push_back('\r');
      }
      readLineHasText_ = true;
    }
    readCrWaiting_ = false;
    if (byte == '\n') {
      if (!readLineHasText_) {
        if (paragraph_.found) {
          paragraph_.next = file_.Position();
          return true;  // An empty line ends the paragraph.
        }
        continue;  // Skip empty lines before it.
      }
      readLineHasText_ = false;
      readLineBegun_ = true;
      continue;
    }
    paragraph_.found = true;
    if (!readLineHasText_ && readLineBegun_) {
      // A line end inside the paragraph ends a line of the text.
      paragraph_.breaks.push_back(static_cast<std::uint32_t>(paragraph_.text.size()));
    }
    readLineHasText_ = true;
    if (byte == '*') {
      readStyle_ = readStyle_ == kRegular ? kItalicStyle : kRegular;
      paragraph_.styles.emplace_back(static_cast<std::uint32_t>(paragraph_.text.size()), readStyle_);
      continue;
    }
    if (paragraph_.text.size() < kMostParagraphBytes) {
      paragraph_.text.push_back(byte);
    }
  }
  return false;
}

bool TextViewer::FeedStep() noexcept {
  const std::string_view text = paragraph_.text;
  while (feedStyleAt_ < paragraph_.styles.size() && paragraph_.styles[feedStyleAt_].first <= feedAt_) {
    feedStyle_ = paragraph_.styles[feedStyleAt_].second;
    ++feedStyleAt_;
  }
  if (feedBreakAt_ < paragraph_.breaks.size() && paragraph_.breaks[feedBreakAt_] <= feedAt_) {
    if (setter_->EndLine()) {
      ++feedBreakAt_;
    }
    return false;
  }
  if (feedAt_ >= text.size()) {
    return true;
  }
  // As far as the style next changes, or the text next ends a line.
  std::size_t end = text.size();
  if (feedStyleAt_ < paragraph_.styles.size()) {
    end = std::min<std::size_t>(end, paragraph_.styles[feedStyleAt_].first);
  }
  if (feedBreakAt_ < paragraph_.breaks.size()) {
    end = std::min<std::size_t>(end, paragraph_.breaks[feedBreakAt_]);
  }
  feedAt_ += setter_->AddText(text.substr(feedAt_, end - feedAt_), feedStyle_);
  return false;
}

void TextViewer::PageSet() noexcept {
  if (!atEnd_ && page_ + 1 >= pages_.size()) {
    pages_.push_back(at_);
  }
  panel_.Show(GlyphPanel::Change::kTurn);
  phase_ = Phase::kShowing;
}

void TextViewer::PlaceLine(const layout::TextLine& line, std::int32_t baseline) noexcept {
  // On a line to be justified, the leftover width goes between its words.
  const std::int32_t available = panel_.PageWidth() - (2 * kMargin);
  const auto width = static_cast<std::int32_t>(line.width / layout::FaceMeasure::kUnitsToAPixel);
  const bool spread = !line.last && !line.overfull && line.spaces > 0 && width < available;
  baseline_ = baseline;
  placer_.Begin(*this, kMargin, spread ? static_cast<std::uint32_t>(available - width) : 0, line.spaces);
  // The line's text, one run of a single style at a time.
  const std::string_view text = paragraph_.text;
  const std::size_t end = std::min<std::size_t>(line.end, text.size());
  std::size_t nextStyle = 0;
  std::uint16_t style = kRegular;
  for (std::size_t at = line.begin; at < end;) {
    while (nextStyle < paragraph_.styles.size() && paragraph_.styles[nextStyle].first <= at) {
      style = paragraph_.styles[nextStyle].second;
      ++nextStyle;
    }
    const std::size_t until =
        nextStyle < paragraph_.styles.size() ? std::min<std::size_t>(end, paragraph_.styles[nextStyle].first) : end;
    placer_.Add(text.substr(at, until - at), style);
    at = until;
  }
  placer_.End(line.hyphen);
}

void TextViewer::OnGlyph(const draw::Glyph& glyph, std::int32_t pen, std::int32_t rise) noexcept {
  panel_.Place(glyph, pen, baseline_ - rise);
}

void TextViewer::Finished() noexcept {
  ++shown_;
  LogLine line;
  line.Text("text: page ")
      .Number(page_ + 1)
      .Text(", ")
      .Text(role_ == draw::FaceRole::kSerif ? "serif " : "sans ")
      .Number(sizes_[sizeIndex_])
      .Text(" px, ")
      .Count(lineCount_, " line, ", " lines, ")
      .Count(panel_.Glyphs().size(), " glyph", " glyphs")
      .Text(": set ")
      .Number(setUs_ / 1000)
      .Text(" ms, planes ")
      .Number(panel_.PlanesUs() / 1000)
      .Text(" ms, ")
      .Text(panel_.RefreshName())
      .Text(" ")
      .Number(panel_.RefreshUs() / 1000)
      .Text(" ms");
  if (panel_.GrayShown()) {
    line.Text(", gray planes ")
        .Number(panel_.GrayPlanesUs() / 1000)
        .Text(" ms, gray pass ")
        .Number(panel_.GrayPassUs() / 1000)
        .Text(" ms");
  }
  if (panel_.OldPlaneWritten()) {
    line.Text(", old plane ").Number(panel_.OldPlaneUs() / 1000).Text(" ms");
  }
  if (!panel_.GrayShown() && panel_.GrayNote() != nullptr) {
    line.Text("; no grays: ").Text(panel_.GrayNote());
  }
  if (panel_.LeftOut() > 0) {
    line.Text("; ").Count(panel_.LeftOut(), " glyph", " glyphs").Text(" left out");
  }
  if (atEnd_) {
    line.Text("; the end of the text");
  }
  stream_.SendText(line.View());
  phase_ = Phase::kIdle;
  if (tour_ && !tourDone_) {
    TourOn();
  }
}

void TextViewer::Fail() noexcept {
  file_.Close();
  state_ = State::kFailed;
}

}  // namespace bn::reader
