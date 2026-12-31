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

// How reading an SVG file ended.
enum class SvgStatus : std::uint8_t {
  kOk = 0,
  kNotSvg,     // Its first element is not `svg`, or it has none.
  kMalformed,  // Its tags contain an error. The renderer has drawn what came before it.
  kTruncated,  // It ended with elements still open. The renderer has drawn all there was of it, if the caller called
               // SvgRenderer::Step() for as long as SvgRenderer::Pending().
};

// The name of a status, for diagnostics: "ok", "not svg", "malformed",
// "truncated".
const char* SvgStatusName(SvgStatus status) noexcept;

// What a file contained that the renderer did not draw, or did not draw as
// written. A report has one bit for each.
enum class SvgLeftOut : std::uint32_t {
  kText = 1U << 0U,             // `text`: not drawn.
  kImage = 1U << 1U,            // `image`: not drawn.
  kUse = 1U << 2U,              // A `use` of something that the renderer has not kept before it: not drawn.
  kStyleSheet = 1U << 3U,       // Style sheet content that the sheet reader does not support (see SvgSheetReader), or a
                                // sheet that comes after an element it would style: the renderer ignores that content.
  kStroke = 1U << 4U,           // A stroke not drawn as written: one painted with a gradient or a pattern (the renderer
                                // draws its fallback, or nothing); the stroke or the fill of a shape whose path data is
                                // too long to hold (see SvgRenderer); or dashes beyond Stroker::kMostDashesPerOutline
                                // in one outline (the rest of the outline is solid).
  kPaintServer = 1U << 5U,      // A paint that refers to something other than an earlier linear gradient, such as a
                                // pattern: the renderer draws its fallback, or nothing. Or a gradient whose `href`
                                // refers to one that the renderer did not find, and inherits nothing from it. Or a
                                // gradient's stops beyond kMostStops, which the renderer leaves out.
  kClip = 1U << 6U,             // `clip-path`: the renderer draws what it would have clipped.
  kMask = 1U << 7U,             // `mask`: skipped.
  kFilter = 1U << 8U,           // `filter`: skipped.
  kMarker = 1U << 9U,           // A marker at the corners of an outline: not drawn.
  kForeign = 1U << 10U,         // `foreignObject`: not drawn.
  kAnimation = 1U << 11U,       // Animation, or a script: skipped.
  kUnknownElement = 1U << 12U,  // An element that SVG does not define: neither it nor its contents are drawn.
  kTooDeep = 1U << 13U,         // Elements nested deeper than kDeepest: not drawn.
  kLateTransform = 1U << 14U,   // A transform written after path data too long to hold: that shape is not drawn.
  kBadValue = 1U << 15U,        // An attribute that could not be parsed, or is too long to be a valid value; or a
                                // declaration of a style sheet that could not, in a rule for an element drawn. Or more
                                // classes on an element than kLongestClasses holds, in a file with a style sheet.
  kBadPath = 1U << 16U,         // Path data with an error: drawn up to the error.
  kHeldNumber = 1U << 17U,      // A number too large, clamped to the largest that fits. Or an `svg` whose contents
                                // need a scale or a position too large to fit them to its box: not drawn.
  kGroupOpacity = 1U << 18U,    // `opacity` on a group: applied to each shape in it separately, which changes the
                                // result where they overlap.
  kViewportClip = 1U << 19U,    // A nested `svg` rotated by other than a multiple of a quarter turn, or skewed: drawn
                                // without clipping to its edges.
  kSwitch = 1U << 20U,          // `switch`: every child is drawn, not only the first that suits.
  kUnknownEntity = 1U << 21U,   // An entity that the file declares for itself: expanded to nothing.
  kNoRoom = 1U << 22U,          // More in `defs` than there was room to keep: a `use` of the rest is not drawn. Or
                                // named elements among what the renderer keeps, nested deeper than kDeepestNamed.
  kUseLimit = 1U << 23U,        // More bytes drawn again by `use` than kMostReused, or `use` nested deeper than
                                // kDeepestUse.
  kProperty = 1U << 24U,        // A property that the renderer does not apply, with a value that changes the drawing:
                                // `transform`, or an element's position or size, set in `style` or a style sheet and
                                // not as an attribute; `vector-effect`; or a `paint-order` that puts the stroke first.
};

// The meaning of one bit of a report, in a few words: "text", "a stroke".
const char* SvgLeftOutName(SvgLeftOut what) noexcept;

// What the renderer did with a file.
struct SvgReport {
  std::uint32_t leftOut = 0;    // A bit of SvgLeftOut for each kind of content found.
  std::uint32_t elements = 0;   // Elements read, counting a used element again each time it is used.
  std::uint32_t shapes = 0;     // Shapes filled,
  std::uint32_t strokes = 0;    // and stroked,
  std::uint32_t widened = 0;    // and how many of those strokes were widened to the minimum width.
  std::uint32_t commands = 0;   // Commands in their outlines,
  std::uint32_t lines = 0;      // and the lines those produced.
  std::uint32_t deepest = 0;    // The most groups open at once.
  std::uint32_t kept = 0;       // Bytes of `defs`, and of hidden elements, kept,
  std::uint32_t reused = 0;     // and bytes of them read again, for `use`.
  std::uint32_t rules = 0;      // Rules of style sheets kept,
  std::uint32_t gradients = 0;  // and linear gradients.
  std::uint32_t looked = 0;     // Searches of the kept records, at most three per call.

  bool Has(SvgLeftOut what) const noexcept { return (leftOut & std::to_underlying(what)) != 0; }
};

