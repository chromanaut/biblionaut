#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>
#include <utility>

#include "draw/fill.h"
#include "draw/fixed.h"
#include "draw/flatten.h"
#include "draw/stroke.h"
#include "draw/svg_declarations.h"
#include "draw/svg_path.h"
#include "draw/svg_sheet.h"
#include "draw/svg_size.h"
#include "draw/svg_tags.h"
#include "draw/svg_values.h"

namespace bn::draw {

// The result of reading an SVG file.
enum class SvgStatus : std::uint8_t {
  kOk = 0,
  kNotSvg,  // The file has no element, or its first element is not `svg`.
  // The tags contain an error. The renderer has drawn the shapes before it.
  kMalformed,
  // The file ended with elements still open. The renderer has drawn every whole
  // shape, if the caller called Step() until SvgRenderer::Pending() returned
  // false.
  kTruncated,
};

// Returns a status's name for diagnostics, such as "not svg".
const char* SvgStatusName(SvgStatus status) noexcept;

// The content that the renderer leaves out of a drawing, or draws differently. A
// report has one bit for each value.
enum class SvgLeftOut : std::uint32_t {
  kText = 1U << 0U,   // `text`, which the renderer does not draw.
  kImage = 1U << 1U,  // `image`, which the renderer does not draw.
  // A `use` of an element that the renderer has not kept. It draws nothing.
  kUse = 1U << 2U,
  // Style sheet content that SvgSheetReader does not support or that is too
  // long to keep. Or a sheet that comes after a shape, or after a gradient stop
  // that one of the sheet's rules could style.
  kStyleSheet = 1U << 3U,
  // A stroke that is painted with a gradient or a pattern, which the renderer
  // draws with the fallback paint that follows the `url()`, or not at all. Or a
  // stroke or a fill left out because the path data was too long to hold. Or an
  // outline with more dashes than Stroker::kMostDashesPerOutline, which ends in
  // a solid stroke.
  kStroke = 1U << 4U,
  // A fill that refers to something other than an earlier linear gradient,
  // which the renderer draws with the fallback paint or not at all. Or a
  // gradient whose `href` the renderer could not resolve, or with more stops
  // than kMostStops.
  kPaintServer = 1U << 5U,
  // `clip-path`, `mask`, or `filter`. The renderer draws the element without
  // the effect.
  kClip = 1U << 6U,
  kMask = 1U << 7U,
  kFilter = 1U << 8U,
  kMarker = 1U << 9U,      // A marker on an outline, which the renderer does not draw.
  kForeign = 1U << 10U,    // `foreignObject`, which the renderer does not draw.
  kAnimation = 1U << 11U,  // Animation or a script, which the renderer ignores.
  // An element that SVG does not define. The renderer skips it with its
  // contents.
  kUnknownElement = 1U << 12U,
  kTooDeep = 1U << 13U,  // Groups nested deeper than kDeepest, which the renderer skips.
  // A `transform` that follows path data too long to hold. The renderer leaves
  // the shape out.
  kLateTransform = 1U << 14U,
  // A value that is not valid, in an attribute, in `style`, or in a rule for an
  // element that the renderer drew. Or a value that is too long, in an
  // attribute or in `style`. Or, in a file with a style sheet, a `class` longer
  // than kLongestClasses.
  kBadValue = 1U << 15U,
  kBadPath = 1U << 16U,  // Path data with an error. The renderer draws the part before it.
  // A number that is too large, which the renderer clamps. Or an `svg` that
  // needs a scale or a position too large for a matrix, which the renderer
  // leaves out.
  kHeldNumber = 1U << 17U,
  // `opacity` on a group. The renderer applies it to each shape separately,
  // which looks different where the shapes overlap.
  kGroupOpacity = 1U << 18U,
  // A nested `svg` that is skewed, or rotated by other than a multiple of a
  // quarter turn. The renderer does not clip it to its edges.
  kViewportClip = 1U << 19U,
  kSwitch = 1U << 20U,         // `switch`. The renderer draws every child, not only the first that applies.
  kUnknownEntity = 1U << 21U,  // An entity that the file declares. It expands to nothing.
  // A definition that did not fit in the memory. Or a named element inside
  // kDeepestNamed others, which the renderer keeps only as part of those.
  kNoRoom = 1U << 22U,
  kUseLimit = 1U << 23U,  // A `use` beyond kMostReused or kDeepestUse, which draws nothing.
  // A property that the renderer does not apply, with a value that changes the
  // drawing: `transform`, a position, or a size set in CSS, `vector-effect`, or
  // a `paint-order` that puts the stroke first.
  kProperty = 1U << 24U,
};

// Returns a few words for one bit of a report, such as "a stroke".
const char* SvgLeftOutName(SvgLeftOut what) noexcept;

// The renderer's counts for one pass over a file.
struct SvgReport {
  std::uint32_t leftOut = 0;    // A bit of SvgLeftOut for each kind found.
  std::uint32_t elements = 0;   // The elements read, including each repeat through a `use`.
  std::uint32_t shapes = 0;     // The shapes filled.
  std::uint32_t strokes = 0;    // The shapes stroked.
  std::uint32_t widened = 0;    // The strokes widened to the minimum width.
  std::uint32_t commands = 0;   // The path commands in the outlines.
  std::uint32_t lines = 0;      // The lines passed to the canvas.
  std::uint32_t deepest = 0;    // The most groups open at once.
  std::uint32_t kept = 0;       // The bytes of `defs` and of hidden elements kept.
  std::uint32_t reused = 0;     // The kept bytes read again for `use`.
  std::uint32_t rules = 0;      // The style sheet rules kept.
  std::uint32_t gradients = 0;  // The linear gradients kept.
  std::uint32_t looked = 0;     // The searches of the kept records.

