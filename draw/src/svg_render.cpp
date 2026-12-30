#include "draw/svg_render.h"

#include <algorithm>
#include <utility>

#include "core/endian.h"
#include "core/text.h"
#include "draw/svg_transform.h"

namespace bn::draw {

namespace {

using Kind = SvgTagToken::Kind;

// The product of two fractions of 255, as a fraction of 255.
constexpr std::uint8_t Both(std::uint8_t one, std::uint8_t other) noexcept {
  return static_cast<std::uint8_t>(((std::uint32_t{one} * other) + 127U) / 255U);
}

constexpr std::uint16_t BitOf(unsigned index) noexcept { return static_cast<std::uint16_t>(1U << index); }

// How the renderer handles an element, by its name.
enum class Fate : std::uint8_t {
  kSvg,
  kGroup,
  kPath,
  kRect,
  kCircle,
  kEllipse,
  kPolygon,
  kPolyline,
  kLine,
  kUse,
  kPassedOver,  // Neither it nor anything inside it is drawn; and it is reported if `note` is not zero.
};

struct ElementName {
  std::string_view name;
  Fate fate;
  std::uint32_t note;
};

constexpr std::uint32_t Noted(SvgLeftOut what) noexcept { return std::to_underlying(what); }

// The elements of SVG. The renderer skips, without reporting them, those that
// only hold what other elements refer to, or that describe the file: nothing
// inside them is drawn where it stands.
constexpr ElementName kElements[] = {
    {.name = "svg", .fate = Fate::kSvg, .note = 0},
    {.name = "g", .fate = Fate::kGroup, .note = 0},
    {.name = "path", .fate = Fate::kPath, .note = 0},
    {.name = "rect", .fate = Fate::kRect, .note = 0},
    {.name = "circle", .fate = Fate::kCircle, .note = 0},
    {.name = "ellipse", .fate = Fate::kEllipse, .note = 0},
    {.name = "polygon", .fate = Fate::kPolygon, .note = 0},
    {.name = "polyline", .fate = Fate::kPolyline, .note = 0},
    {.name = "line", .fate = Fate::kLine, .note = 0},
    {.name = "a", .fate = Fate::kGroup, .note = 0},
    {.name = "switch", .fate = Fate::kGroup, .note = Noted(SvgLeftOut::kSwitch)},
    {.name = "use", .fate = Fate::kUse, .note = 0},
    {.name = "image", .fate = Fate::kPassedOver, .note = Noted(SvgLeftOut::kImage)},
    {.name = "text", .fate = Fate::kPassedOver, .note = Noted(SvgLeftOut::kText)},
    {.name = "style", .fate = Fate::kPassedOver, .note = 0},
    {.name = "foreignObject", .fate = Fate::kPassedOver, .note = Noted(SvgLeftOut::kForeign)},
    {.name = "script", .fate = Fate::kPassedOver, .note = Noted(SvgLeftOut::kAnimation)},
    {.name = "animate", .fate = Fate::kPassedOver, .note = Noted(SvgLeftOut::kAnimation)},
    {.name = "animateColor", .fate = Fate::kPassedOver, .note = Noted(SvgLeftOut::kAnimation)},
    {.name = "animateMotion", .fate = Fate::kPassedOver, .note = Noted(SvgLeftOut::kAnimation)},
    {.name = "animateTransform", .fate = Fate::kPassedOver, .note = Noted(SvgLeftOut::kAnimation)},
    {.name = "set", .fate = Fate::kPassedOver, .note = Noted(SvgLeftOut::kAnimation)},
    {.name = "defs", .fate = Fate::kPassedOver, .note = 0},
    {.name = "symbol", .fate = Fate::kPassedOver, .note = 0},
    {.name = "clipPath", .fate = Fate::kPassedOver, .note = 0},
    {.name = "mask", .fate = Fate::kPassedOver, .note = 0},
    {.name = "marker", .fate = Fate::kPassedOver, .note = 0},
    {.name = "pattern", .fate = Fate::kPassedOver, .note = 0},
    {.name = "linearGradient", .fate = Fate::kPassedOver, .note = 0},
    {.name = "radialGradient", .fate = Fate::kPassedOver, .note = 0},
    {.name = "filter", .fate = Fate::kPassedOver, .note = 0},
    {.name = "title", .fate = Fate::kPassedOver, .note = 0},
    {.name = "desc", .fate = Fate::kPassedOver, .note = 0},
    {.name = "metadata", .fate = Fate::kPassedOver, .note = 0},
    {.name = "font", .fate = Fate::kPassedOver, .note = 0},
    {.name = "font-face", .fate = Fate::kPassedOver, .note = 0},
    {.name = "cursor", .fate = Fate::kPassedOver, .note = 0},
    {.name = "view", .fate = Fate::kPassedOver, .note = 0},
    {.name = "color-profile", .fate = Fate::kPassedOver, .note = 0},
};

// An element's name without the "svg:" some files write before it.
std::string_view Plain(std::string_view name) noexcept {
  constexpr std::string_view kPrefix = "svg:";
  if (name.size() > kPrefix.size() && name.starts_with(kPrefix)) {
    name.remove_prefix(kPrefix.size());
  }
  return name;
}

// Whether a declaration's value ends in "!important", which it takes off. The
// two parts of that may have space between them, and a comment, which has
// become a space by now.
bool TakeImportant(std::string_view& value) noexcept {
  constexpr std::string_view kWord = "important";
  std::string_view rest = core::TrimAsciiSpace(value);
  if (!core::EndsWithButForCase(rest, kWord)) {
    return false;
  }
  rest.remove_suffix(kWord.size());
  rest = core::TrimAsciiSpace(rest);
  if (!rest.ends_with('!')) {
    return false;
  }
  rest.remove_suffix(1);
  value = rest;
  return true;
}

// Takes the first word of `text`, which spaces separate, and leaves `text` at
// the word after it.
std::string_view TakeWord(std::string_view& text) noexcept {
  std::size_t end = 0;
  while (end < text.size() && !IsSvgSpace(text[end])) {
    ++end;
  }
  std::string_view word = text;
  word.remove_suffix(text.size() - end);
  while (end < text.size() && IsSvgSpace(text[end])) {
    ++end;
  }
  text.remove_prefix(end);
  return word;
}

// Whether `word` is one of the words of `list`, which single spaces separate,
// in letters of either case.
bool IsWordOf(std::string_view list, std::string_view word) noexcept {
  while (!list.empty()) {
    if (core::SameButForCase(TakeWord(list), word)) {
      return true;
    }
  }
  return false;
}

// The properties that hold an element's position and size, in CSS as well as in
// attributes (SVG 2, "Geometry Properties").
constexpr std::string_view kGeometryProperties = "x y width height rx ry cx cy r";

// Whether a `paint-order` puts the stroke before the fill. What it leaves out
// comes last, in the usual order: the fill, the stroke, the markers.
bool StrokesFirst(std::string_view order) noexcept {
  const std::string_view first = TakeWord(order);
  return core::SameButForCase(core::SameButForCase(first, "markers") ? TakeWord(order) : first, "stroke");
}

// Whether `value` is a display mode that draws the element itself.
// SetElementProperty handles "none", "contents" and "inherit". The value is one
// keyword, or the two or three that CSS combines: how the element lies among
// others, how it lays out its contents, and "list-item", whose contents only
// flow.
bool ShowsElement(std::string_view value) noexcept {
  // "compact" and "marker" are SVG 1.1's.
  constexpr std::string_view kAlone =
      "compact marker inline-block inline-table inline-flex inline-grid table-row-group table-header-group "
      "table-footer-group table-row table-column-group table-column table-cell table-caption ruby-base ruby-text "
      "ruby-base-container ruby-text-container";
  constexpr std::string_view kOutside = "block inline run-in";
  constexpr std::string_view kInside = "flow flow-root table flex grid ruby math";
  bool outside = false;
  bool inside = false;
  bool item = false;
  bool flows = true;
  std::size_t words = 0;
  while (!value.empty()) {
    const std::string_view word = TakeWord(value);
    ++words;
    if (IsWordOf(kAlone, word)) {
      return words == 1 && value.empty();
    }
    if (!outside && IsWordOf(kOutside, word)) {
      outside = true;
    } else if (!inside && IsWordOf(kInside, word)) {
      inside = true;
      flows = IsWordOf("flow flow-root", word);
    } else if (!item && core::SameButForCase(word, "list-item")) {
      item = true;
    } else {
      return false;
    }
  }
  return words > 0 && (!item || flows);
}

// Reads an `overflow` other than "inherit": one keyword, or one for each
// direction. The renderer clips to all four edges or to none, so `overflows` is
// whether both directions let the contents show. Returns false if the value is
// not one that CSS defines.
bool ReadOverflow(std::string_view value, bool& overflows) noexcept {
  bool shows = true;
  std::size_t words = 0;
  while (!value.empty()) {
    const std::string_view word = TakeWord(value);
    ++words;
    if (words > 2) {
      return false;
    }
    const bool clips = IsWordOf("hidden scroll clip", word);
    if (!clips && !IsWordOf("visible auto", word)) {
      return false;
    }
    shows = shows && !clips;
  }
  if (words == 0) {
    return false;
  }
  overflows = shows;
  return true;
}

Fixed Sum(Fixed one, Fixed other, bool& clamped) noexcept { return Clamp32(std::int64_t{one} + other, clamped); }

// Whether `classes`, a list separated by whitespace as `class` writes it,
// contains `name`.
bool HasClass(std::string_view classes, std::string_view name) noexcept {
  std::size_t at = 0;
  while (at < classes.size()) {
    while (at < classes.size() && IsSvgSpace(classes[at])) {
      ++at;
    }
    std::size_t end = at;
    while (end < classes.size() && !IsSvgSpace(classes[end])) {
      ++end;
    }
    if (end > at && std::string_view(classes.begin() + static_cast<std::ptrdiff_t>(at),
                                     classes.begin() + static_cast<std::ptrdiff_t>(end)) == name) {
      return true;
    }
    at = end;
  }
  return false;
}

// Scales a direction to be as long as it can be while its components stay
// within `most`: only its direction matters, and the longer it is, the more
// precisely it keeps that direction.
void Lengthen(std::int64_t& x, std::int64_t& y, std::int64_t most) noexcept {
  if (x == 0 && y == 0) {
    return;
  }
  const auto size = [](std::int64_t value) noexcept { return value < 0 ? -value : value; };
  while (std::max(size(x), size(y)) > most) {
    x = ShiftDown(x, 1);
    y = ShiftDown(y, 1);
  }
  while (std::max(size(x), size(y)) <= most / 2) {
    x *= 2;
    y *= 2;
  }
}

// Transforms a direction by a matrix, without the matrix's translation.
void Turn(const Matrix& matrix, std::int64_t& x, std::int64_t& y) noexcept {
  constexpr std::int64_t kMost = 1073741824;
  Lengthen(x, y, kMost);
  const std::int64_t across = ShiftDown((std::int64_t{matrix.a} * x) + (std::int64_t{matrix.c} * y), kCoefficientBits);
  const std::int64_t down = ShiftDown((std::int64_t{matrix.b} * x) + (std::int64_t{matrix.d} * y), kCoefficientBits);
  x = across;
  y = down;
  Lengthen(x, y, kMost);
}

// `over` times GrayRamp::kOne divided by `under`, which must not be zero: a
// position along a ramp. Clamped to GrayRamp::kFurthest in either direction.
std::int64_t Along(std::int64_t over, std::int64_t under) noexcept {
  constexpr std::int64_t kSmallEnough = 274877906944;  // 2^38: the remainder times kOne then fits in 64 bits.
  constexpr std::int64_t kMostWhole = 68719476736;     // 2^36: a whole number of ramps that is far enough.
  if (under < 0) {
    under = -under;
    over = -over;
  }
  while (under >= kSmallEnough) {
    under = ShiftDown(under, 1);
    over = ShiftDown(over, 1);
  }
  const std::int64_t whole = over / under;
  if (whole > kMostWhole || whole < -kMostWhole) {
    return whole > 0 ? GrayRamp::kFurthest : -GrayRamp::kFurthest;
  }
  const std::int64_t rest = over % under;
  return std::clamp((whole * GrayRamp::kOne) + ((rest * GrayRamp::kOne) / under), -GrayRamp::kFurthest,
                    GrayRamp::kFurthest);
}

}  // namespace

const char* SvgStatusName(SvgStatus status) noexcept {
  switch (status) {
    case SvgStatus::kOk:
      return "ok";
    case SvgStatus::kNotSvg:
      return "not svg";
    case SvgStatus::kMalformed:
      return "malformed";
    case SvgStatus::kTruncated:
      return "truncated";
  }
  return "unknown";
}

const char* SvgLeftOutName(SvgLeftOut what) noexcept {
  switch (what) {
    case SvgLeftOut::kText:
      return "text";
    case SvgLeftOut::kImage:
      return "a picture";
    case SvgLeftOut::kUse:
      return "a use of an undefined element";
    case SvgLeftOut::kStyleSheet:
      return "ignored style sheet content";
    case SvgLeftOut::kStroke:
      return "a stroke";
    case SvgLeftOut::kPaintServer:
      return "a paint other than an earlier linear gradient";
    case SvgLeftOut::kClip:
      return "a clip path";
    case SvgLeftOut::kMask:
      return "a mask";
    case SvgLeftOut::kFilter:
      return "a filter";
    case SvgLeftOut::kMarker:
      return "a marker";
    case SvgLeftOut::kForeign:
      return "a foreign object";
    case SvgLeftOut::kAnimation:
      return "animation or a script";
    case SvgLeftOut::kUnknownElement:
      return "an unknown element";
    case SvgLeftOut::kTooDeep:
      return "nesting too deep";
    case SvgLeftOut::kLateTransform:
      return "a transform that follows long path data";
    case SvgLeftOut::kBadValue:
      return "an invalid attribute value";
    case SvgLeftOut::kBadPath:
      return "path data with an error";
    case SvgLeftOut::kHeldNumber:
      return "a number too large";
    case SvgLeftOut::kGroupOpacity:
      return "opacity on a group";
    case SvgLeftOut::kViewportClip:
      return "the edges of a rotated or skewed nested svg";
    case SvgLeftOut::kSwitch:
      return "a switch";
    case SvgLeftOut::kUnknownEntity:
      return "an unknown entity";
    case SvgLeftOut::kNoRoom:
      return "definitions that did not fit";
    case SvgLeftOut::kUseLimit:
      return "a use beyond the reuse limits";
    case SvgLeftOut::kProperty:
      return "an unsupported style property";
  }
  return "unknown";
}

SvgRenderer::SvgRenderer() noexcept
    : flattener_(nowhere_, Matrix()), reader_(flattener_), strokeOut_(nowhere_, Matrix()) {}

void SvgRenderer::Begin(Canvas* canvas, Fixed width, Fixed height, Fixed tolerance, Steps* steps) noexcept {
  steps_ = steps;
  if (steps_) {
    steps_->path.Reset();
    steps_->fill = false;
  }
  tags_ = SvgTagReader();
  canvas_ = (canvas != nullptr && canvas->Rows() > 0) ? canvas : nullptr;
  width_ = width;
  height_ = height;
  tolerance_ = tolerance;
  status_ = SvgStatus::kOk;
  report_ = SvgReport();
  size_ = SvgSizeReader();
  levels_[0] = Level();
  levels_[0].viewWidth = width;
  levels_[0].viewHeight = height;
  depth_ = 0;
  skipping_ = 0;
  rootSeen_ = false;
  keptBytes_ = 0;
  recordBytes_ = 0;
  records_ = 0;
  rules_ = 0;
  keepingFrom_ = 0;
  keeping_ = false;
  blockFull_ = false;
  openIdCount_ = 0;
  reusing_ = 0;
  firstOfUse_ = false;
  sheet_ = SvgSheetReader();
  openingSheet_ = false;
  inSheet_ = false;
  shapeSeen_ = false;
  stopSeen_ = false;
  currentStopSeen_ = false;
  ruleMayStyleStop_ = false;
  ruleSize_ = 0;
  settingsAt_ = 0;
  ruleTooLong_ = false;
  paintElement_ = PaintElement::kNone;
  building_ = false;
  classesSize_ = 0;
  fillNameSize_ = 0;
  element_ = Element::kIgnored;
  attribute_ = Attribute::kIgnored;
  streaming_ = false;
  draining_ = false;
  stroking_ = false;
  strokeNext_ = false;
  DropHeld();
}

std::size_t SvgRenderer::Step(std::string_view bytes) noexcept {
  if (status_ != SvgStatus::kOk) {
    return bytes.size();
  }
  if (draining_) {
    Drain();
    return 0;
  }
  if (strokeNext_) {
    StrokeNext();
    return 0;
  }
  // The renderer finishes reading an element that a `use` is drawing again
  // before it reads any more of the file.
  if (reusing_ > 0) {
    ReuseSome();
    return 0;
  }
  std::size_t taken = 0;
  for (std::uint32_t tokens = 0; tokens < kTokensPerStep && taken < bytes.size(); ++tokens) {
    SvgTagToken token;
    const std::uint32_t before = tags_.Offset();
    std::size_t used = tags_.Next({bytes.data() + taken, bytes.size() - taken}, token);
    const bool failed = tags_.Status() != SvgTagStatus::kOk;
    // The renderer keeps what is inside `defs` as it goes by, exactly as
    // written, and before it acts on it, so that an element is complete by the
    // time its end makes it available for use. The renderer gives none of it
    // back: it draws nothing in `defs` as it reads it, so it never consumes
    // only part of a value there. If the tags contain an error, the renderer
    // keeps only what came before the error, whatever else the call was given.
    //
    // It does not keep text that nothing reads again, which a font inside a
    // style sheet or a picture can make far longer than the memory. That text
    // is the last of the bytes that the token was read from. Counting it in
    // `keepingFrom_` keeps the position of what follows it right.
    if (keeping_) {
      std::string_view passing(bytes.data() + taken,
                               failed ? std::min<std::size_t>(tags_.ErrorOffset() - before, used) : used);
      if (IsNotReadAgain(token)) {
        passing.remove_suffix(token.text.size());
        keepingFrom_ += static_cast<std::uint32_t>(token.text.size());
      }
      Keep(passing);
    }
    const bool enough = Handle(tags_, token, used);
    taken += used;
    if (failed) {
      status_ = SvgStatus::kMalformed;
    }
    if (status_ != SvgStatus::kOk) {
      return bytes.size();
    }
    if (enough || draining_ || strokeNext_ || reusing_ > 0) {
      break;
    }
  }
  return taken;
}

bool SvgRenderer::Handle(SvgTagReader& reader, const SvgTagToken& token, std::size_t& taken) noexcept {
  if (!size_.Size().known) {
    // What the file's first tag specifies about the drawing's size.
    size_.Take(token);
    if (size_.BadValue()) {
      Note(SvgLeftOut::kBadValue);
    }
    if (size_.Clamped()) {
      Note(SvgLeftOut::kHeldNumber);
    }
  }
  switch (token.kind) {
    case Kind::kNone:
      break;
    case Kind::kText:
      if (inSheet_) {
        ReadSheet(token.text);
      }
      break;
    case Kind::kOpen:
      // Where the element begins among the kept bytes, if the renderer is
      // keeping them.
      tagAt_ = reader.TagOffset() - keepingFrom_;
      Open(token.text);
      break;
    case Kind::kAttribute:
      BeginAttribute(token.text);
      break;
    case Kind::kValue: {
      if (attribute_ == Attribute::kId) {
        // Not held: the renderer records only where the name is written among
        // the kept bytes, and a piece of it straight from the file is the last
        // of those bytes so far. The renderer does not keep an entity as what
        // it stands for, so it cannot compare a name written with one against
        // the name that a `use` refers to.
        if (!token.ofInput) {
          idPlain_ = false;
        } else if (idLength_ == 0) {
          idAt_ = reader.Offset() - static_cast<std::uint32_t>(token.text.size()) - keepingFrom_;
        }
        idLength_ += static_cast<std::uint32_t>(token.text.size());
        break;
      }
      const std::size_t wanted = TakeValue(token.text, token.ofInput);
      if (wanted < token.text.size()) {
        reader.GiveBack(token.text.size() - wanted);
        taken -= token.text.size() - wanted;
        return true;
      }
      return streaming_;
    }
    case Kind::kOpened:
      return Opened(token.empty);
    case Kind::kClose:
      return Close();
  }
  return false;
}

// ---- Kept definitions, and drawing them again ----

std::span<std::uint8_t> SvgRenderer::FreeRoom() const noexcept {
  return block_.subspan(keptBytes_, block_.size() - recordBytes_ - keptBytes_);
}

void SvgRenderer::BeginKeeping(bool hidden) noexcept {
  keeping_ = true;
  keepingHidden_ = hidden;
  // The kept bytes are a run of the file from here on, after whatever the
  // renderer kept before: an element's position among them is its position in
  // the file minus `keepingFrom_`.
  keepingFrom_ = tags_.Offset() - keptBytes_;
  openIdCount_ = 0;
}

void SvgRenderer::Keep(std::string_view bytes) noexcept {
  if (blockFull_) {
    return;
  }
  // Keeps as much as there is room for between the bytes already kept and the
  // records at the other end, so that how much the renderer keeps in the end
  // does not depend on the pieces the file came in.
  std::size_t room = FreeRoom().size();
  if (keepingHidden_) {
    // A hidden element may keep no more once a share of the memory is in use.
    const std::size_t taken = block_.size() - room;
    const std::size_t share = block_.size() / kHiddenShare;
    room = share - std::min(share, taken);
  }
  const std::size_t fits = std::min(bytes.size(), room);
  std::copy_n(bytes.begin(), fits, FreeRoom().begin());
  keptBytes_ += static_cast<std::uint32_t>(fits);
  report_.kept = keptBytes_;
  if (fits < bytes.size() && keepingHidden_) {
    // The rest of the hidden element is not kept. A `use` may never refer to
    // it, so the renderer reports only a `use` that does.
    keeping_ = false;
  } else if (fits < bytes.size()) {
    // The renderer keeps nothing more from here on. It can still use what it
    // kept whole.
    blockFull_ = true;
    Note(SvgLeftOut::kNoRoom);
  }
}

void SvgRenderer::Define(std::uint32_t at, std::uint32_t idAt) noexcept {
  static_cast<void>(AddRecord(Record::kDefinition, at, idAt, {}));
}

bool SvgRenderer::AddRecord(Record kind, std::uint32_t number, std::uint32_t other,
                            std::span<const std::uint8_t> said) noexcept {
  // The record goes below the previous one: records fill the memory from its
  // end backwards.
  const std::size_t size = kBytesPerDefinition + said.size();
  if (blockFull_ || size > FreeRoom().size()) {
    blockFull_ = true;
    Note(SvgLeftOut::kNoRoom);
    return false;
  }
  const std::size_t top = block_.size() - recordBytes_;
  std::ranges::copy(said, block_.subspan(top - size, said.size()).begin());
  const std::span<std::uint8_t> head = block_.subspan(top - kBytesPerDefinition, kBytesPerDefinition);
  core::StoreLe32(head.first<4>(), (std::uint32_t{std::to_underlying(kind)} << 24U) | (number & 0xFFFFFFU));
  core::StoreLe32(head.last<4>(), other);
  recordBytes_ += static_cast<std::uint32_t>(size);
  ++records_;
  return true;
}

bool SvgRenderer::RecordAt(std::uint32_t top, Kept& kept) const noexcept {
  const std::size_t lowest = block_.size() - recordBytes_;
  if (top <= lowest || top > block_.size() || top - lowest < kBytesPerDefinition) {
    return false;
  }
  const std::span<const std::uint8_t> head = block_.subspan(top - kBytesPerDefinition, kBytesPerDefinition);
  const std::uint32_t first = core::LoadLe32(head.first<4>());
  kept.kind = static_cast<Record>(first >> 24U);
  kept.number = first & 0xFFFFFFU;
  kept.other = core::LoadLe32(head.last<4>());
  const std::uint32_t said = kept.kind == Record::kDefinition ? 0 : kept.number;
  if (std::size_t{said} + kBytesPerDefinition > top - lowest) {
    return false;
  }
  kept.top = top;
  kept.bottom = top - static_cast<std::uint32_t>(kBytesPerDefinition) - said;
  kept.said = block_.subspan(kept.bottom, said);
  return true;
}

bool SvgRenderer::Find(std::uint32_t& at) const noexcept {
  Kept kept;
  for (auto top = static_cast<std::uint32_t>(block_.size()); RecordAt(top, kept); top = kept.bottom) {
    if (kept.kind != Record::kDefinition) {
      continue;
    }
    const std::uint32_t idAt = kept.other;
    // The element has that name if the letters match and the name ends there,
    // with the quotation mark that it began with, which is the byte before it.
    if (idAt == 0 || std::size_t{idAt} + wantedSize_ >= keptBytes_) {
      continue;
    }
    const std::span<const std::uint8_t> written = block_.subspan(idAt, wantedSize_);
    if (std::equal(written.begin(), written.end(), wanted_.begin(),
                   [](std::uint8_t one, char other) noexcept { return one == static_cast<std::uint8_t>(other); }) &&
        block_[idAt + wantedSize_] == block_[idAt - 1]) {
      at = kept.number;
      return true;
    }
  }
  return false;
}

std::uint32_t SvgRenderer::FindGradient(std::string_view name, bool orRadial) const noexcept {
  Kept kept;
  for (auto top = static_cast<std::uint32_t>(block_.size()); RecordAt(top, kept); top = kept.bottom) {
    // The data of a gradient's record begins with its name.
    if ((kept.kind == Record::kGradient || (orRadial && kept.kind == Record::kRadialGradient)) && !kept.said.empty() &&
        kept.said[0] < kept.said.size() && core::TextOf(kept.said.subspan(1, kept.said[0])) == name) {
      return kept.top;
    }
  }
  return 0;
}

bool SvgRenderer::IsNotReadAgain(const SvgTagToken& token) const noexcept {
  if (!token.ofInput) {
    return false;  // An entity, which is not in the file as the token's text.
  }
  // The renderer draws no text, and reads a style sheet only from the file. An
  // `id` is what a `use` finds the element by.
  return token.kind == Kind::kText || (token.kind == Kind::kValue && neverDrawn_ && attribute_ != Attribute::kId);
}

// ---- A style sheet ----

void SvgRenderer::ReadSheet(std::string_view piece) noexcept {
  for (;;) {
    SvgSheetToken token;
    piece.remove_prefix(sheet_.Next(piece, token));
    switch (token.kind) {
      case SvgSheetToken::Kind::kNone:
        return;
      case SvgSheetToken::Kind::kSelector: {
        const std::string_view name = token.selector.name;
        if (ruleSize_ == 0) {
          rule_[0] = 0;
          ruleSize_ = 1;
        }
        if (settingsAt_ != 0 || name.size() > UINT8_MAX || ruleSize_ + 2 + name.size() > rule_.size() ||
            rule_[0] == UINT8_MAX) {
          ruleTooLong_ = true;
          break;
        }
        if (token.selector.kind == SvgSelector::Kind::kClass || name == "stop") {
          ruleMayStyleStop_ = true;
        }
        rule_[ruleSize_] = token.selector.kind == SvgSelector::Kind::kClass ? 0 : 1;
        rule_[ruleSize_ + 1] = static_cast<std::uint8_t>(name.size());
        std::ranges::copy(name, rule_.begin() + ruleSize_ + 2);
        ruleSize_ += static_cast<std::uint32_t>(2 + name.size());
        ++rule_[0];
        break;
      }
      case SvgSheetToken::Kind::kDeclaration: {
        if (ruleSize_ == 0) {
          break;
        }
        std::string_view value = token.value;
        const bool important = TakeImportant(value);
        value = core::TrimAsciiSpace(value);
        Property property = PropertyOf(token.property);
        if (property == Property::kNone) {
          // The renderer does not keep what it has no use for. It reports a
          // position or a size, by its name, on an element that has one.
          if (!IsWordOf(kGeometryProperties, token.property)) {
            break;
          }
          value = token.property;
        } else if (!IsValid(property, value)) {
          // CSS ignores the declaration, so it hides no other that sets the
          // same property.
          property = Property::kNone;
          value = {};
        }
        // A rule for a gradient's stop styles only the stops after it.
        if (ruleMayStyleStop_ && stopSeen_ &&
            (property == Property::kStopColor || property == Property::kStopOpacity ||
             (property == Property::kColor && currentStopSeen_))) {
          Note(SvgLeftOut::kStyleSheet);
        }
        if (settingsAt_ == 0) {
          if (ruleSize_ + 1 > rule_.size()) {
            ruleTooLong_ = true;
            break;
          }
          settingsAt_ = ruleSize_;
          rule_[ruleSize_] = 0;
          ++ruleSize_;
        }
        if (value.size() > UINT8_MAX || ruleSize_ + 2 + value.size() > rule_.size() ||
            rule_[settingsAt_] == UINT8_MAX) {
          ruleTooLong_ = true;
          break;
        }
        rule_[ruleSize_] = static_cast<std::uint8_t>(std::to_underlying(property) | (important ? kImportant : 0U));
        rule_[ruleSize_ + 1] = static_cast<std::uint8_t>(value.size());
        std::ranges::copy(value, rule_.begin() + ruleSize_ + 2);
        ruleSize_ += static_cast<std::uint32_t>(2 + value.size());
        ++rule_[settingsAt_];
        break;
      }
      case SvgSheetToken::Kind::kRuleEnd:
        EndRule();
        break;
    }
  }
}

void SvgRenderer::EndRule() noexcept {
  if (ruleTooLong_) {
    Note(SvgLeftOut::kStyleSheet);
  } else if (ruleSize_ > 0 && rule_[0] > 0 && settingsAt_ != 0 && rule_[settingsAt_] > 0 &&
             AddRecord(Record::kRule, ruleSize_, 0, std::span(rule_).first(ruleSize_))) {
    ++rules_;
    report_.rules = rules_;
  }
  ruleSize_ = 0;
  settingsAt_ = 0;
  ruleTooLong_ = false;
  ruleMayStyleStop_ = false;
}

void SvgRenderer::Style() noexcept {
  // For each property, the value from the winning rule, and the weight that it
  // won by: 1 for a class, 0 for an element's name, and kImportantWeight more
  // for a declaration with "!important".
  constexpr int kImportantWeight = 2;
  struct Winner {
    std::uint32_t at = 0;
    std::uint8_t size = 0;
    int counts = -1;
  };
  std::array<Winner, kProperties> winners{};
  const std::string_view classes(classes_.data(), classesSize_);
  const std::string_view element(elementName_.data(), elementNameSize_);
  Kept kept;
  std::uint32_t seen = 0;
  for (auto top = static_cast<std::uint32_t>(block_.size()); seen < rules_ && RecordAt(top, kept); top = kept.bottom) {
    if (kept.kind != Record::kRule) {
      continue;
    }
    ++seen;
    const std::span<const std::uint8_t> said = kept.said;
    // Each entry is a byte, a length byte, and as many bytes as that length.
    std::size_t at = 1;
    const auto fits = [&said](std::size_t from) noexcept {
      return from + 2 <= said.size() && from + 2 + said[from + 1] <= said.size();
    };
    int counts = -1;
    for (std::uint8_t selector = 0; !said.empty() && selector < said[0]; ++selector) {
      if (!fits(at)) {
        break;
      }
      const std::string_view name = core::TextOf(said.subspan(at + 2, said[at + 1]));
      if (said[at] == 0 && HasClass(classes, name)) {
        counts = 1;
      } else if (said[at] == 1 && !element.empty() && name == element) {
        counts = std::max(counts, 0);
      }
      at += 2 + std::size_t{said[at + 1]};
    }
    if (counts < 0 || at >= said.size()) {
      continue;
    }
    const std::uint8_t settings = said[at];
    ++at;
    for (std::uint8_t setting = 0; setting < settings && fits(at); ++setting) {
      const std::size_t property = said[at] & (kImportant - 1U);
      const int weight = counts + ((said[at] & kImportant) != 0 ? kImportantWeight : 0);
      const auto consider = [&](std::size_t index) noexcept {
        if (index < kProperties && weight >= winners[index].counts) {
          winners[index] = {
              .at = static_cast<std::uint32_t>(kept.bottom + at + 2), .size = said[at + 1], .counts = weight};
        }
      };
      if (property == std::to_underlying(Property::kNone)) {
        // One that the renderer only reports.
        const std::string_view name = core::TextOf(said.subspan(at + 2, said[at + 1]));
        if (name.empty()) {
          Note(SvgLeftOut::kBadValue);
        } else if (IsWordOf(GeometryProperties(), name)) {
          Note(SvgLeftOut::kProperty);
        }
      } else if (property == std::to_underlying(Property::kMarker)) {
        consider(std::to_underlying(Property::kMarkerStart));
        consider(std::to_underlying(Property::kMarkerMid));
        consider(std::to_underlying(Property::kMarkerEnd));
      } else {
        consider(property);
      }
      at += 2 + std::size_t{said[at + 1]};
    }
  }
  for (std::size_t property = 1; property < kProperties; ++property) {
    if (winners[property].counts >= 0) {
      SetProperty(static_cast<Property>(property),
                  core::TextOf(block_.subspan(winners[property].at, winners[property].size)), false,
                  winners[property].counts >= kImportantWeight);
    }
  }
}

// ---- A gradient ----

// The bits of Gradient::set: its ends, then its units, its transform and its
// spread.
constexpr unsigned kUnitsBit = 4;
constexpr unsigned kTransformBit = 5;
constexpr unsigned kSpreadBit = 6;

// A gradient's record: its name and the name of the gradient that it has yet to
// inherit from, each after a byte for its length; what it specifies, its units
// and spread, and how many stops it has, a byte each; those of its ends and its
// transform that it specifies; and its stops.
constexpr std::size_t kEndBytes = 9;
constexpr std::size_t kTransformBytes = 24;
constexpr std::size_t kStopBytes = 4;
constexpr std::size_t kLongestGradient = (2 * (1 + SvgRenderer::kLongestId)) + 3 + (4 * kEndBytes) + kTransformBytes +
                                         (SvgRenderer::kMostStops * kStopBytes);

std::size_t SvgRenderer::Pack(const Gradient& gradient, std::span<std::uint8_t> said) noexcept {
  std::size_t at = 0;
  const auto name = [&said, &at](const std::array<char, kLongestId>& text, std::uint8_t size) noexcept {
    said[at] = size;
    std::copy_n(text.begin(), size, said.subspan(at + 1, size).begin());
    at += 1 + std::size_t{size};
  };
  name(gradient.name, gradient.nameSize);
  name(gradient.link, gradient.linkSize);
  said[at] = gradient.set;
  said[at + 1] =
      static_cast<std::uint8_t>((gradient.userSpace ? 1U : 0U) | (unsigned{std::to_underlying(gradient.spread)} << 1U));
  said[at + 2] = gradient.stops;
  at += 3;
  for (std::size_t end = 0; end < gradient.ends.size(); ++end) {
    if ((gradient.set & (1U << end)) != 0) {
      core::StoreLe64(said, at, static_cast<std::uint64_t>(gradient.ends[end].value));
      said[at + 8] = std::to_underlying(gradient.ends[end].unit);
      at += kEndBytes;
    }
  }
  if ((gradient.set & (1U << kTransformBit)) != 0) {
    for (const std::int32_t part : {gradient.transform.a, gradient.transform.b, gradient.transform.c,
                                    gradient.transform.d, gradient.transform.e, gradient.transform.f}) {
      core::StoreLe32(said, at, static_cast<std::uint32_t>(part));
      at += 4;
    }
  }
  for (std::size_t stop = 0; stop < gradient.stops; ++stop) {
    said[at] = static_cast<std::uint8_t>(gradient.offsets[stop]);
    said[at + 1] = static_cast<std::uint8_t>(gradient.offsets[stop] >> 8U);
    said[at + 2] = gradient.grays[stop];
    said[at + 3] = gradient.alphas[stop];
    at += kStopBytes;
  }
  return at;
}

bool SvgRenderer::Unpack(std::span<const std::uint8_t> said, Gradient& gradient) noexcept {
  gradient = Gradient();
  std::size_t at = 0;
  const auto has = [&said, &at](std::size_t bytes) noexcept { return bytes <= said.size() - at; };
  const auto name = [&said, &at, &has](std::array<char, kLongestId>& text, std::uint8_t& size) noexcept {
    if (!has(1) || said[at] > kLongestId || !has(1 + std::size_t{said[at]})) {
      return false;
    }
    size = said[at];
    std::ranges::copy(said.subspan(at + 1, size), text.begin());
    at += 1 + std::size_t{size};
    return true;
  };
  if (!name(gradient.name, gradient.nameSize) || !name(gradient.link, gradient.linkSize) || !has(3)) {
    return false;
  }
  gradient.set = said[at];
  gradient.userSpace = (said[at + 1] & 1U) != 0;
  gradient.spread = static_cast<GrayRamp::Spread>(std::min((static_cast<unsigned>(said[at + 1]) >> 1U) & 3U, 2U));
  gradient.stops = std::min<std::uint8_t>(said[at + 2], kMostStops);
  at += 3;
  for (std::size_t end = 0; end < gradient.ends.size(); ++end) {
    if ((gradient.set & (1U << end)) != 0) {
      if (!has(kEndBytes)) {
        return false;
      }
      gradient.ends[end] = {
          .value = static_cast<std::int64_t>(core::LoadLe64(said, at)),
          .unit = static_cast<SvgUnit>(std::min<unsigned>(said[at + 8], unsigned{std::to_underlying(SvgUnit::kEx)}))};
      at += kEndBytes;
    }
  }
  if ((gradient.set & (1U << kTransformBit)) != 0) {
    if (!has(kTransformBytes)) {
      return false;
    }
    std::array<std::int32_t, 6> parts{};
    for (std::int32_t& part : parts) {
      part = static_cast<std::int32_t>(core::LoadLe32(said, at));
      at += 4;
    }
    gradient.transform = {.a = parts[0], .b = parts[1], .c = parts[2], .d = parts[3], .e = parts[4], .f = parts[5]};
  }
  if (!has(kStopBytes * std::size_t{gradient.stops})) {
    return false;
  }
  for (std::size_t stop = 0; stop < gradient.stops; ++stop) {
    gradient.offsets[stop] =
        static_cast<std::uint16_t>(static_cast<unsigned>(said[at]) | (static_cast<unsigned>(said[at + 1]) << 8U));
    gradient.grays[stop] = said[at + 2];
    gradient.alphas[stop] = said[at + 3];
    at += kStopBytes;
  }
  return true;
}

void SvgRenderer::SetPaint(std::string_view value) noexcept {
  value = core::TrimAsciiSpace(value);
  bool clamped = false;
  const auto name = [&value](std::array<char, kLongestId>& to, std::uint8_t& size) noexcept {
    if (value.size() <= to.size()) {
      std::ranges::copy(value, to.begin());
      size = static_cast<std::uint8_t>(value.size());
    }
  };
  switch (paintSlot_) {
    case PaintSlot::kName:
      name(gradient_.name, gradient_.nameSize);
      break;
    case PaintSlot::kLink:
      if (value.size() > 1 && value.front() == '#') {
        value.remove_prefix(1);
        name(gradient_.link, gradient_.linkSize);
      }
      break;
    case PaintSlot::kX1:
    case PaintSlot::kY1:
    case PaintSlot::kX2:
    case PaintSlot::kY2: {
      if (gradient_.radial) {
        break;  // Not attributes of a radial gradient.
      }
      const auto end = std::size_t{std::to_underlying(paintSlot_)} - std::size_t{std::to_underlying(PaintSlot::kX1)};
      SvgLength length;
      if (ParseSvgLength(value, length, clamped)) {
        gradient_.ends[end] = length;
        gradient_.set = static_cast<std::uint8_t>(gradient_.set | (1U << end));
      } else {
        Note(SvgLeftOut::kBadValue);
      }
      break;
    }
    case PaintSlot::kUnits:
      if (value == "userSpaceOnUse" || value == "objectBoundingBox") {
        gradient_.userSpace = value == "userSpaceOnUse";
        gradient_.set = static_cast<std::uint8_t>(gradient_.set | (1U << kUnitsBit));
      }
      break;
    case PaintSlot::kTransform: {
      Matrix matrix;
      if (ParseSvgTransform(value, matrix, clamped)) {
        gradient_.transform = matrix;
        gradient_.set = static_cast<std::uint8_t>(gradient_.set | (1U << kTransformBit));
      } else {
        Note(SvgLeftOut::kBadValue);
      }
      break;
    }
    case PaintSlot::kSpread:
      // Matched exactly as SVG writes them, as the units are.
      if (value == "pad" || value == "reflect" || value == "repeat") {
        gradient_.spread = value == "reflect"  ? GrayRamp::Spread::kReflect
                           : value == "repeat" ? GrayRamp::Spread::kRepeat
                                               : GrayRamp::Spread::kPad;
        gradient_.set = static_cast<std::uint8_t>(gradient_.set | (1U << kSpreadBit));
      }
      break;
    case PaintSlot::kOffset: {
      SvgLength length;
      if (ParseSvgLength(value, length, clamped)) {
        const Fixed part = std::clamp<Fixed>(LengthIn(length, kFixedOne, clamped), 0, kFixedOne);
        stopOffset_ = static_cast<std::uint16_t>((std::int64_t{part} * UINT16_MAX + (kFixedOne / 2)) / kFixedOne);
      } else {
        Note(SvgLeftOut::kBadValue);
      }
      break;
    }
  }
  if (clamped) {
    Note(SvgLeftOut::kHeldNumber);
  }
}

void SvgRenderer::AddStop() noexcept {
  if (gradient_.stops == kMostStops) {
    Note(SvgLeftOut::kPaintServer);
    return;
  }
  stopSeen_ = true;
  currentStopSeen_ = currentStopSeen_ || stopStyle_.isCurrent;
  const std::size_t stop = gradient_.stops;
  // The ramp treats a stop that comes before the previous stop as being at
  // the previous stop's position (GrayRamp::Begin()).
  gradient_.offsets[stop] = stopOffset_;
  gradient_.grays[stop] = stopStyle_.isCurrent ? stopStyle_.color : stopStyle_.gray;
  gradient_.alphas[stop] = Both(stopStyle_.isCurrent ? stopStyle_.colorAlpha : stopStyle_.alpha, stopStyle_.opacity);
  ++gradient_.stops;
}

bool SvgRenderer::EndGradient() noexcept {
  building_ = false;
  if (gradient_.nameSize == 0) {
    return false;  // Nothing can refer to it.
  }
  // The renderer completes a gradient as it keeps it, so a gradient that this
  // one names is complete already, unless that one names a gradient that is
  // later in the file. Then this one has yet to inherit from the later one too.
  const bool looked = gradient_.linkSize > 0;
  if (looked) {
    InheritFromLink(gradient_);
  }
  std::array<std::uint8_t, kLongestGradient> said{};
  const std::size_t size = Pack(gradient_, said);
  if (AddRecord(gradient_.radial ? Record::kRadialGradient : Record::kGradient, static_cast<std::uint32_t>(size), 0,
                std::span(said).first(size)) &&
      !gradient_.radial) {
    ++report_.gradients;
  }
  return looked;
}

void SvgRenderer::InheritFromLink(Gradient& gradient) noexcept {
  Kept kept;
  Gradient named;
  ++report_.looked;
  const std::uint32_t top = FindGradient({gradient.link.data(), gradient.linkSize}, true);
  if (top == 0 || !RecordAt(top, kept) || !Unpack(kept.said, named)) {
    return;
  }
  // SVG 2, "Using paint servers as templates".
  if (gradient.stops == 0) {
    gradient.stops = named.stops;
    gradient.offsets = named.offsets;
    gradient.grays = named.grays;
    gradient.alphas = named.alphas;
  }
  const auto inherits = [&gradient](std::size_t bit) noexcept { return (gradient.set & (1U << bit)) == 0; };
  for (std::size_t end = 0; end < gradient.ends.size(); ++end) {
    if (inherits(end)) {
      gradient.ends[end] = named.ends[end];
    }
  }
  if (inherits(kUnitsBit)) {
    gradient.userSpace = named.userSpace;
  }
  if (inherits(kTransformBit)) {
    gradient.transform = named.transform;
  }
  if (inherits(kSpreadBit)) {
    gradient.spread = named.spread;
  }
  gradient.set |= named.set;
  gradient.link = named.link;
  gradient.linkSize = named.linkSize;
}

bool SvgRenderer::Ramp(const Filling& filling) noexcept {
  Kept kept;
  Gradient gradient;
  if (!RecordAt(filling.gradient, kept) || !Unpack(kept.said, gradient)) {
    return false;
  }
  if (gradient.linkSize > 0) {
    // It names a gradient that came after it, which the renderer may have kept
    // by now. The renderer looks no further, so that this is one search.
    InheritFromLink(gradient);
    if (gradient.linkSize > 0) {
      Note(SvgLeftOut::kPaintServer);
    }
  }
  if (gradient.stops == 0) {
    return false;  // With no stops it paints nothing.
  }
  // Its stops, with the position of each in the filler's terms.
  const std::size_t last = gradient.stops - 1;
  ramp_.stops = gradient.stops;
  for (std::size_t stop = 0; stop < gradient.stops; ++stop) {
    ramp_.offsets[stop] = static_cast<std::int32_t>(
        ((std::int64_t{gradient.offsets[stop]} * GrayRamp::kOne) + (UINT16_MAX / 2)) / UINT16_MAX);
    ramp_.grays[stop] = gradient.grays[stop];
    ramp_.alphas[stop] = gradient.alphas[stop];
  }
  ramp_.spread = gradient.spread;

  // Where it runs from and to, in its own space: from zero to one across the
  // shape's box, unless it is in the space that the shape is drawn in.
  bool clamped = false;
  const bool user = gradient.userSpace;
  std::array<Fixed, 4> ends{};
  for (std::size_t end = 0; end < ends.size(); ++end) {
    const Fixed whole = !user ? kFixedOne : (end % 2 == 0 ? filling.viewWidth : filling.viewHeight);
    ends[end] = LengthIn(gradient.ends[end], whole, clamped);
  }
  Point from;
  Point size;
  if (!user) {
    // A shape with no width or no height has no box to lay the gradient over.
    if (!flattener_.HasBounds()) {
      return false;
    }
    from = flattener_.BoundsFrom();
    size = {.x = Sum(flattener_.BoundsTo().x, -from.x, clamped), .y = Sum(flattener_.BoundsTo().y, -from.y, clamped)};
    if (size.x <= 0 || size.y <= 0) {
      return false;
    }
  }
  if (ends[0] == ends[2] && ends[1] == ends[3]) {
    // A gradient of zero length is its last stop throughout.
    ramp_.stops = 1;
    ramp_.offsets[0] = 0;
    ramp_.grays[0] = gradient.grays[last];
    ramp_.alphas[0] = gradient.alphas[last];
    ramp_.Begin();
    ramp_.at = 0;
    ramp_.across = 0;
    ramp_.down = 0;
    return true;
  }
  // From its own space to pixels.
  const auto inPixels = [&](Fixed x, Fixed y) noexcept {
    Point point = Apply(gradient.transform, {.x = x, .y = y}, clamped);
    if (!user) {
      point = {.x = Clamp32(from.x + ShiftDown(std::int64_t{point.x} * size.x, kFixedBits), clamped),
               .y = Clamp32(from.y + ShiftDown(std::int64_t{point.y} * size.y, kFixedBits), clamped)};
    }
    return Apply(filling.matrix, point, clamped);
  };
  const Point start = inPixels(ends[0], ends[1]);
  const Point stop = inPixels(ends[2], ends[3]);
  // Its gray is constant along lines perpendicular to it in its own space,
  // which need not be perpendicular to it in pixels. This is the direction of
  // those lines.
  std::int64_t alongX = -(std::int64_t{ends[3]} - ends[1]);
  std::int64_t alongY = std::int64_t{ends[2]} - ends[0];
  Turn(gradient.transform, alongX, alongY);
  if (!user) {
    alongX *= size.x;
    alongY *= size.y;
  }
  Turn(filling.matrix, alongX, alongY);
  constexpr std::int64_t kShort = 16777216;
  Lengthen(alongX, alongY, kShort);
  // How far along the gradient a position is: its distance across those lines
  // from the start, divided by that of the stop.
  const std::int64_t toStopX = std::int64_t{stop.x} - start.x;
  const std::int64_t toStopY = std::int64_t{stop.y} - start.y;
  const std::int64_t whole = (alongX * toStopY) - (alongY * toStopX);
  if (whole == 0) {
    return false;  // The shape is drawn flat, and has no inside.
  }
  constexpr std::int64_t kMiddle = kFixedOne / 2;
  ramp_.across = Along(-alongY * kFixedOne, whole);
  ramp_.down = Along(alongX * kFixedOne, whole);
  ramp_.at = Along((alongX * (kMiddle - start.y)) - (alongY * (kMiddle - start.x)), whole);
  ramp_.Begin();
  if (clamped) {
    Note(SvgLeftOut::kHeldNumber);
  }
  return true;
}

bool SvgRenderer::OpenUse(bool empty) noexcept {
  // What it draws stands where the `use` does: translated by the `use`'s `x`
  // and `y`, and then transformed by its `transform`, so that `x` and `y` are
  // in the coordinates that the transform sets up. The element inherits from
  // the `use` whatever paint it does not specify itself: the `use` acts as a
  // group around it.
  bool clamped = false;
  pending_.matrix = ElementMatrix();
  const Fixed x = LengthAt(kX, 0);
  const Fixed y = LengthAt(kY, 0);
  if (x != 0 || y != 0) {
    pending_.matrix = Multiply(pending_.matrix, Translation(x, y), clamped);
  }
  if (clamped) {
    Note(SvgLeftOut::kHeldNumber);
  }
  if (pending_.display != Display::kContents) {
    pending_.opacity = Both(Parent().opacity, pending_.ownOpacity);
  }
  // The renderer does not draw anything written inside a `use`.
  const std::uint32_t skippingAfter = empty ? 0 : 1;
  if (pending_.display == Display::kNone || unreadable_) {
    skipping_ = skippingAfter;
    return false;
  }
  if (!hasWanted_) {
    Note(SvgLeftOut::kUse);
    skipping_ = skippingAfter;
    return false;
  }
  // Looking for the element it refers to searches everything that is defined,
  // so from here on this is enough work for one call, whether or not the search
  // finds it.
  std::uint32_t at = 0;
  ++report_.looked;
  if (!Find(at)) {
    Note(SvgLeftOut::kUse);
    skipping_ = skippingAfter;
    return true;
  }
  if (reusing_ == kDeepestUse || report_.reused >= kMostReused) {
    Note(SvgLeftOut::kUseLimit);
    skipping_ = skippingAfter;
    return true;
  }
  if (depth_ == kDeepest) {
    Note(SvgLeftOut::kTooDeep);
    skipping_ = skippingAfter;
    return true;
  }
  if (pending_.display != Display::kContents && pending_.ownOpacity != 255) {
    Note(SvgLeftOut::kGroupOpacity);
  }
  Reuse& reuse = reuses_[reusing_];
  reuse = Reuse();
  reuse.at = at;
  reuse.levels = depth_;
  // The reading of the file itself continues from here once this reuse ends.
  reuse.skipping = skippingAfter;
  ++reusing_;
  skipping_ = 0;
  ++depth_;
  levels_[depth_] = pending_;
  report_.deepest = std::max(report_.deepest, depth_);
  // The renderer reads the element it refers to next. If that is an `svg`,
  // its width and height are those that the `use` specifies.
  firstOfUse_ = true;
  useHasWidth_ = (lengthsSet_ & BitOf(kWidth)) != 0;
  useHasHeight_ = (lengthsSet_ & BitOf(kHeight)) != 0;
  useWidth_ = lengths_[kWidth];
  useHeight_ = lengths_[kHeight];
  return true;
}

void SvgRenderer::ReuseSome() noexcept {
  std::size_t left = kReusedPerStep;
  for (std::uint32_t tokens = 0; tokens < kTokensPerStep && reusing_ > 0 && left > 0; ++tokens) {
    const std::uint32_t index = reusing_ - 1;
    Reuse& reuse = reuses_[index];
    if (reuse.over || reuse.at >= keptBytes_ || reuse.reader.Status() != SvgTagStatus::kOk) {
      EndReuse();
      continue;
    }
    SvgTagToken token;
    const std::span<const std::uint8_t> rest =
        block_.subspan(reuse.at, std::min<std::size_t>(keptBytes_ - reuse.at, left));
    std::size_t used = reuse.reader.Next(core::TextOf(rest), token);
    const bool enough = Handle(reuse.reader, token, used);
    left -= used;
    reuse.at += static_cast<std::uint32_t>(used);
    report_.reused += static_cast<std::uint32_t>(used);
    // The reuse ends when its first element ends: at once, if that was written
    // `<a/>`, and otherwise once as many elements have closed as opened.
    if (token.kind == Kind::kOpened && !token.empty) {
      ++reuse.open;
    } else if ((token.kind == Kind::kOpened && reuse.open == 0) || (token.kind == Kind::kClose && reuse.open <= 1)) {
      reuse.over = true;
    } else if (token.kind == Kind::kClose) {
      --reuse.open;
    }
    // If it has begun a reuse of its own, it waits for that one to end.
    if (reuse.over && reusing_ == index + 1) {
      EndReuse();
    }
    if (enough || draining_ || strokeNext_) {
      break;
    }
  }
}

void SvgRenderer::EndReuse() noexcept {
  --reusing_;
  const Reuse& reuse = reuses_[reusing_];
  depth_ = reuse.levels;
  skipping_ = reuse.skipping;
  firstOfUse_ = false;
}

SvgStatus SvgRenderer::Finish() noexcept {
  // The renderer does not draw a shape that the file ended in the middle of.
  if (canvas_ != nullptr) {
    canvas_->Fill(FillRule::kNonZero, 0, 0);
  }
  draining_ = false;
  streaming_ = false;
  stroking_ = false;
  strokeNext_ = false;
  reusing_ = 0;
  keeping_ = false;
  if (inSheet_) {
    // The file ended inside a sheet: the renderer loses the sheet's last rule,
    // if the file ended inside one.
    sheet_.Finish();
    Note(SvgLeftOut::kStyleSheet);
    inSheet_ = false;
  }
  building_ = false;
  if (tags_.UnknownEntities() > 0) {
    Note(SvgLeftOut::kUnknownEntity);
  }
  if (status_ == SvgStatus::kOk) {
    const SvgTagStatus tags = tags_.Finish();
    if (!rootSeen_) {
      status_ = SvgStatus::kNotSvg;
    } else if (tags == SvgTagStatus::kTruncated) {
      status_ = SvgStatus::kTruncated;
    } else if (tags != SvgTagStatus::kOk) {
      status_ = SvgStatus::kMalformed;
    }
  }
  return status_;
}

// ---- Handling the tags ----

void SvgRenderer::Open(std::string_view name) noexcept {
  ++report_.elements;
  element_ = Element::kIgnored;
  attribute_ = Attribute::kIgnored;
  fit_ = SvgFit();
  own_ = Matrix();
  hasBox_ = false;
  box_ = SvgBox();
  hasTransform_ = false;
  unreadable_ = false;
  lateTransform_ = false;
  isInnerSvg_ = false;
  isDefs_ = false;
  isSymbol_ = false;
  hasId_ = false;
  idPlain_ = true;
  idAt_ = 0;
  idLength_ = 0;
  hasWanted_ = false;
  fromStyle_ = 0;
  importantStyle_ = 0;
  effects_ = 0;
  lengthsSet_ = 0;
  DropHeld();
  hasPathData_ = false;
  streaming_ = false;
  outlineBad_ = false;
  closesOutline_ = false;
  name = Plain(name);
  // What a style sheet can select it by: its name and its classes.
  elementNameSize_ = name.size() <= elementName_.size() ? static_cast<std::uint8_t>(name.size()) : 0;
  std::copy_n(name.begin(), elementNameSize_, elementName_.begin());
  classesSize_ = 0;
  fillNameSize_ = 0;
  // The renderer reads a style sheet, and the elements that make up a gradient,
  // wherever they are in the drawing, inside skipped content or not; but not
  // again when it reads kept definitions.
  openingSheet_ = false;
  paintElement_ = PaintElement::kNone;
  if (reusing_ == 0 && rootSeen_ && (depth_ > 0 || skipping_ > 0)) {
    if (name == "style" && !inSheet_) {
      openingSheet_ = true;
      if (shapeSeen_) {
        Note(SvgLeftOut::kStyleSheet);
      }
    } else if ((name == "linearGradient" || name == "radialGradient") && !building_) {
      paintElement_ = PaintElement::kGradient;
      building_ = true;
      gradient_ = Gradient();
      gradient_.radial = name == "radialGradient";
    } else if (name == "stop" && building_ && skipping_ == gradientSkipping_) {
      paintElement_ = PaintElement::kStop;
      stopOffset_ = 0;
      stopStyle_ = {.color = Parent().color, .colorAlpha = Parent().colorAlpha};
    }
  }
  // The renderer draws a `symbol` only where a `use` refers to it, and draws it
  // there as an `svg`: it may have a view box, and the renderer clips its
  // contents to its edges.
  if (firstOfUse_ && name == "symbol") {
    name = "svg";
    isSymbol_ = true;
  }
  if (skipping_ > 0) {
    // The renderer reports animation wherever it is: inside a shape, it is the
    // shape that would have moved. A `use` can draw a `symbol`, and any element
    // that the renderer draws where it stands.
    neverDrawn_ = name != "symbol";
    for (const ElementName& known : kElements) {
      if (name == known.name) {
        neverDrawn_ = neverDrawn_ && known.fate == Fate::kPassedOver;
        if (known.note == Noted(SvgLeftOut::kAnimation)) {
          report_.leftOut |= known.note;
        }
      }
    }
    return;
  }

  if (!rootSeen_) {
    rootSeen_ = true;
    if (size_.NotSvg()) {
      status_ = SvgStatus::kNotSvg;
      return;
    }
    element_ = Element::kSvg;
    pending_ = Parent();
    return;
  }
  if (depth_ == 0) {
    return;  // After the drawing's own element has ended: not part of it.
  }

  Fate fate = Fate::kPassedOver;
  // The renderer skips an element from another vocabulary, which has a prefix,
  // without reporting it. It reports an element with a plain name that SVG does
  // not define.
  std::uint32_t note = !name.contains(':') ? Noted(SvgLeftOut::kUnknownElement) : 0;
  for (const ElementName& known : kElements) {
    if (name == known.name) {
      fate = known.fate;
      note = known.note;
      break;
    }
  }
  report_.leftOut |= note;
  isDefs_ = name == "defs";
  switch (fate) {
    case Fate::kSvg:
      element_ = Element::kSvg;
      isInnerSvg_ = true;
      break;
    case Fate::kUse:
      element_ = Element::kUse;
      break;
    case Fate::kGroup:
      element_ = Element::kGroup;
      break;
    case Fate::kPath:
      element_ = Element::kPath;
      break;
    case Fate::kRect:
      element_ = Element::kRect;
      break;
    case Fate::kCircle:
      element_ = Element::kCircle;
      break;
    case Fate::kEllipse:
      element_ = Element::kEllipse;
      break;
    case Fate::kPolygon:
      element_ = Element::kPolygon;
      break;
    case Fate::kPolyline:
      element_ = Element::kPolyline;
      break;
    case Fate::kLine:
      element_ = Element::kLine;
      break;
    case Fate::kPassedOver:
      return;
  }
  pending_ = Parent();
  // These properties take the parent's value only on an explicit inherit.
  pending_.display = Display::kShown;
  pending_.ownOpacity = 255;
  pending_.overflows = !isInnerSvg_;
}

void SvgRenderer::BeginAttribute(std::string_view name) noexcept {
  EndAttribute();
  valueSize_ = 0;
  valueTooLong_ = false;
  if (paintElement_ != PaintElement::kNone) {
    // Only the attributes that define a gradient and its stops.
    struct PaintName {
      std::string_view name;
      PaintSlot slot;
      bool ofStop;
    };
    constexpr PaintName kPaintNames[] = {
        {.name = "id", .slot = PaintSlot::kName, .ofStop = false},
        {.name = "href", .slot = PaintSlot::kLink, .ofStop = false},
        {.name = "xlink:href", .slot = PaintSlot::kLink, .ofStop = false},
        {.name = "x1", .slot = PaintSlot::kX1, .ofStop = false},
        {.name = "y1", .slot = PaintSlot::kY1, .ofStop = false},
        {.name = "x2", .slot = PaintSlot::kX2, .ofStop = false},
        {.name = "y2", .slot = PaintSlot::kY2, .ofStop = false},
        {.name = "gradientUnits", .slot = PaintSlot::kUnits, .ofStop = false},
        {.name = "gradientTransform", .slot = PaintSlot::kTransform, .ofStop = false},
        {.name = "spreadMethod", .slot = PaintSlot::kSpread, .ofStop = false},
        {.name = "offset", .slot = PaintSlot::kOffset, .ofStop = true},
    };
    const bool ofStop = paintElement_ == PaintElement::kStop;
    for (const PaintName& known : kPaintNames) {
      if (name == known.name && known.ofStop == ofStop) {
        attribute_ = Attribute::kPaint;
        paintSlot_ = known.slot;
        return;
      }
    }
    if (ofStop && name == "style") {
      BeginStyle();
    } else if (ofStop && name == "class") {
      attribute_ = Attribute::kClass;
    } else if (ofStop) {
      property_ = PropertyOf(name);
      if (property_ == Property::kStopColor || property_ == Property::kStopOpacity || property_ == Property::kColor) {
        attribute_ = Attribute::kProperty;
      }
    }
    return;
  }
  // An element's `id` matters where the renderer is keeping the element for
  // a `use` to find.
  if (name == "id" && keeping_ && !hasId_) {
    hasId_ = true;
    attribute_ = Attribute::kId;
    return;
  }
  if (element_ == Element::kIgnored) {
    return;
  }
  if (name == "class") {
    attribute_ = Attribute::kClass;
    return;
  }
  if (element_ == Element::kUse && (name == "href" || name == "xlink:href")) {
    attribute_ = Attribute::kHref;
    return;
  }

  const bool outlined = element_ == Element::kPath || element_ == Element::kPolygon || element_ == Element::kPolyline;
  if (outlined && name == (element_ == Element::kPath ? "d" : "points")) {
    // A second one in the same tag, which XML does not allow, is ignored.
    if (!hasPathData_) {
      hasPathData_ = true;
      attribute_ = Attribute::kPathData;
    }
    return;
  }
  if (name == "style") {
    BeginStyle();
    return;
  }
  if (name == "transform") {
    // In the version of SVG that the books use, an `svg` has no transform of
    // its own.
    if (element_ != Element::kSvg) {
      attribute_ = Attribute::kTransform;
    }
    return;
  }
  if (element_ == Element::kSvg && !isInnerSvg_ && SvgSizeReader::Reads(name)) {
    return;  // The drawing's own size, which `size_` reads.
  }
  if (element_ == Element::kSvg && name == "viewBox") {
    attribute_ = Attribute::kViewBox;
    return;
  }
  if (element_ == Element::kSvg && name == "preserveAspectRatio") {
    attribute_ = Attribute::kFit;
    return;
  }

  // The lengths that set a shape's position and size.
  struct LengthName {
    std::string_view name;
    Slot slot;
    bool ofBoxes = false;   // `svg` and `rect` have it,
    bool ofRounds = false;  // or `circle` and `ellipse`,
    bool ofLines = false;   // or `line`.
  };
  constexpr LengthName kLengths[] = {
      {.name = "x", .slot = kX, .ofBoxes = true},
      {.name = "y", .slot = kY, .ofBoxes = true},
      {.name = "width", .slot = kWidth, .ofBoxes = true},
      {.name = "height", .slot = kHeight, .ofBoxes = true},
      {.name = "rx", .slot = kRadiusX, .ofBoxes = true, .ofRounds = true},
      {.name = "ry", .slot = kRadiusY, .ofBoxes = true, .ofRounds = true},
      {.name = "cx", .slot = kMiddleX, .ofRounds = true},
      {.name = "cy", .slot = kMiddleY, .ofRounds = true},
      {.name = "r", .slot = kRadius, .ofRounds = true},
      {.name = "x1", .slot = kX, .ofLines = true},
      {.name = "y1", .slot = kY, .ofLines = true},
      {.name = "x2", .slot = kWidth, .ofLines = true},
      {.name = "y2", .slot = kHeight, .ofLines = true},
  };
  const bool box = element_ == Element::kSvg || element_ == Element::kRect;
  const bool round = element_ == Element::kCircle || element_ == Element::kEllipse;
  const bool line = element_ == Element::kLine;
  // A `use` has a position, and a size that only an `svg` it draws uses.
  const bool placed = element_ == Element::kUse && (name == "x" || name == "y" || name == "width" || name == "height");
  for (const LengthName& length : kLengths) {
    if (name == length.name &&
        ((box && length.ofBoxes) || (round && length.ofRounds) || (line && length.ofLines) || placed)) {
      attribute_ = Attribute::kLength;
      slot_ = length.slot;
      return;
    }
  }

  property_ = PropertyOf(name);
  if (property_ != Property::kNone) {
    attribute_ = Attribute::kProperty;
  }
}

SvgRenderer::Property SvgRenderer::PropertyOf(std::string_view name) noexcept {
  struct PropertyName {
    std::string_view name;
    Property property;
  };
  constexpr PropertyName kPropertyNames[] = {
      {.name = "fill", .property = Property::kFill},
      {.name = "fill-rule", .property = Property::kFillRule},
      {.name = "fill-opacity", .property = Property::kFillOpacity},
      {.name = "opacity", .property = Property::kOpacity},
      {.name = "color", .property = Property::kColor},
      {.name = "display", .property = Property::kDisplay},
      {.name = "visibility", .property = Property::kVisibility},
      {.name = "stroke", .property = Property::kStroke},
      {.name = "stroke-width", .property = Property::kStrokeWidth},
      {.name = "stroke-opacity", .property = Property::kStrokeOpacity},
      {.name = "stroke-linejoin", .property = Property::kStrokeJoin},
      {.name = "stroke-linecap", .property = Property::kStrokeCap},
      {.name = "stroke-miterlimit", .property = Property::kMiterLimit},
      {.name = "stroke-dasharray", .property = Property::kDashArray},
      {.name = "stroke-dashoffset", .property = Property::kDashOffset},
      {.name = "clip-path", .property = Property::kClipPath},
      {.name = "mask", .property = Property::kMask},
      {.name = "filter", .property = Property::kFilter},
      {.name = "marker", .property = Property::kMarker},
      {.name = "marker-start", .property = Property::kMarkerStart},
      {.name = "marker-mid", .property = Property::kMarkerMid},
      {.name = "marker-end", .property = Property::kMarkerEnd},
      {.name = "overflow", .property = Property::kOverflow},
      {.name = "stop-color", .property = Property::kStopColor},
      {.name = "stop-opacity", .property = Property::kStopOpacity},
      {.name = "transform", .property = Property::kTransform},
      {.name = "vector-effect", .property = Property::kVectorEffect},
      {.name = "paint-order", .property = Property::kPaintOrder},
  };
  for (const PropertyName& known : kPropertyNames) {
    if (name == known.name) {
      return known.property;
    }
  }
  return Property::kNone;
}

// SVG 2, "Geometry Properties": which elements each applies to. An `svg` inside
// another, and a `use`, have a `width` and a `height` only as attributes, and
// the position of the drawing's own `svg` means nothing.
std::string_view SvgRenderer::GeometryProperties() const noexcept {
  switch (element_) {
    case Element::kSvg:
      return isInnerSvg_ ? "x y" : "width height";
    case Element::kUse:
      return "x y";
    case Element::kRect:
      return "x y width height rx ry";
    case Element::kCircle:
      return "cx cy r";
    case Element::kEllipse:
      return "cx cy rx ry";
    case Element::kIgnored:
    case Element::kGroup:
    case Element::kPath:
    case Element::kPolygon:
    case Element::kPolyline:
    case Element::kLine:
      break;
  }
  return {};
}

std::size_t SvgRenderer::TakeValue(std::string_view piece, bool ofInput) noexcept {
  switch (attribute_) {
    case Attribute::kIgnored:
      break;
    case Attribute::kPathData:
      return TakePathData(piece, ofInput);
    case Attribute::kStyle:
      TakeStyle(piece);
      break;
    case Attribute::kId:  // Handled before the renderer calls this.
      break;
    case Attribute::kClass:
      // As many classes as there is room for. The renderer ignores the rest,
      // and the one that there is room for only part of, whose first letters
      // could be another's name.
      for (const char c : piece) {
        if (valueTooLong_) {
          break;
        }
        if (classesSize_ < kLongestClasses || (classesSize_ == kLongestClasses && IsSvgSpace(c))) {
          classes_[classesSize_] = c;
          ++classesSize_;
        } else if (!IsSvgSpace(c)) {
          valueTooLong_ = true;
          while (classesSize_ > 0 && !IsSvgSpace(classes_[classesSize_ - 1])) {
            --classesSize_;
          }
          // Without a rule there was nothing for them to select.
          if (rules_ > 0) {
            Note(SvgLeftOut::kBadValue);
          }
        }
      }
      break;
    case Attribute::kPaint:
    case Attribute::kHref:
    case Attribute::kTransform:
    case Attribute::kViewBox:
    case Attribute::kFit:
    case Attribute::kLength:
    case Attribute::kProperty:
      // Short enough to hold whole, or not a valid value at all.
      if (piece.size() > value_.size() - valueSize_) {
        valueTooLong_ = true;
      } else {
        std::ranges::copy(piece, value_.begin() + valueSize_);
        valueSize_ = static_cast<std::uint16_t>(valueSize_ + piece.size());
      }
      break;
  }
  return piece.size();
}

void SvgRenderer::EndAttribute() noexcept {
  const Attribute attribute = attribute_;
  attribute_ = Attribute::kIgnored;
  if (attribute == Attribute::kIgnored || attribute == Attribute::kPathData || attribute == Attribute::kId ||
      attribute == Attribute::kClass) {
    return;
  }
  if (attribute == Attribute::kStyle) {
    SvgDeclaration declaration;
    if (style_.Finish(value_, declaration)) {
      SetDeclaration(declaration);
    }
    return;
  }
  if (attribute == Attribute::kHref) {
    // The name of an element in this file: "#" and its `id`. Anything else, or
    // a name too long to hold, refers to nothing that the renderer can find.
    const std::string_view name = core::TrimAsciiSpace({value_.data(), valueSize_});
    hasWanted_ = !valueTooLong_ && name.size() > 1 && name.size() - 1 <= wanted_.size() && name.front() == '#';
    if (hasWanted_) {
      wantedSize_ = static_cast<std::uint32_t>(name.size() - 1);
      std::copy(name.begin() + 1, name.end(), wanted_.begin());
    }
    return;
  }
  if (valueTooLong_) {
    Note(SvgLeftOut::kBadValue);
    // A transform too long to hold may be valid, so the renderer cannot tell
    // where the element belongs.
    if (attribute == Attribute::kTransform) {
      unreadable_ = true;
    }
    return;
  }

  const std::string_view value(value_.data(), valueSize_);
  bool clamped = false;
  switch (attribute) {
    case Attribute::kTransform:
      // SVG 2, section 4.2: an attribute that cannot be parsed has its initial
      // value. For a transform that is "none", which moves nothing.
      if (ParseSvgTransform(value, own_, clamped)) {
        hasTransform_ = true;
        // If its outline is already being drawn, it is too late.
        lateTransform_ = streaming_ && own_ != Matrix();
        // One that `style` set overrides it.
        if ((fromStyle_ & PropertyBit(Property::kTransform)) != 0 && own_ != Matrix()) {
          effects_ |= PropertyBit(Property::kTransform);
        }
      } else {
        Note(SvgLeftOut::kBadValue);
      }
      break;
    case Attribute::kViewBox:
      if (ParseSvgViewBox(value, box_, clamped)) {
        hasBox_ = true;
      } else {
        Note(SvgLeftOut::kBadValue);
      }
      break;
    case Attribute::kFit:
      if (!ParseSvgFit(value, fit_)) {
        Note(SvgLeftOut::kBadValue);
      }
      break;
    case Attribute::kLength:
      SetLength(value);
      break;
    case Attribute::kProperty:
      SetProperty(property_, value, false, false);
      break;
    case Attribute::kPaint:
      SetPaint(value);
      break;
    case Attribute::kIgnored:
    case Attribute::kPathData:
    case Attribute::kStyle:
    case Attribute::kId:
    case Attribute::kHref:
    case Attribute::kClass:
      break;
  }
  if (clamped) {
    Note(SvgLeftOut::kHeldNumber);
  }
}

void SvgRenderer::SetLength(std::string_view value) noexcept {
  SvgLength length;
  bool clamped = false;
  if (!ParseSvgLength(value, length, clamped)) {
    Note(SvgLeftOut::kBadValue);
    return;
  }
  if (element_ == Element::kSvg && !isInnerSvg_) {
    return;  // The position of the drawing's own `svg`, which moves nothing.
  }

  // The reference for a percentage: the width, the height, or, for a radius
  // that is neither, the diagonal divided by the square root of two.
  const Level& parent = Parent();
  Fixed whole = 0;
  switch (slot_) {
    case kX:
    case kWidth:
    case kRadiusX:
    case kMiddleX:
      whole = parent.viewWidth;
      break;
    case kY:
    case kHeight:
    case kRadiusY:
    case kMiddleY:
      whole = parent.viewHeight;
      break;
    case kRadius: {
      const auto across = static_cast<std::uint64_t>(std::max<Fixed>(parent.viewWidth, 0));
      const auto down = static_cast<std::uint64_t>(std::max<Fixed>(parent.viewHeight, 0));
      whole = static_cast<Fixed>(SquareRoot(((across * across) + (down * down)) / 2));
      break;
    }
    case kSlots:
      break;
  }
  lengths_[slot_] = LengthIn(length, whole, clamped);
  lengthsSet_ |= BitOf(slot_);
  if (clamped) {
    Note(SvgLeftOut::kHeldNumber);
  }
}

bool SvgRenderer::IsCssWide(std::string_view value) noexcept {
  return IsWordOf("inherit initial unset revert revert-layer", value);
}

// "initial" is the property's initial value. "unset" is the parent's value for
// a property that SVG inherits, and the initial value for any other. "revert" is
// the value where the file styles nothing. That is the same as "unset", except
// for the `overflow` of a nested `svg`, which browsers clip unless the file
// specifies otherwise.
std::string_view SvgRenderer::Resolved(Property property, std::string_view value, bool innerSvg) noexcept {
  const bool initial = core::SameButForCase(value, "initial");
  const bool revert = core::SameButForCase(value, "revert");
  if (!initial && !revert && !core::SameButForCase(value, "unset")) {
    return value;
  }
  constexpr std::uint32_t kNotInherited = PropertyBit(Property::kOpacity) | PropertyBit(Property::kDisplay) |
                                          PropertyBit(Property::kClipPath) | PropertyBit(Property::kMask) |
                                          PropertyBit(Property::kFilter) | PropertyBit(Property::kOverflow) |
                                          PropertyBit(Property::kStopColor) | PropertyBit(Property::kStopOpacity) |
                                          PropertyBit(Property::kTransform) | PropertyBit(Property::kVectorEffect);
  if (!initial && (kNotInherited & PropertyBit(property)) == 0) {
    return "inherit";
  }
  switch (property) {
    case Property::kFill:
    case Property::kColor:
    case Property::kStopColor:
      return "black";
    case Property::kFillRule:
      return "nonzero";
    case Property::kFillOpacity:
    case Property::kOpacity:
    case Property::kStrokeOpacity:
    case Property::kStopOpacity:
    case Property::kStrokeWidth:
      return "1";
    case Property::kDisplay:
      return "inline";
    case Property::kVisibility:
      return "visible";
    case Property::kStrokeJoin:
      return "miter";
    case Property::kStrokeCap:
      return "butt";
    case Property::kMiterLimit:
      return "4";
    case Property::kDashOffset:
      return "0";
    case Property::kOverflow:
      return revert && innerSvg ? "hidden" : "visible";
    case Property::kPaintOrder:
      return "normal";
    case Property::kNone:
    case Property::kStroke:
    case Property::kDashArray:
    case Property::kClipPath:
    case Property::kMask:
    case Property::kFilter:
    case Property::kMarker:
    case Property::kMarkerStart:
    case Property::kMarkerMid:
    case Property::kMarkerEnd:
    case Property::kTransform:
    case Property::kVectorEffect:
      break;
  }
  return "none";
}

void SvgRenderer::SetProperty(Property property, std::string_view value, bool fromStyle, bool important) noexcept {
  std::uint32_t bit =
      property == Property::kMarker
          ? PropertyBit(Property::kMarkerStart) | PropertyBit(Property::kMarkerMid) | PropertyBit(Property::kMarkerEnd)
          : PropertyBit(property);
  // A property set in `style` overrides the same property set as an attribute
  // or by a rule, whichever comes first in the tag. One that is important
  // overrides any that is not, and in `style` any at all.
  if (fromStyle != important) {
    bit &= ~importantStyle_;
  } else if (!fromStyle) {
    bit &= ~fromStyle_;
  }
  if (bit == 0) {
    return;
  }
  value = core::TrimAsciiSpace(value);
  // Restore just this property from before the style attribute. A rule or
  // attribute still to come can then set it as usual.
  const bool restore = core::SameButForCase(value, "revert-layer");
  if (restore) {
    if (!fromStyle || (fromStyle_ & bit) == 0) {
      return;
    }
    fromStyle_ &= ~bit;
    importantStyle_ &= ~bit;
    fromStyle = false;
    // The same code that copies a property from its parent can copy it
    // from the values saved at the start of the attribute.
    value = "inherit";
  } else {
    value = Resolved(property, value, isInnerSvg_);
  }
  // A value that is not valid leaves the property as it was: the renderer
  // ignores the declaration, as CSS does, so one written in `style` does not
  // hide the attribute or the rule that sets the same property.
  if (!(paintElement_ == PaintElement::kStop ? SetStopProperty(property, value, restore)
                                             : SetElementProperty(property, value, bit, restore))) {
    Note(SvgLeftOut::kBadValue);
  } else if (fromStyle) {
    fromStyle_ |= bit;
    if (important) {
      importantStyle_ |= bit;
    }
  }
}

bool SvgRenderer::IsValid(Property property, std::string_view value) noexcept {
  if (IsCssWide(value)) {
    return true;
  }
  const std::uint32_t leftOut = report_.leftOut;
  const bool valid = property == Property::kStopColor || property == Property::kStopOpacity
                         ? SetStopProperty(property, value, false)
                         : SetElementProperty(property, value, 0, false);
  report_.leftOut = leftOut;
  return valid;
}

bool SvgRenderer::SetStopProperty(Property property, std::string_view value, bool restore) noexcept {
  // A gradient's stop specifies only its color and its opacity, and the
  // `color` that "currentColor" refers to. AddStop() chooses between the two
  // colors, so the stop's attributes may come in any order. An explicit
  // inherit must undo any value already set by an attribute. The renderer
  // reads only color from the enclosing group.
  const Level& parent = Parent();
  const bool inherit = core::SameButForCase(value, "inherit");
  bool read = true;
  if (property == Property::kStopColor) {
    if (restore) {
      stopStyle_.isCurrent = beforeStyle_.stop.isCurrent;
      stopStyle_.gray = beforeStyle_.stop.gray;
      stopStyle_.alpha = beforeStyle_.stop.alpha;
    } else if (inherit) {
      stopStyle_.isCurrent = false;
      stopStyle_.gray = 0;
      stopStyle_.alpha = 255;
    } else if (core::SameButForCase(value, "currentcolor")) {
      stopStyle_.isCurrent = true;
    } else if (ParseSvgColour(value, stopStyle_.gray, stopStyle_.alpha)) {
      stopStyle_.isCurrent = false;
    } else {
      read = false;
    }
  } else if (property == Property::kStopOpacity) {
    if (inherit) {
      stopStyle_.opacity = restore ? beforeStyle_.stop.opacity : 255;
    } else {
      read = ParseSvgOpacity(value, stopStyle_.opacity);
    }
  } else if (property == Property::kColor) {
    if (inherit || core::SameButForCase(value, "currentcolor")) {
      stopStyle_.color = restore ? beforeStyle_.stop.color : parent.color;
      stopStyle_.colorAlpha = restore ? beforeStyle_.stop.colorAlpha : parent.colorAlpha;
    } else {
      read = ParseSvgColour(value, stopStyle_.color, stopStyle_.colorAlpha);
    }
  }
  return read;
}

bool SvgRenderer::SetElementProperty(Property property, std::string_view value, std::uint32_t bit,
                                     bool restore) noexcept {
  const Level& parent = restore ? beforeStyle_.level : Parent();
  const bool inherit = core::SameButForCase(value, "inherit");
  const bool none = core::SameButForCase(value, "none");
  bool ignored = false;  // The value is not valid.
  switch (property) {
    case Property::kNone:
    case Property::kStopColor:
    case Property::kStopOpacity:
      break;
    case Property::kFill: {
      SvgPaint paint;
      if (!ParseSvgPaint(value, paint)) {
        ignored = true;
      } else if (paint.kind == SvgPaint::Kind::kInherit) {
        pending_.fill = parent.fill;
        pending_.gradient = parent.gradient;
        fillNameSize_ = restore ? beforeStyle_.fillNameSize : 0;
        std::copy_n(beforeStyle_.fillName.begin(), fillNameSize_, fillName_.begin());
      } else {
        pending_.fill = paint;
        pending_.gradient = 0;
        fillNameSize_ = 0;
        if (paint.server) {
          TakeFillName(value);
        }
      }
      break;
    }
    case Property::kFillRule:
      if (inherit) {
        pending_.evenOdd = parent.evenOdd;
      } else if (core::SameButForCase(value, "evenodd")) {
        pending_.evenOdd = true;
      } else if (core::SameButForCase(value, "nonzero")) {
        pending_.evenOdd = false;
      } else {
        ignored = true;
      }
      break;
    case Property::kFillOpacity:
      if (inherit) {
        pending_.fillOpacity = parent.fillOpacity;
      } else {
        ignored = !ParseSvgOpacity(value, pending_.fillOpacity);
      }
      break;
    case Property::kOpacity:
      if (inherit) {
        pending_.ownOpacity = parent.ownOpacity;
      } else {
        ignored = !ParseSvgOpacity(value, pending_.ownOpacity);
      }
      break;
    case Property::kColor:
      if (inherit || core::SameButForCase(value, "currentcolor")) {
        pending_.color = parent.color;
        pending_.colorAlpha = parent.colorAlpha;
      } else {
        ignored = !ParseSvgColour(value, pending_.color, pending_.colorAlpha);
      }
      break;
    case Property::kDisplay:
      if (inherit) {
        pending_.display = parent.display;
      } else if (none) {
        pending_.display = Display::kNone;
      } else if (core::SameButForCase(value, "contents")) {
        pending_.display = Display::kContents;
      } else if (ShowsElement(value)) {
        pending_.display = Display::kShown;
      } else {
        ignored = true;
      }
      // CSS Display, Appendix B. A shape has no children to show in its
      // place, and the outer svg itself establishes the rendering context.
      if (pending_.display == Display::kContents && element_ != Element::kGroup && element_ != Element::kUse &&
          !isInnerSvg_) {
        pending_.display = Display::kNone;
      }
      break;
    case Property::kVisibility:
      if (inherit) {
        pending_.hidden = parent.hidden;
      } else if (core::SameButForCase(value, "visible")) {
        pending_.hidden = false;
      } else if (core::SameButForCase(value, "hidden") || core::SameButForCase(value, "collapse")) {
        pending_.hidden = true;
      } else {
        ignored = true;
      }
      break;
    case Property::kStroke: {
      SvgPaint paint;
      if (!ParseSvgPaint(value, paint)) {
        ignored = true;
      } else if (paint.kind == SvgPaint::Kind::kInherit) {
        pending_.stroke = parent.stroke;
      } else {
        pending_.stroke = paint;
      }
      break;
    }
    case Property::kStrokeWidth:
    case Property::kStrokeOpacity:
    case Property::kStrokeJoin:
    case Property::kStrokeCap:
    case Property::kMiterLimit:
    case Property::kDashArray:
    case Property::kDashOffset:
      ignored = !SetStrokeProperty(property, value, inherit, parent);
      break;
    case Property::kClipPath:
    case Property::kMask:
    case Property::kFilter:
    case Property::kMarker:
    case Property::kMarkerStart:
    case Property::kMarkerMid:
    case Property::kMarkerEnd:
    case Property::kTransform:
    case Property::kVectorEffect:
    case Property::kPaintOrder: {
      // If inherited, the renderer already reported it on the parent.
      bool changes = !none && !inherit;
      if (property == Property::kTransform) {
        // Even "none" changes the drawing if it overrides an attribute.
        changes = !none || own_ != Matrix();
      } else if (property == Property::kPaintOrder) {
        changes = StrokesFirst(value);
      }
      effects_ &= ~bit;
      if (restore) {
        effects_ |= beforeStyle_.effects & bit;
      } else if (changes) {
        effects_ |= bit;
      }
      break;
    }
    case Property::kOverflow:
      if (inherit) {
        pending_.overflows = parent.overflows;
      } else {
        ignored = !ReadOverflow(value, pending_.overflows);
      }
      break;
  }
  return !ignored;
}

bool SvgRenderer::SetStrokeProperty(Property property, std::string_view value, bool inherit,
                                    const Level& parent) noexcept {
  StrokeStyle& style = pending_.strokeStyle;
  // A percentage of a width or of a length along the stroke refers to the
  // diagonal divided by the square root of two, as a radius's does.
  const auto across = static_cast<std::uint64_t>(std::max<Fixed>(parent.viewWidth, 0));
  const auto down = static_cast<std::uint64_t>(std::max<Fixed>(parent.viewHeight, 0));
  const auto whole = static_cast<Fixed>(SquareRoot(((across * across) + (down * down)) / 2));
  bool clamped = false;
  // A value that is not valid, and leaves the style as it was. A list of
  // dashes that is not valid does not: it makes the stroke solid (`bad`).
  bool ignored = false;
  bool bad = false;
  switch (property) {
    case Property::kStrokeWidth: {
      SvgLength width;
      if (inherit) {
        style.width = parent.strokeStyle.width;
      } else if (ParseSvgLength(value, width, clamped) && width.value >= 0) {
        style.width = LengthIn(width, whole, clamped);
      } else {
        ignored = true;
      }
      break;
    }
    case Property::kStrokeOpacity:
      if (inherit) {
        pending_.strokeOpacity = parent.strokeOpacity;
      } else {
        ignored = !ParseSvgOpacity(value, pending_.strokeOpacity);
      }
      break;
    case Property::kStrokeJoin:
      // SVG 2's "miter-clip" and "arcs" are drawn as a miter.
      if (inherit) {
        style.join = parent.strokeStyle.join;
      } else if (core::SameButForCase(value, "miter") || core::SameButForCase(value, "miter-clip") ||
                 core::SameButForCase(value, "arcs")) {
        style.join = StrokeJoin::kMiter;
      } else if (core::SameButForCase(value, "round")) {
        style.join = StrokeJoin::kRound;
      } else if (core::SameButForCase(value, "bevel")) {
        style.join = StrokeJoin::kBevel;
      } else {
        ignored = true;
      }
      break;
    case Property::kStrokeCap:
      if (inherit) {
        style.cap = parent.strokeStyle.cap;
      } else if (core::SameButForCase(value, "butt")) {
        style.cap = StrokeCap::kButt;
      } else if (core::SameButForCase(value, "round")) {
        style.cap = StrokeCap::kRound;
      } else if (core::SameButForCase(value, "square")) {
        style.cap = StrokeCap::kSquare;
      } else {
        ignored = true;
      }
      break;
    case Property::kMiterLimit: {
      const std::string_view text = core::TrimAsciiSpace(value);
      std::size_t at = 0;
      Number limit = 0;
      if (inherit) {
        style.miterLimit = parent.strokeStyle.miterLimit;
      } else if (ScanNumber(text, at, limit, clamped) && at == text.size() && limit >= kNumberOne) {
        style.miterLimit = FixedOf(limit, clamped);
      } else {
        ignored = true;
      }
      break;
    }
    case Property::kDashArray: {
      std::array<SvgLength, StrokeStyle::kMostDashes> lengths{};
      std::size_t count = 0;
      if (inherit) {
        style.dashes = parent.strokeStyle.dashes;
        style.dashCount = parent.strokeStyle.dashCount;
      } else if (core::SameButForCase(value, "none")) {
        style.dashCount = 0;
      } else if (ParseSvgLengths(value, lengths, count, clamped)) {
        // A length below zero makes the stroke solid, as does a list of more
        // lengths than the style keeps, which the renderer reports as a value
        // that could not be parsed.
        style.dashCount = static_cast<std::uint8_t>(count);
        for (std::size_t i = 0; i < count; ++i) {
          style.dashes[i] = LengthIn(lengths[i], whole, clamped);
          bad = bad || lengths[i].value < 0;
        }
      } else {
        style.dashCount = 0;
        bad = true;
      }
      break;
    }
    case Property::kDashOffset: {
      SvgLength offset;
      if (inherit) {
        style.dashOffset = parent.strokeStyle.dashOffset;
      } else if (ParseSvgLength(value, offset, clamped)) {
        style.dashOffset = LengthIn(offset, whole, clamped);
      } else {
        ignored = true;
      }
      break;
    }
    default:
      break;
  }
  if (bad) {
    Note(SvgLeftOut::kBadValue);
  }
  if (clamped) {
    Note(SvgLeftOut::kHeldNumber);
  }
  return !ignored;
}

void SvgRenderer::BeginStyle() noexcept {
  if (paintElement_ == PaintElement::kStop) {
    beforeStyle_.stop = stopStyle_;
  } else {
    beforeStyle_.level = pending_;
    beforeStyle_.fillNameSize = fillNameSize_;
    std::copy_n(fillName_.begin(), fillNameSize_, beforeStyle_.fillName.begin());
    beforeStyle_.effects = effects_;
  }
  attribute_ = Attribute::kStyle;
  style_ = SvgDeclarationReader();
}

void SvgRenderer::TakeStyle(std::string_view piece) noexcept {
  SvgDeclaration declaration;
  for (const char c : piece) {
    if (style_.Take(c, value_, declaration)) {
      SetDeclaration(declaration);
    }
  }
}

void SvgRenderer::SetDeclaration(const SvgDeclaration& declaration) noexcept {
  const Property property = PropertyOf(declaration.name);
  if (property == Property::kNone) {
    if (IsWordOf(GeometryProperties(), declaration.name)) {
      Note(SvgLeftOut::kProperty);
    }
  } else if (declaration.tooLong) {
    Note(SvgLeftOut::kBadValue);
  } else {
    std::string_view value = declaration.value;
    const bool important = TakeImportant(value);
    SetProperty(property, value, true, important);
  }
}

void SvgRenderer::TakeFillName(std::string_view value) noexcept {
  // "url(#name)", with or without quotes around what is in the parentheses.
  constexpr std::string_view kUrl = "url(";
  const std::size_t close = value.find(')');
  // The first letters must be "url(", so the closing parenthesis cannot come
  // before the opening one.
  if (value.size() < kUrl.size() || close == std::string_view::npos ||
      !core::SameButForCase(std::string_view(value.begin(), value.begin() + static_cast<std::ptrdiff_t>(kUrl.size())),
                            kUrl)) {
    return;
  }
  std::string_view inside = core::TrimAsciiSpace(std::string_view(
      value.begin() + static_cast<std::ptrdiff_t>(kUrl.size()), value.begin() + static_cast<std::ptrdiff_t>(close)));
  if (inside.size() >= 2 && (inside.front() == '\'' || inside.front() == '"') && inside.back() == inside.front()) {
    inside = core::TrimAsciiSpace(std::string_view(inside.begin() + 1, inside.end() - 1));
  }
  if (inside.size() > 1 && inside.front() == '#' && inside.size() - 1 <= fillName_.size()) {
    std::copy(inside.begin() + 1, inside.end(), fillName_.begin());
    fillNameSize_ = static_cast<std::uint8_t>(inside.size() - 1);
  }
}

bool SvgRenderer::Opened(bool empty) noexcept {
  EndAttribute();
  // Styling it from the style sheet and finding the gradient it is filled with
  // each search the kept records: that is enough work for one call.
  bool looked = false;
  if (skipping_ == 0 && element_ != Element::kIgnored) {
    if (rules_ > 0) {
      Style();
      ++report_.looked;
      looked = true;
    }
    if (fillNameSize_ > 0) {
      pending_.gradient = FindGradient({fillName_.data(), fillNameSize_}, false);
      ++report_.looked;
      looked = true;
    }
    if ((effects_ & PropertyBit(Property::kClipPath)) != 0) {
      Note(SvgLeftOut::kClip);
    }
    if ((effects_ & PropertyBit(Property::kMask)) != 0) {
      Note(SvgLeftOut::kMask);
    }
    if ((effects_ & PropertyBit(Property::kFilter)) != 0) {
      Note(SvgLeftOut::kFilter);
    }
    if ((effects_ & (PropertyBit(Property::kMarkerStart) | PropertyBit(Property::kMarkerMid) |
                     PropertyBit(Property::kMarkerEnd))) != 0) {
      Note(SvgLeftOut::kMarker);
    }
    if ((effects_ & (PropertyBit(Property::kTransform) | PropertyBit(Property::kVectorEffect) |
                     PropertyBit(Property::kPaintOrder))) != 0) {
      Note(SvgLeftOut::kProperty);
    }
    if (element_ != Element::kSvg && element_ != Element::kGroup && element_ != Element::kUse) {
      shapeSeen_ = true;
    }
  }
  const PaintElement paint = paintElement_;
  if (paint == PaintElement::kStop) {
    // A stop is never an element that the renderer draws, so the search above
    // was not for it: the sheet's rules for its name and its classes are the
    // one search of this call.
    if (rules_ > 0) {
      Style();
      ++report_.looked;
      looked = true;
    }
    AddStop();
  }
  const bool drew = OpenedElement(empty);
  if (paint == PaintElement::kGradient) {
    if (empty) {
      looked = EndGradient() || looked;
    } else {
      gradientSkipping_ = skipping_;
    }
  }
  if (openingSheet_ && !empty) {
    inSheet_ = true;
    sheetSkipping_ = skipping_;
    sheet_ = SvgSheetReader();
  }
  return drew || looked;
}

bool SvgRenderer::OpenedElement(bool empty) noexcept {
  if (firstOfUse_) {
    firstOfUse_ = false;
    // SVG 2, section 5.4. A symbol instance always has display:inline,
    // even when the author's style sets display with !important.
    if (isSymbol_) {
      pending_.display = Display::kShown;
    }
    if (element_ == Element::kSvg) {
      if (useHasWidth_) {
        lengths_[kWidth] = useWidth_;
        lengthsSet_ |= BitOf(kWidth);
      }
      if (useHasHeight_) {
        lengths_[kHeight] = useHeight_;
        lengthsSet_ |= BitOf(kHeight);
      }
    }
  }
  if (skipping_ > 0) {
    if (keeping_ && hasId_ && idPlain_ && idLength_ > 0) {
      // An element in `defs` with a name: a `use` can find it by that name once
      // the renderer has kept all of it, which for an element written `<a/>` is
      // now.
      if (empty) {
        Define(tagAt_, idAt_);
      } else if (openIdCount_ < openIds_.size()) {
        openIds_[openIdCount_] = {.at = tagAt_, .idAt = idAt_, .skipping = skipping_ + 1};
        ++openIdCount_;
      } else {
        Note(SvgLeftOut::kNoRoom);
      }
    }
    if (!empty) {
      ++skipping_;
    }
    return false;
  }
  if (element_ == Element::kIgnored) {
    if (!empty) {
      skipping_ = 1;
      // The renderer keeps what `defs` holds, unless it is reading it from what
      // it kept already.
      if (isDefs_ && reusing_ == 0) {
        BeginKeeping(false);
      }
    }
    return false;
  }
  // With display:contents the children keep the inherited paint, but
  // there is no container to position, transform, clip or fade.
  if (pending_.display == Display::kContents) {
    hasTransform_ = false;
    lengthsSet_ = 0;
    unreadable_ = false;
  }
  if (element_ == Element::kUse) {
    return OpenUse(empty);
  }

  if (element_ != Element::kSvg && element_ != Element::kGroup) {
    const bool drew = DrawShape();
    // The renderer does not draw anything inside a shape, such as a title.
    if (!empty) {
      skipping_ = 1;
    }
    return drew;
  }

  bool shows = pending_.display != Display::kNone && !unreadable_;
  if (element_ == Element::kGroup || pending_.display == Display::kContents) {
    pending_.matrix = ElementMatrix();
  } else if (isInnerSvg_) {
    // The renderer does not lay out a hidden one, or report what it would clip.
    shows = shows && OpenInnerSvg();
  } else {
    shows = OpenRoot() && shows;
  }
  if (pending_.display != Display::kContents) {
    pending_.opacity = Both(Parent().opacity, pending_.ownOpacity);
  }
  if (empty) {
    return false;
  }
  if (!shows) {
    skipping_ = 1;
    // SVG 2, section 3.2.3: a `use` can refer to an element inside one that its
    // `display` hides, as it can to an element inside `defs`.
    if (pending_.display == Display::kNone && reusing_ == 0) {
      BeginKeeping(true);
    }
    return false;
  }
  if (pending_.display != Display::kContents && pending_.ownOpacity != 255) {
    Note(SvgLeftOut::kGroupOpacity);
  }
  if (depth_ == kDeepest) {
    Note(SvgLeftOut::kTooDeep);
    skipping_ = 1;
    return false;
  }
  ++depth_;
  levels_[depth_] = pending_;
  report_.deepest = std::max(report_.deepest, depth_);
  return false;
}

bool SvgRenderer::Close() noexcept {
  bool looked = false;
  if (inSheet_ && skipping_ == sheetSkipping_) {
    sheet_.Finish();
    if (sheet_.Dropped() != 0) {
      Note(SvgLeftOut::kStyleSheet);
    }
    inSheet_ = false;
    ruleSize_ = 0;
    settingsAt_ = 0;
    ruleTooLong_ = false;
    ruleMayStyleStop_ = false;
  }
  if (building_ && skipping_ == gradientSkipping_) {
    looked = EndGradient();
  }
  if (skipping_ > 0) {
    // An element in `defs` with a name has now ended, so a `use` can find it.
    if (keeping_ && openIdCount_ > 0 && openIds_[openIdCount_ - 1].skipping == skipping_) {
      --openIdCount_;
      Define(openIds_[openIdCount_].at, openIds_[openIdCount_].idAt);
    }
    --skipping_;
    if (skipping_ == 0) {
      keeping_ = false;
    }
  } else if (depth_ > 0) {
    --depth_;
  }
  return looked;
}

// ---- Placement ----

Matrix SvgRenderer::ElementMatrix() noexcept {
  if (!hasTransform_) {
    return Parent().matrix;
  }
  bool clamped = false;
  const Matrix matrix = Multiply(Parent().matrix, own_, clamped);
  if (clamped) {
    Note(SvgLeftOut::kHeldNumber);
  }
  return matrix;
}

bool SvgRenderer::OpenRoot() noexcept {
  const SvgSize& size = size_.Size();
  Fixed naturalWidth = 0;
  Fixed naturalHeight = 0;
  size.Natural(naturalWidth, naturalHeight);

  // With nowhere to draw there is nothing to fit the drawing to.
  const bool placed = width_ > 0 && height_ > 0;
  bool clamped = false;
  pending_.matrix = Matrix();
  if (size.hasBox) {
    // A view box with no width or no height means that nothing is drawn.
    if (size.box.width <= 0 || size.box.height <= 0) {
      return false;
    }
    if (placed) {
      pending_.matrix = FitBox(size.box, {.x = 0, .y = 0, .width = width_, .height = height_}, fit_, clamped);
    }
    pending_.viewWidth = size.box.width;
    pending_.viewHeight = size.box.height;
  } else {
    if (naturalWidth <= 0 || naturalHeight <= 0) {
      return false;
    }
    // With no view box, the drawing's own width and height are stretched
    // to the picture's.
    if (placed) {
      pending_.matrix.a = Clamp32((std::int64_t{width_} * kCoefficientOne) / naturalWidth, clamped);
      pending_.matrix.d = Clamp32((std::int64_t{height_} * kCoefficientOne) / naturalHeight, clamped);
    }
    pending_.viewWidth = naturalWidth;
    pending_.viewHeight = naturalHeight;
  }
  if (placed) {
    pending_.matrix = Multiply(place_, pending_.matrix, clamped);
    // Nothing is drawn outside the picture, whatever the drawing's `overflow`
    // specifies: there is nothing there to draw on. When the picture is placed
    // turned by other than a multiple of a quarter turn, it is not a rectangle
    // of pixels, and the renderer draws what lies outside it.
    const bool square = place_.b == 0 && place_.c == 0;
    const bool quarter = place_.a == 0 && place_.d == 0;
    if (square || quarter) {
      const Point one = Apply(place_, {.x = 0, .y = 0}, clamped);
      const Point other = Apply(place_, {.x = width_, .y = height_}, clamped);
      pending_.boxed = true;
      pending_.boxFrom = {.x = std::min(one.x, other.x), .y = std::min(one.y, other.y)};
      pending_.boxTo = {.x = std::max(one.x, other.x), .y = std::max(one.y, other.y)};
    }
  }
  if (clamped) {
    // The drawing needs a scale or a position beyond what a matrix holds.
    // With the largest that fits, it would be the wrong size or in the wrong
    // place, so the renderer draws none of it.
    Note(SvgLeftOut::kHeldNumber);
    return false;
  }
  return true;
}

void SvgRenderer::BoxIn(const SvgBox& space) noexcept {
  const Level& parent = Parent();
  // A box that has been rotated or skewed is not a rectangle of pixels, except
  // after a quarter turn. The renderer draws all the contents of a box that is
  // not, and reports that.
  const bool square = parent.matrix.b == 0 && parent.matrix.c == 0;
  const bool quarter = parent.matrix.a == 0 && parent.matrix.d == 0;
  if (!square && !quarter) {
    Note(SvgLeftOut::kViewportClip);
    return;
  }
  bool clamped = false;
  const Point one = Apply(parent.matrix, {.x = space.x, .y = space.y}, clamped);
  const Point other = Apply(
      parent.matrix, {.x = Sum(space.x, space.width, clamped), .y = Sum(space.y, space.height, clamped)}, clamped);
  Point from = {.x = std::min(one.x, other.x), .y = std::min(one.y, other.y)};
  Point to = {.x = std::max(one.x, other.x), .y = std::max(one.y, other.y)};
  // Clipped to whatever box it is in already.
  if (parent.boxed) {
    from = {.x = std::max(from.x, parent.boxFrom.x), .y = std::max(from.y, parent.boxFrom.y)};
    to = {.x = std::min(to.x, parent.boxTo.x), .y = std::min(to.y, parent.boxTo.y)};
  }
  pending_.boxed = true;
  pending_.boxFrom = from;
  pending_.boxTo = to;
  if (clamped) {
    Note(SvgLeftOut::kHeldNumber);
  }
}

bool SvgRenderer::OpenInnerSvg() noexcept {
  const Level& parent = Parent();
  const SvgBox space = {.x = LengthAt(kX, 0),
                        .y = LengthAt(kY, 0),
                        .width = LengthAt(kWidth, parent.viewWidth),
                        .height = LengthAt(kHeight, parent.viewHeight)};
  if (space.width <= 0 || space.height <= 0) {
    return false;
  }
  // The renderer clips its contents to its edges, unless its `overflow` is
  // "visible" or "auto".
  if (!pending_.overflows) {
    BoxIn(space);
  }
  bool clamped = false;
  Matrix place = Translation(space.x, space.y);
  if (hasBox_) {
    if (box_.width <= 0 || box_.height <= 0) {
      return false;
    }
    place = FitBox(box_, space, fit_, clamped);
    pending_.viewWidth = box_.width;
    pending_.viewHeight = box_.height;
  } else {
    pending_.viewWidth = space.width;
    pending_.viewHeight = space.height;
  }
  pending_.matrix = Multiply(parent.matrix, place, clamped);
  if (clamped) {
    // As for the root: the renderer draws none of what is inside.
    Note(SvgLeftOut::kHeldNumber);
    return false;
  }
  return true;
}

Fixed SvgRenderer::LengthAt(Slot slot, Fixed otherwise) const noexcept {
  return (lengthsSet_ & BitOf(slot)) != 0 ? lengths_[slot] : otherwise;
}

Point SvgRenderer::Radii() const noexcept {
  // SVG 2, "Geometry Properties": a radius that the element does not specify is
  // the other one, and one less than zero is not valid, so the element does not
  // specify it.
  const Fixed across = LengthAt(kRadiusX, -1);
  const Fixed down = LengthAt(kRadiusY, -1);
  return {.x = std::max<Fixed>(across < 0 ? down : across, 0), .y = std::max<Fixed>(down < 0 ? across : down, 0)};
}

// ---- Shapes ----

bool SvgRenderer::Shows(std::uint8_t& gray, std::uint8_t& alpha) const noexcept {
  if (canvas_ == nullptr || pending_.display == Display::kNone || unreadable_ || lateTransform_ || outlineBad_ ||
      pending_.hidden) {
    return false;
  }
  std::uint8_t solid = pending_.fill.alpha;
  gray = pending_.fill.gray;
  if (pending_.gradient != 0) {
    // A gradient that was found supplies its own opacity at each position.
    gray = 0;
    solid = 255;
  } else if (pending_.fill.kind == SvgPaint::Kind::kCurrent) {
    gray = pending_.color;
    solid = pending_.colorAlpha;
  } else if (pending_.fill.kind != SvgPaint::Kind::kGray) {
    return false;
  }
  alpha = Both(Both(solid, pending_.fillOpacity), Both(Parent().opacity, pending_.ownOpacity));
  return alpha != 0;
}

bool SvgRenderer::StrokeShows(Filling& filling) const noexcept {
  if (canvas_ == nullptr || pending_.display == Display::kNone || unreadable_ || lateTransform_ || outlineBad_ ||
      pending_.hidden || pending_.strokeStyle.width <= 0) {
    return false;
  }
  const SvgPaint& paint = pending_.stroke;
  std::uint8_t gray = paint.gray;
  std::uint8_t solid = paint.alpha;
  if (paint.kind == SvgPaint::Kind::kCurrent) {
    gray = pending_.color;
    solid = pending_.colorAlpha;
  } else if (paint.kind != SvgPaint::Kind::kGray) {
    return false;
  }
  filling = {.rule = FillRule::kNonZero,
             .gray = gray,
             .alpha = Both(Both(solid, pending_.strokeOpacity), Both(Parent().opacity, pending_.ownOpacity)),
             .boxed = pending_.boxed,
             .boxFrom = pending_.boxFrom,
             .boxTo = pending_.boxTo,
             .gradient = 0,
             .matrix = Matrix(),
             .viewWidth = 0,
             .viewHeight = 0};
  return filling.alpha != 0;
}

bool SvgRenderer::DrawShape() noexcept {
  if (pending_.display != Display::kNone && !pending_.hidden) {
    // A stroke painted with a gradient or a pattern: the renderer draws its
    // fallback paint.
    if (pending_.stroke.server && pending_.strokeStyle.width > 0) {
      Note(SvgLeftOut::kStroke);
    }
    if (pending_.fill.server && pending_.gradient == 0) {
      Note(SvgLeftOut::kPaintServer);
    }
  }
  if (lateTransform_) {
    Note(SvgLeftOut::kLateTransform);
  }
  std::uint8_t gray = 0;
  std::uint8_t alpha = 0;
  // A line has no inside to fill.
  const bool shown = element_ != Element::kLine && Shows(gray, alpha);
  const Filling filling = {.rule = pending_.evenOdd ? FillRule::kEvenOdd : FillRule::kNonZero,
                           .gray = gray,
                           .alpha = alpha,
                           .boxed = pending_.boxed,
                           .boxFrom = pending_.boxFrom,
                           .boxTo = pending_.boxTo,
                           .gradient = shown ? pending_.gradient : 0,
                           .matrix = pending_.gradient != 0 && shown ? ElementMatrix() : Matrix(),
                           .viewWidth = pending_.viewWidth,
                           .viewHeight = pending_.viewHeight};
  Filling stroke;
  const bool stroked = StrokeShows(stroke);

  switch (element_) {
    case Element::kPath:
    case Element::kPolygon:
    case Element::kPolyline:
      if (streaming_) {
        // Its lines are in the canvas already, whether or not it shows: its
        // stroke's lines, if the renderer was stroking it, or else its own.
        EndOutline();
        if (stroking_) {
          const bool same = pending_.strokeStyle == streamStyle_;
          if (shown || (stroked && !same)) {
            Note(SvgLeftOut::kStroke);
          }
          FillOutline(stroked && same, stroke);
        } else {
          if (stroked) {
            Note(SvgLeftOut::kStroke);
          }
          FillOutline(shown, filling);
        }
        return true;
      }
      if (heldSize_ == 0 || (!shown && !stroked)) {
        return false;
      }
      // The renderer holds its data, and reads it now that it has read the
      // whole tag: for the fill, and then for the stroke.
      if (shown) {
        BeginOutline(ElementMatrix());
        drain_ = filling;
        StrokeLater(stroked, stroke);
      } else {
        BeginStroke(ElementMatrix(), pending_.strokeStyle);
        drain_ = stroke;
      }
      draining_ = true;
      return true;
    case Element::kRect:
    case Element::kCircle:
    case Element::kEllipse:
    case Element::kLine:
      if ((!shown && !stroked) || !HasOutline()) {
        return false;
      }
      if (shown) {
        BeginOutline(ElementMatrix());
        Outline();
        FillOutline(true, filling);
        StrokeLater(stroked, stroke);
      } else {
        BeginStroke(ElementMatrix(), pending_.strokeStyle);
        Outline();
        FillOutline(true, stroke);
      }
      return true;
    case Element::kIgnored:
    case Element::kSvg:
    case Element::kGroup:
    case Element::kUse:
      return false;
  }
  return false;
}

void SvgRenderer::StrokeLater(bool stroked, const Filling& stroke) noexcept {
  strokeNext_ = stroked;
  if (stroked) {
    strokeFilling_ = stroke;
    strokeMatrix_ = ElementMatrix();
  }
}

void SvgRenderer::StrokeNext() noexcept {
  strokeNext_ = false;
  BeginStroke(strokeMatrix_, pending_.strokeStyle);
  if (element_ == Element::kPath || element_ == Element::kPolygon || element_ == Element::kPolyline) {
    // The renderer reads the held data again.
    heldAt_ = 0;
    draining_ = true;
    drain_ = strokeFilling_;
    return;
  }
  Outline();
  FillOutline(true, strokeFilling_);
}

void SvgRenderer::BeginOutline(const Matrix& matrix) noexcept {
  stroking_ = false;
  flattener_ = PathFlattener(*canvas_, matrix, tolerance_);
  // A curve that lies outside the strip need not be divided into lines.
  bool clamped = false;
  const auto pixels = [&clamped](std::int64_t count) noexcept { return Clamp32(count * kFixedOne, clamped); };
  flattener_.KeepTo({.x = 0, .y = pixels(canvas_->Top())},
                    {.x = pixels(canvas_->Width()), .y = pixels(std::int64_t{canvas_->Top()} + canvas_->Rows())});
  StartReading();
}

void SvgRenderer::BeginStroke(const Matrix& matrix, const StrokeStyle& style) noexcept {
  stroking_ = true;
  strokeOut_ = PathFlattener(*canvas_, matrix, tolerance_);
  const std::int64_t scale = std::max<Coefficient>(LargestScale(matrix), 1);
  StrokeStyle drawn = style;
  widening_ = false;
  if (thinnest_ > 0) {
    // The least stretch is the absolute determinant divided by the greatest
    // stretch. Keep both products at full precision until the division, since
    // a small scale makes the determinant smaller still. Each product is at
    // most INT32_MAX squared in magnitude, so their difference fits in 64 bits.
    const std::int64_t determinant = (std::int64_t{matrix.a} * matrix.d) - (std::int64_t{matrix.b} * matrix.c);
    const std::int64_t size = determinant < 0 ? -determinant : determinant;
    const std::int64_t stretch = std::max<Coefficient>(LongestStretch(matrix), 1);
    const std::int64_t smallest = std::min<std::int64_t>((size + (stretch / 2)) / stretch, kFixedMax);
    constexpr std::int64_t kHalf = kCoefficientOne / 2;
    const std::int64_t pixels = ShiftDown((std::int64_t{style.width} * smallest) + kHalf, kCoefficientBits);
    if (smallest > 0 && pixels < thinnest_) {
      bool clamped = false;
      const Fixed width = Clamp32((std::int64_t{thinnest_} * kCoefficientOne) / smallest, clamped);
      // Rounding can leave a stroke that is as wide as the minimum just under
      // it: only a width that grows counts as widened.
      if (width > style.width) {
        drawn.width = width;
        widening_ = true;
      }
    }
  }
  stroker_.Begin(strokeOut_, drawn, steps_ ? &steps_->stroke : nullptr);
  // The flattener divides the outline into lines in its own coordinates, as
  // finely as it would in pixels: the tolerance there is the tolerance in
  // pixels divided by the matrix's largest scale. It is at most a 4,096th of
  // the largest position, which keeps its square in range.
  constexpr std::int64_t kLoosest = 16777216;
  const std::int64_t tolerance =
      std::clamp<std::int64_t>((std::int64_t{tolerance_} * kCoefficientOne) / scale, 1, kLoosest);
  flattener_ = PathFlattener(stroker_, Matrix(), static_cast<Fixed>(tolerance));
  StartReading();
}

PathSink& SvgRenderer::OutlineSink() noexcept {
  // A path command can also move to the start of a new subpath.
  static_assert(PathFlattener::Steps::kCommands >= std::size_t{2} * kMostCommandsPerStep);
  if (steps_) {
    return steps_->path;
  }
  return flattener_;
}

void SvgRenderer::StartReading() noexcept {
  reader_ = SvgPathReader(OutlineSink());
  talliedCommands_ = 0;
  talliedLines_ = 0;
  // The points of a polygon are path data except for the letter that path
  // data begins with, and the one that a polygon ends with.
  if (element_ == Element::kPolygon || element_ == Element::kPolyline) {
    reader_.Feed("M");
  }
  closesOutline_ = element_ == Element::kPolygon;
}

void SvgRenderer::EndOutline() noexcept {
  if (closesOutline_) {
    reader_.Feed("Z");
  }
  if (reader_.Finish() != SvgPathStatus::kOk) {
    Note(SvgLeftOut::kBadPath);
  }
  if (reader_.Clamped()) {
    Note(SvgLeftOut::kHeldNumber);
  }
  Tally();
}

void SvgRenderer::Tally() noexcept {
  report_.commands += reader_.Commands() - talliedCommands_;
  talliedCommands_ = reader_.Commands();
  // The lines passed to the canvas: the stroke's lines, if this is a stroke.
  const std::uint32_t lines = stroking_ ? strokeOut_.Lines() : flattener_.Lines();
  report_.lines += lines - talliedLines_;
  talliedLines_ = lines;
}

void SvgRenderer::FillOutline(bool shown, const Filling& filling) noexcept {
  if (steps_) {
    steps_->filling = filling;
    steps_->shown = shown;
    steps_->fill = true;
    return;
  }
  Paint(shown, filling);
}

bool SvgRenderer::Continue() noexcept {
  if (!steps_) {
    return false;
  }
  // Finish the current stroke segment before advancing its curve. The
  // gradient needs the bounds of the entire outline, so paint comes last.
  if ((stroking_ && stroker_.Continue()) || steps_->path.Step(flattener_)) {
    Tally();
    return true;
  }
  if (steps_->fill) {
    steps_->fill = false;
    Paint(steps_->shown, steps_->filling);
    return true;
  }
  return false;
}

void SvgRenderer::Paint(bool shown, const Filling& filling) noexcept {
  if (stroking_) {
    stroker_.Finish();
    if (stroker_.Clamped() || strokeOut_.Clamped()) {
      Note(SvgLeftOut::kHeldNumber);
    }
    if (stroker_.DashesCut()) {
      Note(SvgLeftOut::kStroke);
    }
  }
  if (flattener_.Clamped()) {
    Note(SvgLeftOut::kHeldNumber);
  }
  Tally();
  // A gradient that cannot be laid out for this shape shows nothing.
  const bool graded = shown && filling.gradient != 0;
  if (graded && !Ramp(filling)) {
    shown = false;
  }
  // With nothing to show, this only clears the outline from the canvas.
  const std::uint8_t alpha = shown ? filling.alpha : 0;
  if (shown && graded) {
    if (filling.boxed) {
      canvas_->Fill(filling.rule, ramp_, alpha, filling.boxFrom, filling.boxTo);
    } else {
      canvas_->Fill(filling.rule, ramp_, alpha);
    }
  } else if (filling.boxed) {
    canvas_->Fill(filling.rule, filling.gray, alpha, filling.boxFrom, filling.boxTo);
  } else {
    canvas_->Fill(filling.rule, filling.gray, alpha);
  }
  if (shown && stroking_) {
    ++report_.strokes;
    if (widening_) {
      ++report_.widened;
    }
  } else if (shown) {
    ++report_.shapes;
  }
  stroking_ = false;
}

void SvgRenderer::Drain() noexcept {
  // The bound on bytes stops a call that finds few commands among them.
  const std::size_t most = std::min<std::size_t>(heldSize_ - heldAt_, kHeldPathData);
  heldAt_ +=
      static_cast<std::uint32_t>(reader_.Step(core::TextOf(HeldRoom().subspan(heldAt_, most)), kCommandsPerStep));
  Tally();
  if (heldAt_ < heldSize_) {
    return;
  }
  draining_ = false;
  if (!streaming_) {
    // That was all of an outline whose tag has ended.
    EndOutline();
    FillOutline(true, drain_);
    if (strokeNext_) {
      // The renderer reads its data again, for its stroke.
      heldAt_ = 0;
      return;
    }
  }
  DropHeld();
}

std::span<std::uint8_t> SvgRenderer::HeldRoom() noexcept {
  return heldInBlock_ ? FreeRoom() : std::span<std::uint8_t>(held_);
}

std::size_t SvgRenderer::HoldPathData(std::string_view piece, bool ofInput) noexcept {
  const std::size_t room = HeldRoom().size() - (ofInput ? kHeldSpare : 0);
  const std::size_t fits = std::min(piece.size(), room - std::min<std::size_t>(heldSize_, room));
  std::copy_n(piece.begin(), fits, HeldRoom().subspan(heldSize_, fits).begin());
  heldSize_ += static_cast<std::uint32_t>(fits);
  return fits;
}

void SvgRenderer::DropHeld() noexcept {
  heldInBlock_ = false;
  heldSize_ = 0;
  heldAt_ = 0;
}

std::size_t SvgRenderer::TakePathData(std::string_view piece, bool ofInput) noexcept {
  // With nothing to draw into, or once it has abandoned the outline, the
  // renderer does not read the data.
  if (canvas_ == nullptr || outlineBad_) {
    return piece.size();
  }
  if (streaming_) {
    // A piece that an entity stood for cannot be given back: it is a few bytes,
    // and the path reader consumes it whole.
    const std::size_t used = ofInput ? reader_.Step(piece, kCommandsPerStep) : piece.size();
    if (!ofInput) {
      reader_.Feed(piece);
    }
    Tally();
    return used;
  }

  // Whitespace before the data begins is not worth holding.
  std::size_t from = 0;
  while (heldSize_ == 0 && from < piece.size() && IsSvgSpace(piece[from])) {
    ++from;
  }
  std::string_view rest = piece;
  rest.remove_prefix(from);
  rest.remove_prefix(HoldPathData(rest, ofInput));
  if (!rest.empty() && !heldInBlock_ && FreeRoom().size() > held_.size()) {
    // Too long for the renderer's own room: the data moves to the memory for
    // definitions.
    std::ranges::copy(std::span(held_).first(heldSize_), FreeRoom().begin());
    heldInBlock_ = true;
    rest.remove_prefix(HoldPathData(rest, ofInput));
  }
  if (rest.empty()) {
    return piece.size();
  }
  if (!ofInput) {
    // Several entities in a row in path data, with no room left even for one:
    // the renderer abandons the outline.
    outlineBad_ = true;
    DropHeld();
    Note(SvgLeftOut::kBadPath);
    return piece.size();
  }

  // Too long to hold. From here the renderer draws the data as it arrives, with
  // what it knows of the element so far: first what it held, then the rest.
  if (unreadable_) {
    outlineBad_ = true;
    DropHeld();
    return piece.size();
  }
  // The renderer applies the style sheet's rules to the shape now, by its
  // name and by the classes that the tag has specified so far, and again when
  // the tag ends. So it strokes a shape to which a rule gives a stroke and no
  // fill. Every search of the kept records ends its call, so this is the only
  // search that this call makes.
  if (rules_ > 0) {
    Style();
    ++report_.looked;
  }
  // The renderer strokes the data if by now the shape has a stroke and no
  // fill, and fills it otherwise. A fill that refers to a paint counts as a
  // fill, since the renderer looks up what it refers to only when the tag ends.
  streaming_ = true;
  Filling unused;
  std::uint8_t gray = 0;
  std::uint8_t alpha = 0;
  if (StrokeShows(unused) && !Shows(gray, alpha) && !pending_.fill.server) {
    streamStyle_ = pending_.strokeStyle;
    BeginStroke(ElementMatrix(), streamStyle_);
  } else {
    BeginOutline(ElementMatrix());
  }
  draining_ = true;
  return piece.size() - rest.size();
}

bool SvgRenderer::HasOutline() const noexcept {
  switch (element_) {
    case Element::kRect:
      return LengthAt(kWidth, 0) > 0 && LengthAt(kHeight, 0) > 0;
    case Element::kCircle:
      return LengthAt(kRadius, 0) > 0;
    case Element::kEllipse:
      return Radii().x > 0 && Radii().y > 0;
    case Element::kLine:
      return true;
    case Element::kIgnored:
    case Element::kSvg:
    case Element::kGroup:
    case Element::kPath:
    case Element::kPolygon:
    case Element::kPolyline:
    case Element::kUse:
      break;
  }
  return false;
}

void SvgRenderer::Outline() noexcept {
  switch (element_) {
    case Element::kRect:
      OutlineRect();
      break;
    case Element::kCircle: {
      const Fixed radius = LengthAt(kRadius, 0);
      OutlineEllipse(LengthAt(kMiddleX, 0), LengthAt(kMiddleY, 0), radius, radius);
      break;
    }
    case Element::kEllipse:
      OutlineEllipse(LengthAt(kMiddleX, 0), LengthAt(kMiddleY, 0), Radii().x, Radii().y);
      break;
    case Element::kLine:
      // From (x1, y1) to (x2, y2), in the slots of x, y, width and height.
      OutlineSink().MoveTo({.x = LengthAt(kX, 0), .y = LengthAt(kY, 0)});
      OutlineSink().LineTo({.x = LengthAt(kWidth, 0), .y = LengthAt(kHeight, 0)});
      report_.commands += 2;
      break;
    case Element::kIgnored:
    case Element::kSvg:
    case Element::kGroup:
    case Element::kPath:
    case Element::kPolygon:
    case Element::kPolyline:
    case Element::kUse:
      break;
  }
}

void SvgRenderer::OutlineRect() noexcept {
  const Fixed x = LengthAt(kX, 0);
  const Fixed y = LengthAt(kY, 0);
  const Fixed width = LengthAt(kWidth, 0);
  const Fixed height = LengthAt(kHeight, 0);
  // Neither corner radius is more than half the side it is on.
  const Fixed radiusX = std::min<Fixed>(Radii().x, width / 2);
  const Fixed radiusY = std::min<Fixed>(Radii().y, height / 2);

  bool clamped = false;
  const Fixed right = Sum(x, width, clamped);
  const Fixed bottom = Sum(y, height, clamped);
  if (radiusX == 0 || radiusY == 0) {
    OutlineSink().MoveTo({.x = x, .y = y});
    OutlineSink().LineTo({.x = right, .y = y});
    OutlineSink().LineTo({.x = right, .y = bottom});
    OutlineSink().LineTo({.x = x, .y = bottom});
    report_.commands += 5;
  } else {
    // Where the corners begin and end along each side.
    const Fixed leftIn = Sum(x, radiusX, clamped);
    const Fixed rightIn = Sum(right, -radiusX, clamped);
    const Fixed topIn = Sum(y, radiusY, clamped);
    const Fixed bottomIn = Sum(bottom, -radiusY, clamped);
    // Each side, and then the quarter of an ellipse that turns its corner.
    OutlineSink().MoveTo({.x = leftIn, .y = y});
    OutlineSink().LineTo({.x = rightIn, .y = y});
    OutlineSink().ArcTo(radiusX, radiusY, 0, false, true, {.x = right, .y = topIn});
    OutlineSink().LineTo({.x = right, .y = bottomIn});
    OutlineSink().ArcTo(radiusX, radiusY, 0, false, true, {.x = rightIn, .y = bottom});
    OutlineSink().LineTo({.x = leftIn, .y = bottom});
    OutlineSink().ArcTo(radiusX, radiusY, 0, false, true, {.x = x, .y = bottomIn});
    OutlineSink().LineTo({.x = x, .y = topIn});
    OutlineSink().ArcTo(radiusX, radiusY, 0, false, true, {.x = leftIn, .y = y});
    report_.commands += 10;
  }
  OutlineSink().Close();
  if (clamped) {
    Note(SvgLeftOut::kHeldNumber);
  }
}

void SvgRenderer::OutlineEllipse(Fixed middleX, Fixed middleY, Fixed radiusX, Fixed radiusY) noexcept {
  bool clamped = false;
  const Fixed left = Sum(middleX, -radiusX, clamped);
  const Fixed right = Sum(middleX, radiusX, clamped);
  const Fixed top = Sum(middleY, -radiusY, clamped);
  const Fixed bottom = Sum(middleY, radiusY, clamped);
  // Four quarter arcs, from its rightmost point around through the bottom.
  OutlineSink().MoveTo({.x = right, .y = middleY});
  OutlineSink().ArcTo(radiusX, radiusY, 0, false, true, {.x = middleX, .y = bottom});
  OutlineSink().ArcTo(radiusX, radiusY, 0, false, true, {.x = left, .y = middleY});
  OutlineSink().ArcTo(radiusX, radiusY, 0, false, true, {.x = middleX, .y = top});
  OutlineSink().ArcTo(radiusX, radiusY, 0, false, true, {.x = right, .y = middleY});
  OutlineSink().Close();
  report_.commands += 6;
  if (clamped) {
    Note(SvgLeftOut::kHeldNumber);
  }
}

}  // namespace bn::draw