// Draws an SVG file into a strip of a picture.
//
// The caller passes it the file's bytes, one piece at a time, and a Filler set
// up for the strip. The renderer reads the file once from start to end for each
// strip, and keeps none of it from one strip to the next. The memory it uses is
// this object, whatever the file's size, and the memory that the caller
// provides for the file's definitions (below). The renderer passes a file's
// longest attribute, the outline of an engraving of megabytes, straight through
// as it reads it.
//
// What it draws, and how:
//
// - The renderer fits the whole drawing to the picture: its `viewBox`, placed
//   as `preserveAspectRatio` specifies, or, with no view box, its width and
//   height stretched to the picture's. It draws nothing outside the picture,
//   whatever the drawing's `overflow` specifies, unless PlaceOn() turns the
//   picture by other than a multiple of a quarter turn.
// - `svg`, `g`, `a` and `switch` are groups: each has a `transform`, and paint
//   that its contents inherit unless they set their own. A nested `svg` has its
//   own position, size and view box, and the renderer clips its contents to its
//   edges unless its `overflow` is "visible" or "auto". A pixel that an edge
//   crosses keeps the fraction of its coverage that lies inside. For that, the
//   edges must lie along rows and columns of pixels: the renderer draws all of
//   an `svg` that a transform has rotated by other than a multiple of a quarter
//   turn, or skewed, and reports it.
// - `use` draws again an element that `defs` or a hidden element holds: see
//   below.
// - `path`, `rect` (with rounded corners), `circle`, `ellipse`, `polygon` and
//   `polyline` are shapes, filled as `fill`, `fill-rule`, `fill-opacity` and
//   `opacity` specify, each written as an attribute, in `style`, or in a rule
//   of the file's style sheet. The renderer draws a color as a gray. It reads
//   `style` as CSS reads a list of declarations: a property's name in letters
//   of either case, ignoring comments outside quoted strings.
// - It applies a `transform`, and a shape's position and size, only where they
//   are attributes. CSS can also set those, in `style` or in a rule: the
//   renderer reports that and does not apply it.
// - The renderer parses a style sheet, a `<style>` element, as SvgSheetReader
//   does: rules whose selectors are classes and element names. A rule overrides
//   an attribute, and `style` overrides a rule. Between rules, a class
//   overrides an element name, and a later rule overrides an earlier one. A
//   declaration with "!important", in a rule or in `style`, overrides every one
//   without it, and between two that have it the same order applies. In a
//   presentation attribute "!important" makes the value invalid. A
//   declaration in `style` or in a rule with an invalid value leaves whatever
//   else sets the property in effect. The renderer reports the value. An
//   unreadable list of dashes is the exception and makes the stroke solid.
//   "initial" stands for a property's initial value, "unset" for its parent's
//   value if SVG inherits the property and for its initial value otherwise,
//   and "revert" for the value it has where the file styles nothing. In
//   `style`, "revert-layer" undoes earlier declarations of that property in the
//   attribute, leaving the rule or presentation attribute in effect.
//   A rule styles what comes after the sheet in the file, which the renderer
//   reads once from its start for each strip. The renderer reports a sheet
//   that comes after a shape, or after a gradient's stop that one of its rules
//   could style.
// - A fill can be a linear gradient, `fill="url(#name)"`, which the renderer
//   draws as one: a gray for each pixel from where the pixel lies along the
//   gradient, as SVG specifies except in one respect. Over a shape's bounding
//   box (`gradientUnits="objectBoundingBox"`, the default unless the gradient
//   specifies otherwise), the box is the one around the outline's points and
//   its curves' control points, which can be a little larger than the curve. A
//   gradient inherits what it does not specify from the gradient that its
//   `href` refers to, linear or radial, and through it from any that one refers
//   to. It can be anywhere in the file before the shape it fills, and so can
//   those, except that only one of them may come after the one that refers to
//   it.
//   A stop's `stop-color` and `stop-opacity` are written as a shape's paint
//   is: as attributes, in `style`, or in a rule that selects the stop by its
//   class or by its name. A `stop-color` of "currentColor" is the stop's own
//   `color`, or else the `color` of the innermost group being drawn where the
//   gradient is written: the renderer does not read a `color` that the
//   `linearGradient` element or `defs` sets.
// - The renderer strokes shapes, and `line`, as Stroker strokes an outline: as
//   `stroke`, `stroke-width`, `stroke-opacity`, `stroke-linejoin`,
//   `stroke-linecap`, `stroke-miterlimit`, `stroke-dasharray` and
//   `stroke-dashoffset` specify, in the shape's own coordinates. It draws the
//   stroke over the fill. It does not draw a stroke painted with a gradient. It
//   draws no stroke thinner than SetThinnestStroke() specifies.
// - `display` and `visibility` hide elements. With display:contents the
//   renderer hides a shape or the outer svg. For a group, nested svg or use,
//   it draws the children without placing, clipping or fading the container.
// - The renderer skips everything else, and Report() lists what there was: see
//   SvgLeftOut. A drawing with text or pictures in it comes out without them.
//
// Attributes may come in any order. The renderer holds a shape's path data until
// the tag ends, and reads it once for the fill and again for the stroke. It
// holds kHeldPathData bytes itself, and longer data in the memory for
// definitions, in what the file has left free there. It draws data too long for
// that too as it arrives, with what the tag has specified by then and with what
// the style sheet's rules set for the element's name and for the classes that
// the tag has specified by then, and so:
//
// - If a transform follows the data in the same tag, the renderer leaves the
//   shape out and reports it.
// - The renderer either fills or strokes the data. It strokes the data if by
//   then the shape has a stroke and no fill. If the shape's stroke then
//   changes, by its own tag or by a rule for a class that the tag specifies
//   after the data, the renderer leaves the stroke out. Otherwise it fills
//   the data, and leaves out any stroke that the shape turns out to have. It
//   reports either case.
//
// The renderer must keep what a file defines in one place and uses in another
// until it is used, and that is the only memory here whose size the file
// determines. So the caller provides that memory (KeepDefinitionsIn()) for what
// `defs` holds, the rules of the style sheet, and the gradients. The renderer
// copies the tags inside `defs` into it as the bytes go by, exactly as written,
// with a record of where each element that has an `id` begins. It leaves out
// what it never reads again: the text between the tags, a style sheet's
// included, and the values of all attributes but `id` on an element that it
// does not draw, such as an `image` or a gradient. The renderer fills the
// memory in the order of the file, whatever pieces the file comes in, so what
// fits is the same however the file is divided into pieces. A `use` then reads
// its element again from that copy, as if the element stood where the `use`
// does: translated by the `use`'s `x` and `y` and then transformed by its
// `transform`, and painted with the `use`'s paint wherever the element does not
// specify its own. The renderer draws a `symbol` only this way, and as it draws
// an `svg`: it fits the symbol's view box to the width and height that the
// `use` specifies, as it does for a used `svg`, and clips the symbol to that
// size. The symbol instance always has display:inline.
//
// A `use` can also refer to an element inside a group that `display` hides, so
// the renderer keeps what such a group contains in the same way, until a share
// of the memory is in use (kHiddenShare). A `use` of an element that its own
// `display` hides draws nothing.
//
// Three limits, each reported and none a failure. A `use` can refer only to an
// element inside `defs` or a hidden group that comes before the `use`, by "#"
// and the element's `id`, written with no entity in it. The renderer does not
// keep what does not fit in the memory provided, nor an element with an `id`
// nested inside more than kDeepestNamed others that have one. And the renderer
// reads no more than kMostReused bytes again in one pass, and follows one `use`
// inside another no deeper than kDeepestUse, so that a small file cannot demand
// endless work through elements that use elements.
//
// Step() does a bounded amount of work, so that the caller can do other things
// between calls. At most, it reads kTokensPerStep tokens from the file's tags
// or from kept definitions, passes the current outline kMostCommandsPerStep
// commands, and fills one shape or one stroke. (Stroker bounds what each line
// of a stroked outline becomes, and bounds a stroke's dashes for each outline.)
// It reads no more than kReusedPerStep bytes of kept definitions, and no more
// than kHeldPathData bytes of path data that it holds. It searches the kept
// records at most three times, and each search covers no more records than the
// memory provided has room for. It searches once to find what a gradient's
// `href` refers to, once to style a gradient's stop, and twice to style an
// element and find the gradient it is filled with. A third search finds the
// element that a `use` refers to, which it styles and fills as any element. For
// a shape, the third finds what its gradient's `href` refers to, where that
// comes after the gradient. The call that begins to draw path data too long to
// hold searches once, to style the shape. It parses a piece of a style sheet's
// text in the call that the piece arrives in.
//
// The renderer does not trust the file. Whatever its bytes, rendering ends in a
// status and a report. Used by one task. The object is 8,760 bytes on the
// device. Half of it is the state that each open group passes on, 124 bytes per
// group, of which the stroke style is 52. A thirteenth is the reading of a style
// sheet. A seventeenth each is the stroking, the path data it holds, and the
// reading of a gradient and the ramp a shape is filled with from it. A twentieth
// is the tag readers for elements being used again.
class SvgRenderer {
 public:
  // The most groups that can be open at once. The renderer skips one more,
  // with everything inside it, and reports it.
  static constexpr std::size_t kDeepest = 32;
  // A sixteenth of a pixel: how far a line may lie from its curve. Finer than
  // the flattener's default, because the edges here are antialiased: a line
  // a quarter of a pixel off changes a pixel by up to a quarter.
  static constexpr Fixed kDefaultTolerance = 256;
  // The bytes of path data that the renderer can hold in this object, and the
  // most held path data that one call reads. Longer data waits in the memory
  // for definitions, in what they leave free.
  static constexpr std::size_t kHeldPathData = 512;
  // The room for held path data that only the text of an entity may use. That
  // text is a few bytes, and cannot be given back to the tag reader.
  static constexpr std::size_t kHeldSpare = 16;
  static constexpr std::uint32_t kTokensPerStep = 16;
  // How many commands of an outline's data one call requests from the path
  // reader. And the most commands one call can pass an outline: those, one more
  // (the path reader's own allowance), and two that the end of a tag can
  // complete: the last of a polygon's points and its close.
  static constexpr std::uint32_t kCommandsPerStep = 16;
  static constexpr std::uint32_t kMostCommandsPerStep = kCommandsPerStep + 3;
  // The most lines one call can pass the canvas. Each command becomes at most
  // kMostLinesPerArc lines. If the outline is stroked, each of those becomes
  // Stroker's kMostLinesPerLine, a command can end a part of the outline, and
  // every dash the outline may have can begin and end in the one call.
  static constexpr std::uint64_t kMostLinesPerStep =
      (std::uint64_t{kMostCommandsPerStep} *
       ((std::uint64_t{PathFlattener::kMostLinesPerArc} * Stroker::kMostLinesPerLine) + Stroker::kMostLinesPerEnd)) +
      (std::uint64_t{Stroker::kMostDashesPerOutline} * (Stroker::kMostLinesPerLine + Stroker::kMostLinesPerEnd));
  // The most bytes of definitions that the renderer reads again in one pass, in
  // total: a megabyte, which is twelve times the most that any drawing in the
  // books reads. And how deep one `use` may be inside what another draws.
  static constexpr std::uint32_t kMostReused = 1048576;
  static constexpr std::size_t kDeepestUse = 4;
  // The longest `id` a `use` can name.
  static constexpr std::size_t kLongestId = 64;
  // How many elements with an `id` can be open at once in `defs`, one inside
  // another. The renderer does not keep an element nested inside more than
  // that as something to use, though it keeps the elements it is inside.
  static constexpr std::size_t kDeepestNamed = 8;
  // The most bytes of kept definitions that one call reads.
  static constexpr std::size_t kReusedPerStep = 1024;
  // The most memory for definitions that the renderer uses: it stores
  // positions in that memory as four-byte numbers.
  static constexpr std::size_t kMostKept = 16777216;
  // What is inside an element that its `display` hides may bring the memory in
  // use for definitions up to one part in this many, and no more. A `use` can
  // draw it, but few drawings do, and a hidden layer of a drawing can be larger
  // than the memory: `defs`, style sheets and gradients need the rest.
  static constexpr std::size_t kHiddenShare = 4;
  // The cost of keeping one element with an `id`, in addition to its own
  // bytes. A rule of a style sheet and a gradient cost that too, plus the
  // bytes of their data.
  static constexpr std::size_t kBytesPerDefinition = 8;
  // The most stops of a gradient that the renderer keeps: it leaves out the
  // rest, and reports them. A gradient in the books has at most five.
  static constexpr std::size_t kMostStops = GrayRamp::kMostStops;
  // The most bytes of an element's `class` that the renderer examines (it
  // ignores and reports a name that ends beyond them), and the most that one
  // rule of a style sheet keeps of its selectors and its declarations. The
  // renderer leaves out and reports a rule that needs more.
  static constexpr std::size_t kLongestClasses = 64;
  static constexpr std::size_t kLongestRule = 256;
  // How many times one call can search the kept records: for an element that a
  // style sheet's rules may style and that is filled with a gradient, once for
  // each of those, and once more for the element that a `use` refers to or for
  // the later gradient that a shape's gradient inherits from.
  static constexpr std::uint32_t kMostLooksPerStep = 3;