  bool Has(SvgLeftOut what) const noexcept { return (leftOut & std::to_underlying(what)) != 0; }
};

// Draws an SVG file into a strip of a picture. docs/svg.md (A whole file)
// describes the part of SVG that it supports, the limits, and the design.
//
// For each strip, call Begin(), pass the whole file to Step(), call Step() with
// no bytes while Pending() returns true, and then call Finish(). The renderer
// keeps nothing of the file from one pass to the next. Report() then lists what
// it left out.
//
// The caller provides the memory for definitions: the elements that a `use` can
// draw, the style sheet rules, and the gradients (KeepDefinitionsIn()). Without
// that memory, the renderer leaves all of them out. The renderer allocates
// nothing.
//
// Step() does a bounded amount of work: at most kTokensPerStep tokens,
// kMostCommandsPerStep path commands, kMostLooksPerStep searches of the
// definitions, and one fill or stroke. Any sequence of bytes ends in a status.
// Used by one task.
class SvgRenderer {
 public:
  // The most groups that can be open at once. The renderer skips a deeper group
  // and its contents.
  static constexpr std::size_t kDeepest = 32;
  // The largest distance between a curve and its lines: a sixteenth of a pixel.
  // Antialiased edges need a finer tolerance than the flattener's default,
  // which can change a pixel's coverage by up to a quarter.
  static constexpr Fixed kDefaultTolerance = 256;
  // The most bytes of path data that this object holds, and the most held path
  // data that one call reads. The renderer holds longer data in the free part
  // of the memory for definitions.
  static constexpr std::size_t kHeldPathData = 512;
  // Extra space for the text of an entity in path data. The text is a few
  // bytes, and the renderer cannot return it to the tag reader.
  static constexpr std::size_t kHeldSpare = 16;
  static constexpr std::uint32_t kTokensPerStep = 16;
  // The number of commands that one call requests from the path reader.
  static constexpr std::uint32_t kCommandsPerStep = 16;
  // The most commands that one call passes to an outline. The path reader can
  // return one command more than requested, and the end of a polygon adds its
  // last point and its close.
  static constexpr std::uint32_t kMostCommandsPerStep = kCommandsPerStep + 3;
  // The most lines that one call passes to the canvas. A command becomes at
  // most kMostLinesPerArc lines. In a stroke, each of those becomes
  // Stroker::kMostLinesPerLine, a command can end a subpath, and all of the
  // outline's dashes can begin and end in one call.
  static constexpr std::uint64_t kMostLinesPerStep =
      (std::uint64_t{kMostCommandsPerStep} *
       ((std::uint64_t{PathFlattener::kMostLinesPerArc} * Stroker::kMostLinesPerLine) + Stroker::kMostLinesPerEnd)) +
      (std::uint64_t{Stroker::kMostDashesPerOutline} * (Stroker::kMostLinesPerLine + Stroker::kMostLinesPerEnd));
  // After the renderer has read this many bytes of definitions again in one
  // pass, it draws no further `use`. Without a limit, a small file whose
  // elements use each other could demand hours of work.
  static constexpr std::uint32_t kMostReused = 1048576;
  // The most `use` elements that can be open at once, each inside the element
  // that the previous `use` draws.
  static constexpr std::size_t kDeepestUse = 4;
  // The longest `id` that a `use` or a gradient can refer to.
  static constexpr std::size_t kLongestId = 64;
  // The most elements with an `id` that can be open at once in `defs`. A `use`
  // cannot refer to an element nested deeper, unless that element is empty.
  static constexpr std::size_t kDeepestNamed = 8;
  // The most bytes of kept definitions that one call reads.
  static constexpr std::size_t kReusedPerStep = 1024;
  // The most memory for definitions that the renderer uses. A record stores a
  // position in three bytes.
  static constexpr std::size_t kMostKept = 16777216;
  // The renderer stops keeping the contents of a hidden element when 1 /
  // kHiddenShare of the memory is in use. Few drawings use those contents, and
  // `defs`, style sheets, and gradients need the rest of the memory.
  static constexpr std::size_t kHiddenShare = 4;
  // The size of a record without its data. Each kept element with an `id`, each
  // style sheet rule, and each gradient needs a record.
  static constexpr std::size_t kBytesPerDefinition = 8;
  // The most stops that the renderer keeps of a gradient.
  static constexpr std::size_t kMostStops = GrayRamp::kMostStops;
  // The most bytes of an element's `class` that the renderer examines. It
  // ignores a name that ends beyond them.
  static constexpr std::size_t kLongestClasses = 64;
  // The most bytes that the renderer keeps of a style sheet rule's selectors
  // and declarations. It leaves out a longer rule.
  static constexpr std::size_t kLongestRule = 256;
  // The most searches of the kept records in one call: one for the style sheet
  // rules that match an element, one for the gradient that fills it, and one
  // for the element that a `use` refers to or for a later gradient that the
  // first gradient inherits from.
  static constexpr std::uint32_t kMostLooksPerStep = 3;

