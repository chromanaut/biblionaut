#include "epub/css.h"

// The names of properties, keywords, units, and the other values that bn-css
// prints.

namespace bn::epub {

const char* CssPropertyName(CssProperty property) noexcept {
  switch (property) {
    case CssProperty::kFontStyle:
      return "font-style";
    case CssProperty::kFontWeight:
      return "font-weight";
    case CssProperty::kFontVariant:
      return "font-variant";
    case CssProperty::kFontFamily:
      return "font-family";
    case CssProperty::kFontSize:
      return "font-size";
    case CssProperty::kLineHeight:
      return "line-height";
    case CssProperty::kTextAlign:
      return "text-align";
    case CssProperty::kTextIndent:
      return "text-indent";
    case CssProperty::kTextDecoration:
      return "text-decoration";
    case CssProperty::kVerticalAlign:
      return "vertical-align";
    case CssProperty::kMarginTop:
      return "margin-top";
    case CssProperty::kMarginRight:
      return "margin-right";
    case CssProperty::kMarginBottom:
      return "margin-bottom";
    case CssProperty::kMarginLeft:
      return "margin-left";
    case CssProperty::kPaddingTop:
      return "padding-top";
    case CssProperty::kPaddingRight:
      return "padding-right";
    case CssProperty::kPaddingBottom:
      return "padding-bottom";
    case CssProperty::kPaddingLeft:
      return "padding-left";
    case CssProperty::kDisplay:
      return "display";
    case CssProperty::kFloat:
      return "float";
    case CssProperty::kBreakBefore:
      return "break-before";
    case CssProperty::kBreakAfter:
      return "break-after";
    case CssProperty::kBreakInside:
      return "break-inside";
    case CssProperty::kWidth:
      return "width";
    case CssProperty::kHeight:
      return "height";
    case CssProperty::kListStyleType:
      return "list-style-type";
    case CssProperty::kBorderTopStyle:
      return "border-top-style";
    case CssProperty::kBorderBottomStyle:
      return "border-bottom-style";
    case CssProperty::kBorderTopWidth:
      return "border-top-width";
    case CssProperty::kBorderBottomWidth:
      return "border-bottom-width";
    case CssProperty::kFontVariantNumeric:
      return "font-variant-numeric";
    case CssProperty::kQuotes:
      return "quotes";
    case CssProperty::kWhiteSpace:
      return "white-space";
    case CssProperty::kPosition:
      return "position";
    case CssProperty::kTop:
      return "top";
    case CssProperty::kBottom:
      return "bottom";
    case CssProperty::kLeft:
      return "left";
    case CssProperty::kTextTransform:
      return "text-transform";
    case CssProperty::kLetterSpacing:
      return "letter-spacing";
    case CssProperty::kVisibility:
      return "visibility";
    case CssProperty::kOpacity:
      return "opacity";
    case CssProperty::kContent:
      return "content";
    case CssProperty::kBeforeContent:
      return "::before content";
    case CssProperty::kAfterContent:
      return "::after content";
  }
  return "unknown";
}

const char* CssKeywordName(CssKeyword keyword) noexcept {
  switch (keyword) {
    case CssKeyword::kNone:
      return "none";
    case CssKeyword::kInherit:
      return "inherit";
    case CssKeyword::kInitial:
      return "initial";
    case CssKeyword::kNormal:
      return "normal";
    case CssKeyword::kAuto:
      return "auto";
    case CssKeyword::kItalic:
      return "italic";
    case CssKeyword::kOblique:
      return "oblique";
    case CssKeyword::kBold:
      return "bold";
    case CssKeyword::kBolder:
      return "bolder";
    case CssKeyword::kLighter:
      return "lighter";
    case CssKeyword::kSmallCaps:
      return "small-caps";
    case CssKeyword::kLeft:
      return "left";
    case CssKeyword::kRight:
      return "right";
    case CssKeyword::kCenter:
      return "center";
    case CssKeyword::kJustify:
      return "justify";
    case CssKeyword::kStart:
      return "start";
    case CssKeyword::kEnd:
      return "end";
    case CssKeyword::kUnderline:
      return "underline";
    case CssKeyword::kLineThrough:
      return "line-through";
    case CssKeyword::kOverline:
      return "overline";
    case CssKeyword::kBaseline:
      return "baseline";
    case CssKeyword::kSub:
      return "sub";
    case CssKeyword::kSuper:
      return "super";
    case CssKeyword::kTop:
      return "top";
    case CssKeyword::kBottom:
      return "bottom";
    case CssKeyword::kMiddle:
      return "middle";
    case CssKeyword::kTextTop:
      return "text-top";
    case CssKeyword::kTextBottom:
      return "text-bottom";
    case CssKeyword::kBlock:
      return "block";
    case CssKeyword::kInline:
      return "inline";
    case CssKeyword::kInlineBlock:
      return "inline-block";
    case CssKeyword::kListItem:
      return "list-item";
    case CssKeyword::kAlways:
      return "always";
    case CssKeyword::kAvoid:
      return "avoid";
    case CssKeyword::kXxSmall:
      return "xx-small";
    case CssKeyword::kXSmall:
      return "x-small";
    case CssKeyword::kSmall:
      return "small";
    case CssKeyword::kMedium:
      return "medium";
    case CssKeyword::kLarge:
      return "large";
    case CssKeyword::kXLarge:
      return "x-large";
    case CssKeyword::kXxLarge:
      return "xx-large";
    case CssKeyword::kSmaller:
      return "smaller";
    case CssKeyword::kLarger:
      return "larger";
    case CssKeyword::kDisc:
      return "disc";
    case CssKeyword::kCircle:
      return "circle";
    case CssKeyword::kSquare:
      return "square";
    case CssKeyword::kDecimal:
      return "decimal";
    case CssKeyword::kDecimalLeadingZero:
      return "decimal-leading-zero";
    case CssKeyword::kLowerAlpha:
      return "lower-alpha";
    case CssKeyword::kUpperAlpha:
      return "upper-alpha";
    case CssKeyword::kLowerRoman:
      return "lower-roman";
    case CssKeyword::kUpperRoman:
      return "upper-roman";
    case CssKeyword::kHidden:
      return "hidden";
    case CssKeyword::kSolid:
      return "solid";
    case CssKeyword::kDotted:
      return "dotted";
    case CssKeyword::kDashed:
      return "dashed";
    case CssKeyword::kDouble:
      return "double";
    case CssKeyword::kGroove:
      return "groove";
    case CssKeyword::kRidge:
      return "ridge";
    case CssKeyword::kInset:
      return "inset";
    case CssKeyword::kOutset:
      return "outset";
    case CssKeyword::kOldstyleNums:
      return "oldstyle-nums";
    case CssKeyword::kOpenQuote:
      return "open-quote";
    case CssKeyword::kCloseQuote:
      return "close-quote";
    case CssKeyword::kNoOpenQuote:
      return "no-open-quote";
    case CssKeyword::kNoCloseQuote:
      return "no-close-quote";
    case CssKeyword::kNowrap:
      return "nowrap";
    case CssKeyword::kPre:
      return "pre";
    case CssKeyword::kPreWrap:
      return "pre-wrap";
    case CssKeyword::kPreLine:
      return "pre-line";
    case CssKeyword::kBreakSpaces:
      return "break-spaces";
    case CssKeyword::kStatic:
      return "static";
    case CssKeyword::kRelative:
      return "relative";
    case CssKeyword::kAbsolute:
      return "absolute";
    case CssKeyword::kFixed:
      return "fixed";
    case CssKeyword::kSticky:
      return "sticky";
    case CssKeyword::kCapitalize:
      return "capitalize";
    case CssKeyword::kUppercase:
      return "uppercase";
    case CssKeyword::kLowercase:
      return "lowercase";
    case CssKeyword::kVisible:
      return "visible";
    case CssKeyword::kCollapse:
      return "collapse";
  }
  return "unknown";
}

const char* CssPseudoElementName(CssPseudoElement pseudoElement) noexcept {
  switch (pseudoElement) {
    case CssPseudoElement::kNone:
      return "";
    case CssPseudoElement::kFirstLetter:
      return "::first-letter";
    case CssPseudoElement::kBefore:
      return "::before";
    case CssPseudoElement::kAfter:
      return "::after";
  }
  return "?";
}

const char* CssUnitName(CssUnit unit) noexcept {
  switch (unit) {
    case CssUnit::kNumber:
      return "";
    case CssUnit::kPx:
      return "px";
    case CssUnit::kEm:
      return "em";
    case CssUnit::kRem:
      return "rem";
    case CssUnit::kPercent:
      return "%";
  }
  return "?";
}

const char* CssAttributeTestName(CssAttributeTest test) noexcept {
  switch (test) {
    case CssAttributeTest::kPresent:
      return "";
    case CssAttributeTest::kEquals:
      return "=";
    case CssAttributeTest::kWord:
      return "~=";
    case CssAttributeTest::kDash:
      return "|=";
    case CssAttributeTest::kBegins:
      return "^=";
    case CssAttributeTest::kEnds:
      return "$=";
    case CssAttributeTest::kContains:
      return "*=";
  }
  return "?";
}

const char* CssDroppedName(CssDropped dropped) noexcept {
  switch (dropped) {
    case CssDropped::kSelectorAttribute:
      return "attribute selector";
    case CssDropped::kSelectorPseudoClass:
      return "pseudo-class";
    case CssDropped::kSelectorPseudoElement:
      return "pseudo-element";
    case CssDropped::kSelectorCombinator:
      return "sibling selector";
    case CssDropped::kSelectorOther:
      return "selector";
    case CssDropped::kRule:
      return "rule";
    case CssDropped::kProperty:
      return "property";
    case CssDropped::kValue:
      return "value";
    case CssDropped::kDeclaration:
      return "declaration";
    case CssDropped::kAtRule:
      return "at-rule";
    case CssDropped::kMedia:
      return "media block";
    case CssDropped::kTooLong:
      return "too long";
  }
  return "unknown";
}

const char* CssStatusName(CssStatus status) noexcept {
  switch (status) {
    case CssStatus::kOk:
      return "ok";
    case CssStatus::kNotStarted:
      return "not started";
    case CssStatus::kSourceFailed:
      return "source failed";
  }
  return "unknown";
}

}  // namespace bn::epub