  struct Steps;

  SvgRenderer() noexcept;
  ~SvgRenderer() = default;
  // It holds pointers into itself, so it cannot be copied.
  SvgRenderer(const SvgRenderer&) = delete;
  SvgRenderer& operator=(const SvgRenderer&) = delete;

  // Provides memory to keep definitions in: what a file's `defs` holds, for
  // `use` to draw. The memory belongs to the caller, and must last as long as
  // the renderer is used. Each pass starts it afresh. With none, or with too
  // little, the renderer does not draw what did not fit where it is used, and
  // reports it. A drawing's `defs` use at most the length of their contents, up
  // to the end of the tag that closes them, plus kBytesPerDefinition for each
  // element in them that has an `id`. What definitions leave free holds a
  // shape's path data while the renderer reads its tag and draws it. The
  // renderer uses no more than kMostKept bytes of the memory. The caller
  // provides it before a pass begins, never in the middle of one.
  void KeepDefinitionsIn(std::span<std::uint8_t> block) noexcept {
    block_ = block.first(std::min(block.size(), kMostKept));
    keptBytes_ = 0;
    recordBytes_ = 0;
    records_ = 0;
    rules_ = 0;
  }

  // Where the picture goes among the strip's pixels: the renderer fits the
  // drawing to `width` by `height` (Begin()), and then maps it through
  // `matrix`. That is how the caller draws a picture rotated into a panel's
  // rows, or moved to the middle of a page. The renderer clips a nested `svg`
  // to its edges if they still lie along rows and columns of pixels, as they do
  // after a quarter turn. Kept from one pass to the next; no transformation
  // until set.
  void PlaceOn(const Matrix& matrix) noexcept { place_ = matrix; }