  struct Steps;

  SvgRenderer() noexcept;
  ~SvgRenderer() = default;
  // The object contains pointers to its own members, so it cannot be copied.
  SvgRenderer(const SvgRenderer&) = delete;
  SvgRenderer& operator=(const SvgRenderer&) = delete;

  // Provides the memory for definitions, of which the renderer uses at most
  // kMostKept bytes. Call this before Begin(), never during a pass. The memory
  // must stay valid while the renderer is in use. Begin() empties the memory.
  // During a pass, its free part also holds long path data.
  //
  // `defs` needs at most the length of its contents and end tag, plus
  // kBytesPerDefinition for each element inside it that has an `id`. The
  // renderer leaves out and reports what does not fit.
  void KeepDefinitionsIn(std::span<std::uint8_t> block) noexcept {
    block_ = block.first(std::min(block.size(), kMostKept));
    keptBytes_ = 0;
    recordBytes_ = 0;
    records_ = 0;
    rules_ = 0;
  }

  // Sets the transformation from the fitted picture (the `width` and `height`
  // of Begin()) to the strips' pixels, for example to center the picture on a
  // page or to rotate it into a panel's rows. Use a multiple of a quarter turn:
  // the renderer cannot clip a picture, or a nested `svg`, at any other angle.
  // The matrix applies to all later passes. The default is the identity.
  void PlaceOn(const Matrix& matrix) noexcept { place_ = matrix; }

  // Sets the minimum stroke width in pixels, for all later passes. The renderer
  // widens a thinner stroke to that width, measured in the direction in which
  // the shape's matrix makes it thinnest. Zero, the default, leaves every
  // stroke as written. docs/svg.md (Thin strokes) gives the reason.
  void SetThinnestStroke(Fixed pixels) noexcept { thinnest_ = std::max<Fixed>(pixels, 0); }

  // Begins a pass over a file, which draws the picture at `width` by `height`
  // pixels into `canvas`. A Filler draws the part that is in its strip, over
  // the pixels already there. A SpoolWriter records the whole picture
  // (draw/spool.h).
  //
  // Without a canvas, the renderer draws nothing and skips path data. Such a
  // pass finds the drawing's size, and the part of the report that needs no
  // drawing.
  //
  // With `steps`, Step() leaves the work on an outline to Continue(). After
  // each Step(), including the one that consumes the last byte, call Continue()
  // until it returns false. Each call handles at most one subdivision of a
  // curve, one line, one dash boundary, or one filling.
  void Begin(Canvas* canvas, Fixed width, Fixed height, Fixed tolerance = kDefaultTolerance,
             Steps* steps = nullptr) noexcept;
  [[nodiscard]] bool Continue() noexcept;

  // Reads and draws the next part of the file, and returns the number of bytes
  // consumed. Pass the rest in the next call. A call that works on held path
  // data, a stroke, or a `use` returns 0, so keep calling. After an error,
  // consumes all of `bytes`.
  [[nodiscard]] std::size_t Step(std::string_view bytes) noexcept;

  // Returns whether the bytes consumed so far leave work for another call of
  // Step(). At the end of the file, call Step() with no bytes until this is
  // false, and then Finish().
  bool Pending() const noexcept { return status_ == SvgStatus::kOk && (draining_ || strokeNext_ || reusing_ > 0); }

  // Ends the pass, and returns the status. Discards any work that is Pending().
  SvgStatus Finish() noexcept;

  SvgStatus Status() const noexcept { return status_; }
  // Returns the offset in the file at which the tag reader found an error.
  std::uint32_t ErrorOffset() const noexcept { return tags_.ErrorOffset(); }
  // Returns the size that the file specifies, which is `known` after the first
  // tag.
  const SvgSize& Size() const noexcept { return size_.Size(); }
  const SvgReport& Report() const noexcept { return report_; }

 private:
  enum class Element : std::uint8_t {
    kIgnored,  // An element that the renderer skips.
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
  };

  // The meaning of an attribute of the current element.
  enum class Attribute : std::uint8_t {
    kIgnored,
    kPathData,  // `d`, or `points`.
    kStyle,
    kTransform,
    kViewBox,
    kFit,
    kLength,    // A position or a size, which `slot_` identifies.
    kProperty,  // A property that CSS can also set, which `property_` identifies.
    kId,        // The `id` of an element that the renderer is keeping.
    kHref,      // The `href` of a `use`.
    kClass,     // `class`, for the style sheet's rules.
    kPaint,     // An attribute of a gradient or of a stop, which `paintSlot_` identifies.
  };