  // The minimum stroke width, in pixels. The renderer draws a stroke that would
  // come out thinner than this, measured where its shape's matrix makes it
  // thinnest, at this width, and counts it in the report. A stroke far under a
  // pixel wide comes out a light gray, which a panel with few gray levels shows
  // as a broken line. Zero, the default, draws every stroke at its own width.
  // Kept from one pass to the next.
  void SetThinnestStroke(Fixed pixels) noexcept { thinnest_ = std::max<Fixed>(pixels, 0); }

  // Begins a pass over a file. The whole drawing is `width` by `height` pixels,
  // and the renderer draws it into `canvas`: a Filler draws the part of it in
  // its strip there, over what the strip holds, and a SpoolWriter keeps all of
  // it to draw later (draw/spool.h).
  //
  // With no canvas, the renderer draws nothing and reads no outline. The pass
  // finds the drawing's size, which is known as soon as the renderer has read
  // the first tag, and what a report can contain without drawing.
  // With steps supplied, call Continue() until it returns false after each
  // Step(), including the one that consumes the last byte. Each Continue()
  // handles at most one subdivision, line, dash boundary or filling.
  void Begin(Canvas* canvas, Fixed width, Fixed height, Fixed tolerance = kDefaultTolerance,
             Steps* steps = nullptr) noexcept;
  [[nodiscard]] bool Continue() noexcept;

  // Consumes bytes from the front of `bytes`, and returns how many it consumed:
  // the rest are for the next call. It may consume none and still have done
  // work, on path data it was holding or on an element that a `use` draws
  // again, so call it until the bytes are used up. Once the file has an error,
  // it consumes whatever it is given.
  [[nodiscard]] std::size_t Step(std::string_view bytes) noexcept;

  // Whether the bytes that the renderer has consumed leave work for another
  // call: an outline to read or stroke, or an element that a `use` draws again.
  // The next call of Step() does that work first, so this matters only at the
  // end of the file, which a file cut off right after a tag can reach with work
  // left. Before Finish(), call Step() with no bytes until this is false.
  bool Pending() const noexcept { return status_ == SvgStatus::kOk && (draining_ || strokeNext_ || reusing_ > 0); }

  // Signals that the file has ended. Discards any work that is Pending().
  SvgStatus Finish() noexcept;

  SvgStatus Status() const noexcept { return status_; }
  // How many bytes the tag reader had read when it found an error.
  std::uint32_t ErrorOffset() const noexcept { return tags_.ErrorOffset(); }
  const SvgSize& Size() const noexcept { return size_.Size(); }
  const SvgReport& Report() const noexcept { return report_; }

 private:
  enum class Element : std::uint8_t {
    kIgnored,  // Inside something skipped, or skipped itself.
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

  // What an attribute means for the element it is on.
  enum class Attribute : std::uint8_t {
    kIgnored,
    kPathData,  // `d`, or `points`.
    kStyle,
    kTransform,
    kViewBox,
    kFit,
    kLength,    // One of the lengths below: `slot_` records which.
    kProperty,  // A property that `style` could also set: `property_` records which.
    kId,        // `id`, of an element that the renderer is keeping.
    kHref,      // The element that a `use` refers to.
    kClass,     // `class`, for a style sheet's rules.
    kPaint,     // An attribute of a gradient or of one of its stops: `paintSlot_` records which.
  };