  // An attribute of a gradient or of a stop.
  enum class PaintSlot : std::uint8_t { kName, kLink, kX1, kY1, kX2, kY2, kUnits, kTransform, kSpread, kOffset };
  // The part of a gradient that the current element defines.
  enum class PaintElement : std::uint8_t { kNone, kGradient, kStop };

  // The index in `lengths_` of each length that an element can have. The `x1`,
  // `y1`, `x2`, and `y2` of a `line` use the slots of `x`, `y`, `width`, and
  // `height`, because their percentages refer to the same dimensions.
  enum Slot : std::uint8_t { kX, kY, kWidth, kHeight, kRadiusX, kRadiusY, kMiddleX, kMiddleY, kRadius, kSlots };

  enum class Property : std::uint8_t {
    kNone,
    kFill,
    kFillRule,
    kFillOpacity,
    kOpacity,
    kColor,
    kDisplay,
    kVisibility,
    kStroke,
    kStrokeWidth,
    kStrokeOpacity,
    kStrokeJoin,
    kStrokeCap,
    kMiterLimit,
    kDashArray,
    kDashOffset,
    kClipPath,
    kMask,
    kFilter,
    kMarker,
    kMarkerStart,
    kMarkerMid,
    kMarkerEnd,
    kOverflow,
    kStopColor,
    kStopOpacity,
    // The renderer does not apply these, and reports them.
    kTransform,  // `transform` in CSS. The attribute is Attribute::kTransform.
    kVectorEffect,
    kPaintOrder,
  };
  static constexpr std::size_t kProperties = std::size_t{std::to_underlying(Property::kPaintOrder)} + 1;

  static constexpr std::uint32_t PropertyBit(Property property) noexcept {
    return std::uint32_t{1} << unsigned{std::to_underlying(property)};
  }

  enum class Display : std::uint8_t { kShown, kNone, kContents };

  // The state that an element passes on to its contents.
  struct Level {
    Matrix matrix;  // From the element's coordinates to pixels.
    // The width and the height that percentages refer to.
    Fixed viewWidth = 0;
    Fixed viewHeight = 0;
    SvgPaint fill;
    // `color` as a gray and an opacity, which "currentColor" refers to.
    std::uint8_t color = 0;
    std::uint8_t colorAlpha = 255;
    std::uint8_t fillOpacity = 255;
    std::uint8_t opacity = 255;     // The product of the `opacity` of this element and its ancestors.
    std::uint8_t ownOpacity = 255;  // The `opacity` of this element alone, for an explicit `inherit`.
    bool evenOdd = false;
    bool hidden = false;  // `visibility`.
    SvgPaint stroke = {.kind = SvgPaint::Kind::kNone};
    std::uint8_t strokeOpacity = 255;
    StrokeStyle strokeStyle;
    bool overflows = true;  // Whether `overflow` lets the contents show beyond the element's edges.
    // Whether the renderer clips the contents to the box from `boxFrom` to
    // `boxTo`, in pixels.
    bool boxed = false;
    Display display = Display::kShown;
    Point boxFrom;
    Point boxTo;
    // The position of the record of the gradient that `fill` refers to
    // (Kept::top), or zero.
    std::uint32_t gradient = 0;
  };

  // The paint for a fill or a stroke, and its clip box.
  struct Filling {
    FillRule rule = FillRule::kNonZero;
    std::uint8_t gray = 0;
    std::uint8_t alpha = 0;
    bool boxed = false;
    Point boxFrom;
    Point boxTo;
    // The position of a gradient's record, or zero. The matrix and the view's
    // size map the gradient to the shape's pixels.
    std::uint32_t gradient = 0;
    Matrix matrix;
    Fixed viewWidth = 0;
    Fixed viewHeight = 0;
  };

  // A gradient, before Pack() converts it to a record. The renderer does not
  // draw a radial gradient, but keeps it for the linear gradients that inherit
  // from it. A radial gradient has no ends itself, and passes on the ends that
  // it inherits.
  struct Gradient {
    // x1, y1, x2, and y2. By default the gradient crosses the box from left to
    // right.
    std::array<SvgLength, 4> ends = {
        SvgLength(), SvgLength(), {.value = 100 * kNumberOne, .unit = SvgUnit::kPercent}, SvgLength()};
    Matrix transform;
    std::array<std::uint16_t, kMostStops> offsets{};  // In 65,535ths of the gradient's length.
    std::array<std::uint8_t, kMostStops> grays{};
    std::array<std::uint8_t, kMostStops> alphas{};
    std::array<char, kLongestId> name{};
    std::array<char, kLongestId> link{};  // The name that an unresolved `href` refers to.
    std::uint8_t nameSize = 0;
    std::uint8_t linkSize = 0;
    std::uint8_t stops = 0;
    // A bit for each of the ends, the units, the transform, and the spread that
    // the gradient specifies or has inherited.
    std::uint8_t set = 0;
    bool radial = false;
    bool userSpace = false;
    GrayRamp::Spread spread = GrayRamp::Spread::kPad;
  };