  // The attributes of a gradient, or of one of its stops.
  enum class PaintSlot : std::uint8_t { kName, kLink, kX1, kY1, kX2, kY2, kUnits, kTransform, kSpread, kOffset };
  // Which element of a gradient the renderer is reading.
  enum class PaintElement : std::uint8_t { kNone, kGradient, kStop };

  // The lengths an element can have, each in its slot in `lengths_`. A `line`'s
  // ends, `x1`, `y1`, `x2` and `y2`, use the slots of `x`, `y`, `width` and
  // `height`, since a percentage refers to the same dimension in both.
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
    kTransform,  // In CSS: the attribute is Attribute::kTransform.
    kVectorEffect,
    kPaintOrder,
  };
  static constexpr std::size_t kProperties = std::size_t{std::to_underlying(Property::kPaintOrder)} + 1;

  static constexpr std::uint32_t PropertyBit(Property property) noexcept {
    return std::uint32_t{1} << unsigned{std::to_underlying(property)};
  }

  enum class Display : std::uint8_t { kShown, kNone, kContents };

  // What an element passes on to its contents.
  struct Level {
    Matrix matrix;         // From its coordinates to pixels.
    Fixed viewWidth = 0;   // The reference for a percentage,
    Fixed viewHeight = 0;  // horizontally and vertically.
    SvgPaint fill;
    std::uint8_t color = 0;  // `color`, as a gray, and its opacity: what "currentColor" means.
    std::uint8_t colorAlpha = 255;
    std::uint8_t fillOpacity = 255;
    std::uint8_t opacity = 255;     // Every `opacity` from here outwards, multiplied together.
    std::uint8_t ownOpacity = 255;  // This element's factor alone, for an explicit `inherit`.
    bool evenOdd = false;
    bool hidden = false;  // `visibility`.
    SvgPaint stroke = {.kind = SvgPaint::Kind::kNone};
    std::uint8_t strokeOpacity = 255;
    StrokeStyle strokeStyle;
    bool overflows = true;  // `overflow` allows contents beyond the element's edges.
    // The contents are clipped to the edges of a box, in pixels: a nested
    // `svg` does that, and so does everything within it.
    bool boxed = false;
    Display display = Display::kShown;
    Point boxFrom;
    Point boxTo;
    // The gradient that `fill` refers to, if any: where its record ends in the
    // kept memory. Zero if there is none.
    std::uint32_t gradient = 0;
  };

  // What a shape is filled with, and what it is clipped to.
  struct Filling {
    FillRule rule = FillRule::kNonZero;
    std::uint8_t gray = 0;
    std::uint8_t alpha = 0;
    bool boxed = false;
    Point boxFrom;
    Point boxTo;
    // With a gradient: its record, and what the renderer lays it out by.
    std::uint32_t gradient = 0;
    Matrix matrix;
    Fixed viewWidth = 0;
    Fixed viewHeight = 0;
  };

  // A gradient as the renderer reads its tags, before it keeps it. The renderer
  // draws no radial gradient, and keeps one for the linear gradients that
  // inherit from it: it has no ends, and passes on those it inherits.
  struct Gradient {
    // x1, y1, x2 and y2: across the whole of the box, unless it specifies them.
    std::array<SvgLength, 4> ends = {
        SvgLength(), SvgLength(), {.value = 100 * kNumberOne, .unit = SvgUnit::kPercent}, SvgLength()};
    Matrix transform;
    std::array<std::uint16_t, kMostStops> offsets{};  // In 65,535ths of the gradient's length.
    std::array<std::uint8_t, kMostStops> grays{};
    std::array<std::uint8_t, kMostStops> alphas{};
    std::array<char, kLongestId> name{};
    std::array<char, kLongestId> link{};  // What its `href` refers to, until the renderer has found that.
    std::uint8_t nameSize = 0;
    std::uint8_t linkSize = 0;
    std::uint8_t stops = 0;
    // A bit for each of its ends, its units, transform and spread that it
    // specifies itself, or that one it inherits from does.
    std::uint8_t set = 0;
    bool radial = false;
    bool userSpace = false;
    GrayRamp::Spread spread = GrayRamp::Spread::kPad;
  };

  // A record in the kept memory, as its last eight bytes describe it: the
  // first four hold its kind in the top byte and a number in the rest, and
  // the second four hold another number. A definition is those eight bytes
  // and no more: where its element begins, and where its name is. A rule or a
  // gradient has that first number of bytes of data below them.
  enum class Record : std::uint8_t { kDefinition, kRule, kGradient, kRadialGradient };
  struct Kept {
    std::span<const std::uint8_t> said;
    std::uint32_t number = 0;
    std::uint32_t other = 0;
    std::uint32_t top = 0;     // Where the record ends, one past its last byte, which identifies it;
    std::uint32_t bottom = 0;  // and where it begins, which is where the record made after it ends.
    Record kind = Record::kDefinition;
  };

  // A kept element that a `use` is drawing again.
  struct Reuse {
    SvgTagReader reader;         // Reads it, from where it begins in the kept bytes.
    std::uint32_t at = 0;        // How far that reading has got.
    std::uint32_t open = 0;      // How many of its elements are open.
    std::uint32_t levels = 0;    // How many groups were open when it began,
    std::uint32_t skipping = 0;  // and how deep in skipped content the reading of the file itself was.
    bool over = false;           // It has ended, and waits until a reuse that it began has ended.
  };

  // An element in `defs` that has an `id` and is not closed yet: where it
  // begins among the kept bytes, and where its name begins.
  struct OpenId {
    std::uint32_t at = 0;
    std::uint32_t idAt = 0;
    std::uint32_t skipping = 0;  // How deep in `defs` it is.
  };

 public:
  // Extra memory only callers that pause within an outline need.
  struct Steps {
    PathFlattener::Steps path;
    Stroker::Progress stroke;
    Filling filling;
    bool fill = false;
    bool shown = false;
  };

 private:
  // Where lines go when nothing is being drawn.
  class Nowhere final : public LineSink {
   public:
    void MoveTo(Point /*to*/) noexcept override {}
    void LineTo(Point /*to*/) noexcept override {}
    void Close() noexcept override {}
  };

  void Note(SvgLeftOut what) noexcept { report_.leftOut |= std::to_underlying(what); }
  const Level& Parent() const noexcept { return levels_[depth_]; }

  static Property PropertyOf(std::string_view name) noexcept;
  // Whether `value` is a CSS keyword that stands for another value of any
  // property; and the value that one of them stands for, or `value` itself if
  // it is not "initial", "unset" or "revert".
  static bool IsCssWide(std::string_view value) noexcept;
  static std::string_view Resolved(Property property, std::string_view value, bool innerSvg) noexcept;

  // These handle what the tag reader reports, one item at a time.
  // TakeValue() returns how much of the piece it used, and Opened() whether it
  // drew a shape or began to.
  void Open(std::string_view name) noexcept;
  void BeginAttribute(std::string_view name) noexcept;
  std::size_t TakeValue(std::string_view piece, bool ofInput) noexcept;
  void EndAttribute() noexcept;
  bool Opened(bool empty) noexcept;
  bool OpenedElement(bool empty) noexcept;
  bool Close() noexcept;
  // Handles one item from the tags. `taken` is how many bytes the item was
  // read from, and Handle() reduces it if it gives some of them back.
  // Returns whether that is enough work for one call.
  bool Handle(SvgTagReader& reader, const SvgTagToken& token, std::size_t& taken) noexcept;

  // The kept definitions. BeginKeeping() starts at the contents of the element
  // whose tag has just ended: `defs`, or one that is `hidden`. Keep() copies
  // the bytes as they go by.
  // Define() records that an element whose name is written at `idAt` began at
  // `at` among them. Find() returns where the element with the name that a
  // `use` gave began.
  // FreeRoom() is the part of that memory that holds nothing yet.
  std::span<std::uint8_t> FreeRoom() const noexcept;
  void BeginKeeping(bool hidden) noexcept;
  void Keep(std::string_view bytes) noexcept;
  void Define(std::uint32_t at, std::uint32_t idAt) noexcept;
  bool Find(std::uint32_t& at) const noexcept;
  // Adds a record below the last one, if there is room. Returns whether it did.
  bool AddRecord(Record kind, std::uint32_t number, std::uint32_t other, std::span<const std::uint8_t> said) noexcept;
  // The record that ends at `top`: false if none does. The first record ends
  // at the memory's end, and each begins where the next one made ends, so
  // going down from there visits them in the order they were made.
  bool RecordAt(std::uint32_t top, Kept& kept) const noexcept;
  // Where the record of the linear gradient with this name ends, or zero. With
  // `orRadial`, a radial gradient can have the name too.
  std::uint32_t FindGradient(std::string_view name, bool orRadial) const noexcept;
  // Gives a gradient whose `href` names another what it does not specify
  // itself, if the renderer has kept the other. Searches the kept records once.
  void InheritFromLink(Gradient& gradient) noexcept;
  // Converts a gradient to a record's data, and back.
  static std::size_t Pack(const Gradient& gradient, std::span<std::uint8_t> said) noexcept;
  static bool Unpack(std::span<const std::uint8_t> said, Gradient& gradient) noexcept;
  // A `use`: begins drawing again the element it refers to. Then the drawing
  // itself, a few tokens per call, and its end.
  bool OpenUse(bool empty) noexcept;
  void ReuseSome() noexcept;
  void EndReuse() noexcept;

  // Whether the text of a token from inside `defs` is something that the
  // renderer never reads again, and so does not keep.
  bool IsNotReadAgain(const SvgTagToken& token) const noexcept;

  // A style sheet: its text, a piece at a time, and what it means for the
  // element whose tag is ending.
  void ReadSheet(std::string_view piece) noexcept;
  void EndRule() noexcept;
  void Style() noexcept;
  // A gradient, and each of its stops, as their tags end, and laying out a
  // gradient for a shape's pixels. Each returns whether it searched the kept
  // records.
  void SetPaint(std::string_view value) noexcept;
  void AddStop() noexcept;
  bool EndGradient() noexcept;
  bool Ramp(const Filling& filling) noexcept;
  // Records the name that a `fill` of `url(...)` refers to, if any.
  void TakeFillName(std::string_view value) noexcept;

  std::size_t TakePathData(std::string_view piece, bool ofInput) noexcept;
  // The memory that path data waits in, HoldPathData(), which copies as much of
  // a piece there as fits and returns how much that was, and DropHeld(), which
  // empties it.
  std::span<std::uint8_t> HeldRoom() noexcept;
  std::size_t HoldPathData(std::string_view piece, bool ofInput) noexcept;
  void DropHeld() noexcept;
  // `style`: its beginning, its text a piece at a time, and each declaration
  // in that text.
  void BeginStyle() noexcept;
  void TakeStyle(std::string_view piece) noexcept;
  void SetDeclaration(const SvgDeclaration& declaration) noexcept;
  // Sets a property to a value from an attribute, a rule or, with `fromStyle`,
  // from `style`, unless a declaration that overrides this one has set it.
  void SetProperty(Property property, std::string_view value, bool fromStyle, bool important) noexcept;
  // These set a property of a gradient's stop, of any other element, and of a
  // stroke. Each returns false if the value is not valid and has left the
  // property as it was, which the caller reports. With `restore`, they set it
  // to what it was before `style`. `bit` is the property's in `effects_`.
  [[nodiscard]] bool SetStopProperty(Property property, std::string_view value, bool restore) noexcept;
  [[nodiscard]] bool SetElementProperty(Property property, std::string_view value, std::uint32_t bit,
                                        bool restore) noexcept;
  [[nodiscard]] bool SetStrokeProperty(Property property, std::string_view value, bool inherit,
                                       const Level& parent) noexcept;
  // Whether a value in a style sheet is valid. It sets the property to find
  // out, so call it only while the renderer reads a sheet, when no element's
  // tag is open: the next tag sets every property anew.
  bool IsValid(Property property, std::string_view value) noexcept;
  // The properties that hold the current element's position and size, one space
  // between them. The renderer reads them only as attributes.
  std::string_view GeometryProperties() const noexcept;
  void SetLength(std::string_view value) noexcept;