  // A record in the memory for definitions. Its last eight bytes are a header:
  // the kind in one byte, `number` in three, and `other` in four. For a
  // definition, `number` is the position of the element among the kept bytes,
  // and `other` the position of its name. A rule or a gradient has `number`
  // bytes of data below the header.
  enum class Record : std::uint8_t { kDefinition, kRule, kGradient, kRadialGradient };
  struct Kept {
    std::span<const std::uint8_t> said;
    std::uint32_t number = 0;
    std::uint32_t other = 0;
    std::uint32_t top = 0;     // The end of the record, which identifies it.
    std::uint32_t bottom = 0;  // The start of the record, and the end of the next newer record.
    Record kind = Record::kDefinition;
  };

  // A kept element that the renderer is drawing for a `use`.
  struct Reuse {
    SvgTagReader reader;
    std::uint32_t at = 0;    // The position of `reader` among the kept bytes.
    std::uint32_t open = 0;  // The number of open elements.
    // The values of `depth_` and `skipping_` to restore at the end.
    std::uint32_t levels = 0;
    std::uint32_t skipping = 0;
    // Whether the element has ended. If it was a `use`, this reuse waits for
    // the reuse that it began.
    bool over = false;
  };

  // An open element in `defs` that has an `id`.
  struct OpenId {
    std::uint32_t at = 0;        // The position of the element among the kept bytes.
    std::uint32_t idAt = 0;      // The position of its name.
    std::uint32_t skipping = 0;  // The value of `skipping_` for its contents.
  };

 public:
  // The extra state of a caller that pauses within an outline (Begin()).
  struct Steps {
    PathFlattener::Steps path;
    Stroker::Progress stroke;
    Filling filling;
    bool fill = false;
    bool shown = false;
  };

 private:
  // Discards lines, for a pass without a canvas.
  class Nowhere final : public LineSink {
   public:
    void MoveTo(Point /*to*/) noexcept override {}
    void LineTo(Point /*to*/) noexcept override {}
    void Close() noexcept override {}
  };

  void Note(SvgLeftOut what) noexcept { report_.leftOut |= std::to_underlying(what); }
  const Level& Parent() const noexcept { return levels_[depth_]; }

  static Property PropertyOf(std::string_view name) noexcept;
  // IsCssWide() returns whether `value` is a keyword that every CSS property
  // accepts, such as "inherit". Resolved() returns the value that "initial",
  // "unset", or "revert" represents, and any other value unchanged.
  static bool IsCssWide(std::string_view value) noexcept;
  static std::string_view Resolved(Property property, std::string_view value, bool innerSvg) noexcept;

  // Handle() handles one token, which the tag reader read from `taken` bytes.
  // If it returns some of those bytes to the tag reader, it reduces `taken`. It
  // returns whether this call of Step() has done enough work. The other
  // functions each handle one kind of token. TakeValue() returns the number of
  // bytes used, and Opened() and Close() return whether they did enough work
  // for one call.
  void Open(std::string_view name) noexcept;
  void BeginAttribute(std::string_view name) noexcept;
  std::size_t TakeValue(std::string_view piece, bool ofInput) noexcept;
  void EndAttribute() noexcept;
  bool Opened(bool empty) noexcept;
  bool OpenedElement(bool empty) noexcept;
  bool Close() noexcept;
  bool Handle(SvgTagReader& reader, const SvgTagToken& token, std::size_t& taken) noexcept;

  // The memory for definitions. FreeRoom() returns its free part.
  // BeginKeeping() starts to keep the contents of the element whose tag has
  // just ended, which is `defs` or a `hidden` element. Keep() copies bytes of
  // the file. Define() records that an element at `at` among the kept bytes has
  // its name at `idAt`. Find() finds the element that the current `use` names.
  std::span<std::uint8_t> FreeRoom() const noexcept;
  void BeginKeeping(bool hidden) noexcept;
  void Keep(std::string_view bytes) noexcept;
  void Define(std::uint32_t at, std::uint32_t idAt) noexcept;
  bool Find(std::uint32_t& at) const noexcept;
  // Adds a record below the previous record. Returns false if it does not fit.
  bool AddRecord(Record kind, std::uint32_t number, std::uint32_t other, std::span<const std::uint8_t> said) noexcept;
  // Reads the record that ends at `top`, and returns false if there is none. To
  // visit the records from oldest to newest, begin at the end of the memory,
  // and continue at each record's `bottom`.
  bool RecordAt(std::uint32_t top, Kept& kept) const noexcept;
  // Returns the position of the record of the linear gradient `name`, or zero.
  // With `orRadial`, also finds a radial gradient.
  std::uint32_t FindGradient(std::string_view name, bool orRadial) const noexcept;
  // Copies what `gradient` does not specify from the gradient that its `href`
  // names, if the renderer has kept that gradient. Searches the records once.
  void InheritFromLink(Gradient& gradient) noexcept;
  // Converts a gradient to a record's data, and back.
  static std::size_t Pack(const Gradient& gradient, std::span<std::uint8_t> said) noexcept;
  static bool Unpack(std::span<const std::uint8_t> said, Gradient& gradient) noexcept;
  // OpenUse() begins to draw the element that a `use` refers to. ReuseSome()
  // draws it, a few tokens per call, and EndReuse() restores the state from
  // before the `use`.
  bool OpenUse(bool empty) noexcept;
  void ReuseSome() noexcept;
  void EndReuse() noexcept;

  // Returns whether the renderer can drop the text of a token inside `defs`,
  // because no `use` needs it.
  bool IsNotReadAgain(const SvgTagToken& token) const noexcept;

  // ReadSheet() parses a piece of a style sheet, EndRule() keeps the current
  // rule, and Style() applies the matching rules to the current element.
  void ReadSheet(std::string_view piece) noexcept;
  void EndRule() noexcept;
  void Style() noexcept;
  // SetPaint() reads an attribute of a gradient or of a stop. AddStop() adds
  // the current stop to the gradient. EndGradient() keeps the complete
  // gradient, and returns whether it searched the records. Ramp() maps a
  // gradient to a shape's pixels, and returns false if the gradient paints
  // nothing.
  void SetPaint(std::string_view value) noexcept;
  void AddStop() noexcept;
  bool EndGradient() noexcept;
  bool Ramp(const Filling& filling) noexcept;
  // Records the name that a `fill` of `url(...)` refers to, if any.
  void TakeFillName(std::string_view value) noexcept;

  std::size_t TakePathData(std::string_view piece, bool ofInput) noexcept;
  // HeldRoom() returns the memory for held path data. HoldPathData() copies the
  // part of a piece that fits there, and returns its length. DropHeld()
  // discards the data.
  std::span<std::uint8_t> HeldRoom() noexcept;
  std::size_t HoldPathData(std::string_view piece, bool ofInput) noexcept;
  void DropHeld() noexcept;
  // These handle the start of a `style` attribute, a piece of its text, and
  // each declaration.
  void BeginStyle() noexcept;
  void TakeStyle(std::string_view piece) noexcept;
  void SetDeclaration(const SvgDeclaration& declaration) noexcept;
  // Sets a property from an attribute, a rule, or, with `fromStyle`, a `style`
  // attribute, unless a declaration with higher precedence has set it.
  void SetProperty(Property property, std::string_view value, bool fromStyle, bool important) noexcept;
  // These set a property of a gradient's stop, of any other element, and of a
  // stroke. Each returns false, and leaves the property unchanged, if the value
  // is not valid. With `restore`, they restore the value from before the
  // `style` attribute. `bit` is the property's bit in `effects_`.
  [[nodiscard]] bool SetStopProperty(Property property, std::string_view value, bool restore) noexcept;
  [[nodiscard]] bool SetElementProperty(Property property, std::string_view value, std::uint32_t bit,
                                        bool restore) noexcept;
  [[nodiscard]] bool SetStrokeProperty(Property property, std::string_view value, bool inherit,
                                       const Level& parent) noexcept;
  // Returns whether a value in a style sheet is valid. To find out, it sets the
  // property of the current element. Call it only while the renderer reads a
  // sheet, when no tag is open, because the next tag resets every property.
  bool IsValid(Property property, std::string_view value) noexcept;
  // Returns the names of the properties for the current element's position and
  // size, separated by single spaces. The renderer applies them only as
  // attributes.
  std::string_view GeometryProperties() const noexcept;
  void SetLength(std::string_view value) noexcept;

  // OpenRoot() places the file's first `svg`, and OpenInnerSvg() places a
  // nested `svg`. Each returns whether the renderer should draw the contents.
  bool OpenRoot() noexcept;
  bool OpenInnerSvg() noexcept;
  // Returns whether the current shape has a visible fill, with its gray and its
  // opacity.
  bool Shows(std::uint8_t& gray, std::uint8_t& alpha) const noexcept;
  // Sets the clip box of a nested `svg` in `pending_`.
  void BoxIn(const SvgBox& space) noexcept;
  // Returns the matrix from the current element's coordinates to pixels.
  Matrix ElementMatrix() noexcept;
  // Fills or strokes the current shape, or begins to. Returns whether it did
  // any work.
  bool DrawShape() noexcept;
  // Returns whether the current shape has a visible stroke, with its paint.
  bool StrokeShows(Filling& filling) const noexcept;
  // To draw an outline, call BeginOutline() for its fill or BeginStroke() for
  // its stroke, pass the outline to OutlineSink(), and call FillOutline(). If
  // the outline came as path data, call EndOutline() before FillOutline().
  // Drain() reads some of the held path data.
  PathSink& OutlineSink() noexcept;
  void BeginOutline(const Matrix& matrix) noexcept;
  void BeginStroke(const Matrix& matrix, const StrokeStyle& style) noexcept;
  void StartReading() noexcept;
  void EndOutline() noexcept;
  void FillOutline(bool shown, const Filling& filling) noexcept;
  void Paint(bool shown, const Filling& filling) noexcept;
  void Drain() noexcept;
  // StrokeLater() saves a shape's stroke for the next call of Step(), which
  // draws it with StrokeNext().
  void StrokeLater(bool stroked, const Filling& stroke) noexcept;
  void StrokeNext() noexcept;
  // Adds the current outline's new commands and lines to the report.
  void Tally() noexcept;
  // HasOutline() returns whether the current `rect`, `circle`, `ellipse`, or
  // `line` has a size that SVG draws. The other functions pass the shape's
  // outline to OutlineSink().
  bool HasOutline() const noexcept;
  void Outline() noexcept;
  void OutlineRect() noexcept;
  void OutlineEllipse(Fixed middleX, Fixed middleY, Fixed radiusX, Fixed radiusY) noexcept;
  // Returns a length of the current element, or `otherwise` if the element does
  // not specify it.
  Fixed LengthAt(Slot slot, Fixed otherwise) const noexcept;
  // Returns the radii of an `ellipse`, or of a `rect`'s corners before the size
  // of the `rect` limits them. Neither is negative.
  Point Radii() const noexcept;