  // Each returns whether the renderer should draw the element's contents.
  bool OpenRoot() noexcept;
  bool OpenInnerSvg() noexcept;
  // Whether the current shape shows: `gray` is then its fill's gray, and
  // `alpha` its opacity.
  bool Shows(std::uint8_t& gray, std::uint8_t& alpha) const noexcept;
  // Puts the box that a nested `svg` clips its contents to into `pending_`.
  void BoxIn(const SvgBox& space) noexcept;
  // From the current element's coordinates to pixels.
  Matrix ElementMatrix() noexcept;
  bool DrawShape() noexcept;
  // Whether the current shape has a stroke that shows, and what the stroke is
  // filled with.
  bool StrokeShows(Filling& filling) const noexcept;
  // An outline goes to the flattener between BeginOutline(), or BeginStroke()
  // for its stroke, and FillOutline(). For an outline that came as path data,
  // EndOutline() ends it first.
  PathSink& OutlineSink() noexcept;
  void BeginOutline(const Matrix& matrix) noexcept;
  void BeginStroke(const Matrix& matrix, const StrokeStyle& style) noexcept;
  void StartReading() noexcept;
  void EndOutline() noexcept;
  void FillOutline(bool shown, const Filling& filling) noexcept;
  void Paint(bool shown, const Filling& filling) noexcept;
  void Drain() noexcept;
  // The stroke of the shape whose fill the previous call filled: whether
  // there is one, and drawing it.
  void StrokeLater(bool stroked, const Filling& stroke) noexcept;
  void StrokeNext() noexcept;
  // Updates the report's counts with what the current outline has produced.
  void Tally() noexcept;
  // These pass the outline of a `rect`, `circle`, `ellipse` or `line`, from
  // its lengths, to the flattener. Each returns whether there was anything to
  // outline.
  bool HasOutline() const noexcept;
  void Outline() noexcept;
  void OutlineRect() noexcept;
  void OutlineEllipse(Fixed middleX, Fixed middleY, Fixed radiusX, Fixed radiusY) noexcept;
  Fixed LengthAt(Slot slot, Fixed otherwise) const noexcept;
  // The two radii of an `ellipse`, or of a `rect`'s corners before the size of
  // the `rect` limits them. Neither is less than zero.
  Point Radii() const noexcept;

  SvgTagReader tags_;
  Canvas* canvas_ = nullptr;
  Steps* steps_ = nullptr;
  Nowhere nowhere_;
  PathFlattener flattener_;
  SvgPathReader reader_;
  // The gray of each pixel of a shape filled with a gradient, computed as the
  // shape is filled; and a gradient being read.
  GrayRamp ramp_;
  Gradient gradient_;
  Fixed width_ = 0;
  Fixed height_ = 0;
  Fixed tolerance_ = kDefaultTolerance;
  Matrix place_;        // Where the fitted picture goes (PlaceOn()).
  Fixed thinnest_ = 0;  // The thinnest stroke, in pixels (SetThinnestStroke()).
  SvgStatus status_ = SvgStatus::kOk;
  bool rootSeen_ = false;
  SvgReport report_;
  SvgSizeReader size_;

  // levels_[0] is the state that a drawing starts from, and each open group
  // has the next. `depth_` is how many groups are open.
  std::array<Level, kDeepest + 1> levels_{};
  std::uint32_t depth_ = 0;
  std::uint32_t skipping_ = 0;  // How deep in skipped content; 0 if not in any.

  // What the renderer keeps of the file, in the caller's memory: the bytes of
  // `defs` from the memory's start, and from its end backwards a record of
  // each element among them that has an `id`, each rule of a style sheet and
  // each gradient (see Kept).
  std::span<std::uint8_t> block_;
  std::uint32_t keptBytes_ = 0;
  std::uint32_t recordBytes_ = 0;
  std::uint32_t records_ = 0;
  std::uint32_t rules_ = 0;
  std::uint32_t keepingFrom_ = 0;  // Where in the file the kept bytes would begin, had they all been in one run.
  bool keeping_ = false;           // Inside `defs`, or an element that `display` hides,
  bool keepingHidden_ = false;     // which is the second.
  bool blockFull_ = false;
  std::array<OpenId, kDeepestNamed> openIds_{};
  std::uint32_t openIdCount_ = 0;
  // The elements being drawn again, nested one inside another.
  std::array<Reuse, kDeepestUse> reuses_{};
  std::uint32_t reusing_ = 0;

  // A style sheet being read, and the current rule: its selectors, each a
  // byte for its kind and one for its length, then the name; then its
  // declarations, each a byte for the property and one for the length of the
  // value, then the value. The first byte is the number of selectors, and the
  // byte after them is the number of declarations. kImportant in a property's
  // byte marks a declaration with "!important". With Property::kNone the
  // declaration is one that the renderer only reports: its value is then the
  // name of a property that GeometryProperties() can return, or empty for a
  // declaration whose value is not valid.
  static constexpr std::uint8_t kImportant = 0x80;
  static_assert(kProperties <= kImportant);
  SvgSheetReader sheet_;
  std::array<std::uint8_t, kLongestRule> rule_{};
  std::uint32_t ruleSize_ = 0;
  std::uint32_t settingsAt_ = 0;     // Where the count of declarations is: zero until the first.
  std::uint32_t sheetSkipping_ = 0;  // How deep in skipped content its text is.
  bool openingSheet_ = false;
  bool inSheet_ = false;
  bool shapeSeen_ = false;
  bool stopSeen_ = false;
  bool currentStopSeen_ = false;   // A stop used currentColor before the sheet.
  bool ruleMayStyleStop_ = false;  // A selector names a class or the stop element.
  bool ruleTooLong_ = false;