  SvgTagReader tags_;
  Canvas* canvas_ = nullptr;
  Steps* steps_ = nullptr;
  Nowhere nowhere_;
  PathFlattener flattener_;
  SvgPathReader reader_;
  GrayRamp ramp_;      // The gradient of the shape that the renderer is filling.
  Gradient gradient_;  // The gradient that the renderer is reading.
  Fixed width_ = 0;
  Fixed height_ = 0;
  Fixed tolerance_ = kDefaultTolerance;
  Matrix place_;        // From the fitted picture to the strips' pixels (PlaceOn()).
  Fixed thinnest_ = 0;  // The minimum stroke width, in pixels (SetThinnestStroke()).
  SvgStatus status_ = SvgStatus::kOk;
  bool rootSeen_ = false;
  SvgReport report_;
  SvgSizeReader size_;

  // `levels_[0]` is the initial state, and each open group has the next level.
  // `depth_` is the number of open groups.
  std::array<Level, kDeepest + 1> levels_{};
  std::uint32_t depth_ = 0;
  std::uint32_t skipping_ = 0;  // The number of open elements whose contents the renderer skips.

  // The caller's memory for definitions. The kept bytes of `defs` grow from its
  // start, and the records (Kept) from its end.
  std::span<std::uint8_t> block_;
  std::uint32_t keptBytes_ = 0;
  std::uint32_t recordBytes_ = 0;
  std::uint32_t records_ = 0;
  std::uint32_t rules_ = 0;
  // The offset in the file of the next byte to keep, minus that byte's position
  // among the kept bytes.
  std::uint32_t keepingFrom_ = 0;
  bool keeping_ = false;        // Whether the renderer keeps the bytes that it reads.
  bool keepingHidden_ = false;  // Whether the renderer keeps the contents of a hidden element, not of `defs`.
  bool blockFull_ = false;
  std::array<OpenId, kDeepestNamed> openIds_{};
  std::uint32_t openIdCount_ = 0;
  // The kept elements that the renderer is drawing, each inside the previous
  // element.
  std::array<Reuse, kDeepestUse> reuses_{};
  std::uint32_t reusing_ = 0;

  // The current style sheet and rule. `rule_` has the format of a kept rule:
  //
  // - the number of selectors in one byte, and for each selector its kind (0
  //   for a class, 1 for an element), the length of its name, and the name;
  // - the number of declarations in one byte, and for each declaration its
  //   Property, the length of its value, and the value.
  //
  // kImportant in the property's byte marks a declaration with "!important".
  // Property::kNone marks a declaration that the renderer only reports. Its
  // value is the name of a property from GeometryProperties(), or is empty if
  // the declaration's value was not valid.
  static constexpr std::uint8_t kImportant = 0x80;
  static_assert(kProperties <= kImportant);
  SvgSheetReader sheet_;
  std::array<std::uint8_t, kLongestRule> rule_{};
  std::uint32_t ruleSize_ = 0;
  std::uint32_t settingsAt_ = 0;     // The position of the number of declarations, or zero before the first.
  std::uint32_t sheetSkipping_ = 0;  // The value of `skipping_` inside the sheet.
  bool openingSheet_ = false;
  bool inSheet_ = false;
  bool shapeSeen_ = false;
  bool stopSeen_ = false;
  bool currentStopSeen_ = false;   // Whether a stop has used currentColor.
  bool ruleMayStyleStop_ = false;  // Whether a selector of the rule is a class or `stop`.
  bool ruleTooLong_ = false;

  // The state of `gradient_`, and its current stop.
  std::uint32_t gradientSkipping_ = 0;  // The value of `skipping_` inside the gradient.
  PaintElement paintElement_ = PaintElement::kNone;
  PaintSlot paintSlot_ = PaintSlot::kName;
  bool building_ = false;
  std::uint16_t stopOffset_ = 0;
  struct StopStyle {
    std::uint8_t gray = 0;
    std::uint8_t alpha = 255;
    std::uint8_t opacity = 255;
    // Whether `stop-color` is currentColor, and the stop's `color`.
    bool isCurrent = false;
    std::uint8_t color = 0;
    std::uint8_t colorAlpha = 255;
  };
  StopStyle stopStyle_;

  // The current element, whose tag the renderer is reading.
  Element element_ = Element::kIgnored;
  Level pending_;
  SvgFit fit_;
  SvgBox box_;
  Matrix own_;  // The element's `transform`.
  bool hasBox_ = false;
  bool hasTransform_ = false;
  bool unreadable_ = false;  // Whether the `transform` is too long to hold, so the renderer leaves the element out.
  bool lateTransform_ = false;
  bool isInnerSvg_ = false;
  bool isDefs_ = false;
  bool neverDrawn_ = false;  // Whether the renderer never draws the element, even for a `use`.
  // The `id` of an element in `defs`: its position among the kept bytes, its
  // length, and whether it is written without entities.
  bool hasId_ = false;
  bool idPlain_ = true;
  std::uint32_t idAt_ = 0;
  std::uint32_t idLength_ = 0;
  std::uint32_t tagAt_ = 0;  // The position of the element among the kept bytes.
  // The `id` that a `use` refers to.
  std::array<char, kLongestId> wanted_{};
  std::uint32_t wantedSize_ = 0;
  bool hasWanted_ = false;
  // The element's name and classes, for the style sheet's rules, and the name
  // of the gradient that its `fill` refers to.
  std::array<char, 32> elementName_{};
  std::uint8_t elementNameSize_ = 0;
  std::array<char, kLongestClasses + 1> classes_{};  // With room for the space after the last name.
  std::uint8_t classesSize_ = 0;
  std::array<char, kLongestId> fillName_{};
  std::uint8_t fillNameSize_ = 0;
  // Whether a `use` refers to the current element. The width and the height of
  // the `use`, if it has them, then replace those of an `svg` or a `symbol`.
  bool firstOfUse_ = false;
  bool isSymbol_ = false;  // Whether the element is a `symbol`, which the renderer draws as an `svg`.
  bool useHasWidth_ = false;
  bool useHasHeight_ = false;
  Fixed useWidth_ = 0;
  Fixed useHeight_ = 0;
  // The unsupported properties that change the element, as PropertyBit()s. The
  // renderer reports them when the tag ends and the winning values are known.
  std::uint32_t effects_ = 0;
  // The values from before the `style` attribute. "revert-layer" in that
  // attribute restores a property from here.
  struct BeforeStyle {
    Level level;
    StopStyle stop;
    std::array<char, kLongestId> fillName{};
    std::uint8_t fillNameSize = 0;
    std::uint32_t effects = 0;
  };
  BeforeStyle beforeStyle_;
  std::uint32_t fromStyle_ = 0;       // A bit for each Property that `style` has set.
  std::uint32_t importantStyle_ = 0;  // A bit for each Property that `style` has set with "!important".
  std::uint16_t lengthsSet_ = 0;      // A bit for each Slot that the element specifies.
  static_assert(kProperties <= std::numeric_limits<decltype(fromStyle_)>::digits);
  static_assert(kSlots <= std::numeric_limits<decltype(lengthsSet_)>::digits);
  std::array<Fixed, kSlots> lengths_{};

  // The current attribute.
  Attribute attribute_ = Attribute::kIgnored;
  Property property_ = Property::kNone;
  Slot slot_ = kX;
  bool valueTooLong_ = false;
  std::uint16_t valueSize_ = 0;
  SvgDeclarationReader::Room value_{};  // The attribute's value, or the value of a declaration in `style`.
  SvgDeclarationReader style_;          // The declarations of a `style` attribute.

  // The current outline. The renderer holds its path data until the tag ends,
  // and then reads a few commands per call (`draining_`). It reads data that is
  // too long to hold as the data arrives (`streaming_`), with the transform
  // that the tag has specified by then.
  //
  // Data too long for `held_` moves to the free part of `block_`
  // (`heldInBlock_`). That is safe because the renderer uses that part only
  // when it reads tags that draw nothing, and it reads no further tag before it
  // has drawn the shape.
  std::array<std::uint8_t, kHeldPathData + kHeldSpare> held_{};
  std::uint32_t heldSize_ = 0;
  std::uint32_t heldAt_ = 0;
  bool heldInBlock_ = false;
  bool hasPathData_ = false;
  bool streaming_ = false;
  bool draining_ = false;
  bool outlineBad_ = false;     // Whether the renderer has dropped the outline, and ignores the rest of its data.
  bool closesOutline_ = false;  // Whether the outline is a polygon, which the renderer closes at its end.
  Filling drain_;               // The paint for the held data that the renderer is reading.
  // The current stroke. `flattener_` has no matrix while the renderer strokes,
  // and passes its lines to `stroker_`, which passes the stroke's outline to
  // `strokeOut_`, which has the matrix. `strokeFilling_` and `strokeMatrix_`
  // are for a stroke that waits for the next call (`strokeNext_`).
  // `streamStyle_` is the style with which the renderer began to stroke
  // streamed data. If the style has changed by the end of the tag, the renderer
  // drops the stroke.
  Stroker stroker_;
  PathFlattener strokeOut_;
  bool stroking_ = false;
  bool strokeNext_ = false;
  bool widening_ = false;  // Whether the renderer has widened the current stroke to the minimum width.
  Filling strokeFilling_;
  Matrix strokeMatrix_;
  StrokeStyle streamStyle_;
  // The commands and lines of the current outline that are in the report.
  std::uint32_t talliedCommands_ = 0;
  std::uint32_t talliedLines_ = 0;
};

}  // namespace bn::draw