  // A gradient being read (`gradient_`, above), and a stop of it.
  std::uint32_t gradientSkipping_ = 0;  // How deep in skipped content its stops are.
  PaintElement paintElement_ = PaintElement::kNone;
  PaintSlot paintSlot_ = PaintSlot::kName;
  bool building_ = false;
  std::uint16_t stopOffset_ = 0;
  struct StopStyle {
    std::uint8_t gray = 0;
    std::uint8_t alpha = 255;
    std::uint8_t opacity = 255;
    // Whether stop-color is currentColor, and the color it refers to.
    bool isCurrent = false;
    std::uint8_t color = 0;
    std::uint8_t colorAlpha = 255;
  };
  StopStyle stopStyle_;

  // The element whose tag is being read.
  Element element_ = Element::kIgnored;
  Level pending_;
  SvgFit fit_;
  SvgBox box_;
  Matrix own_;  // Its `transform`.
  bool hasBox_ = false;
  bool hasTransform_ = false;
  bool unreadable_ = false;  // Its `transform` is too long to hold: it is not drawn.
  bool lateTransform_ = false;
  bool isInnerSvg_ = false;
  bool isDefs_ = false;
  bool neverDrawn_ = false;  // In skipped content: not even where a `use` refers to it.
  // Its `id`, if it is in `defs`: where the `id` is written among the kept
  // bytes, how long it is, and whether it is written there exactly, with no
  // entity standing for any of it.
  bool hasId_ = false;
  bool idPlain_ = true;
  std::uint32_t idAt_ = 0;
  std::uint32_t idLength_ = 0;
  std::uint32_t tagAt_ = 0;  // Where the element begins among the kept bytes.
  // What a `use` refers to, and the size it specifies for what it draws.
  std::array<char, kLongestId> wanted_{};
  std::uint32_t wantedSize_ = 0;
  bool hasWanted_ = false;
  // Its name and its classes, for a style sheet, and the name its `fill` uses.
  std::array<char, 32> elementName_{};
  std::uint8_t elementNameSize_ = 0;
  std::array<char, kLongestClasses + 1> classes_{};  // With room for the space after the last.
  std::uint8_t classesSize_ = 0;
  std::array<char, kLongestId> fillName_{};
  std::uint8_t fillNameSize_ = 0;
  // The element being read is the one a `use` referred to. If it is an `svg`,
  // it takes its width and height from the `use`, where the `use` sets them.
  bool firstOfUse_ = false;
  bool isSymbol_ = false;  // It is a `symbol`, which the renderer reads as an `svg`.
  bool useHasWidth_ = false;
  bool useHasHeight_ = false;
  Fixed useWidth_ = 0;
  Fixed useHeight_ = 0;
  // Report unsupported effects only once the winning declarations are known.
  std::uint32_t effects_ = 0;
  // A later revert-layer in the same style attribute can undo any earlier
  // declaration. Keep the values from before it, never the declarations.
  struct BeforeStyle {
    Level level;
    StopStyle stop;
    std::array<char, kLongestId> fillName{};
    std::uint8_t fillNameSize = 0;
    std::uint32_t effects = 0;
  };
  BeforeStyle beforeStyle_;
  std::uint32_t fromStyle_ = 0;       // A bit for each Property that `style` has set,
  std::uint32_t importantStyle_ = 0;  // and for each of those that it set with "!important".
  std::uint16_t lengthsSet_ = 0;      // A bit for each Slot that was written.
  // Each of the two needs a wider type before its enum has more values than
  // the type has bits: the bit of a value past the last would be lost.
  static_assert(kProperties <= std::numeric_limits<decltype(fromStyle_)>::digits);
  static_assert(kSlots <= std::numeric_limits<decltype(lengthsSet_)>::digits);
  std::array<Fixed, kSlots> lengths_{};

  // The attribute being read.
  Attribute attribute_ = Attribute::kIgnored;
  Property property_ = Property::kNone;
  Slot slot_ = kX;
  bool valueTooLong_ = false;
  std::uint16_t valueSize_ = 0;
  SvgDeclarationReader::Room value_{};  // Within `style`, the value of a declaration.
  SvgDeclarationReader style_;          // The declarations of a `style` attribute.

  // The current outline. The renderer holds its data until its tag ends, if
  // it has room for it, and then reads it a few commands per call (draining).
  // If the data is too long to hold, the renderer reads it as it arrives
  // (streaming), with whatever transform it has read by then.
  // Data too long for `held_` moves to the free room between the kept bytes
  // and the records in `block_`. Nothing else uses that room while the renderer
  // holds data: it keeps bytes and adds records only as it reads tags that draw
  // nothing, and reads no tag before it has drawn the shape.
  std::array<std::uint8_t, kHeldPathData + kHeldSpare> held_{};
  std::uint32_t heldSize_ = 0;
  std::uint32_t heldAt_ = 0;
  bool heldInBlock_ = false;
  bool hasPathData_ = false;
  bool streaming_ = false;
  bool draining_ = false;
  bool outlineBad_ = false;     // The outline has been abandoned, and the rest of its data is not read.
  bool closesOutline_ = false;  // A polygon: its outline is closed when its points end.
  // The filling for an outline whose tag has ended, while the renderer is
  // still reading its data.
  Filling drain_;
  // A stroke: the current outline passes through the stroker. `flattener_` has
  // no matrix and passes its lines to `stroker_`, and the stroker passes what
  // it makes to `strokeOut_`, which has the matrix. A shape's stroke waits for
  // the call after its fill (`strokeNext_`), with its filling and matrix. An
  // outline stroked as its data arrives keeps the style it began with, to
  // check that the style has not changed.
  Stroker stroker_;
  PathFlattener strokeOut_;
  bool stroking_ = false;
  bool strokeNext_ = false;
  bool widening_ = false;  // The current stroke is drawn wider, at the minimum width.
  Filling strokeFilling_;
  Matrix strokeMatrix_;
  StrokeStyle streamStyle_;
  // How much of the current outline the report has counted.
  std::uint32_t talliedCommands_ = 0;
  std::uint32_t talliedLines_ = 0;
};

}  // namespace bn::draw
