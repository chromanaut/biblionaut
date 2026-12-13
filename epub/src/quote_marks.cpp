#include "epub/quote_marks.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace bn::epub {

namespace {

// The marks that the languages below use.
enum Mark : std::uint8_t {
  kLdquo,             // U+201C, the left double quotation mark
  kRdquo,             // U+201D, the right double quotation mark
  kLsquo,             // U+2018, the left single quotation mark
  kRsquo,             // U+2019, the right single quotation mark
  kBdquo,             // U+201E, the double low-9 quotation mark
  kSbquo,             // U+201A, the single low-9 quotation mark
  kLaquo,             // U+00AB, the left-pointing double angle quotation mark
  kRaquo,             // U+00BB, the right-pointing double angle quotation mark
  kLsaquo,            // U+2039, the single left-pointing angle quotation mark
  kRsaquo,            // U+203A, the single right-pointing angle quotation mark
  kLeftCorner,        // U+300C, the left corner bracket
  kRightCorner,       // U+300D, the right corner bracket
  kLeftWhiteCorner,   // U+300E, the left white corner bracket
  kRightWhiteCorner,  // U+300F, the right white corner bracket
};

constexpr std::array<char16_t, 14> kMarks = {u'\u201C', u'\u201D', u'\u2018', u'\u2019', u'\u201E',
                                             u'\u201A', u'\u00AB', u'\u00BB', u'\u2039', u'\u203A',
                                             u'\u300C', u'\u300D', u'\u300E', u'\u300F'};

// A language's first subtag, of two or three lowercase letters, as a number:
// five bits for each letter, the first highest, and 0 for a third letter that
// it does not have. So the numbers sort as the codes do.
constexpr std::uint16_t Code(std::string_view code) noexcept {
  std::uint32_t out = 0;
  for (std::size_t i = 0; i < 3; ++i) {
    out = (out << 5U) | (i < code.size() ? static_cast<std::uint32_t>(code[i] - 'a' + 1) : 0U);
  }
  return static_cast<std::uint16_t>(out);
}

// A language's four marks, four bits for each, the first lowest.
constexpr std::uint16_t Marks(Mark open, Mark close, Mark innerOpen, Mark innerClose) noexcept {
  return static_cast<std::uint16_t>(unsigned{open} | (unsigned{close} << 4U) | (unsigned{innerOpen} << 8U) |
                                    (unsigned{innerClose} << 12U));
}

struct Language {
  std::uint16_t code;
  std::uint16_t marks;
};

// The languages whose marks in CLDR 49 differ from those of its root, which
// are English's, in the order of their codes (THIRD_PARTY.md). A language's
// marks are the `quotationStart`, `quotationEnd`, `alternateQuotationStart`
// and `alternateQuotationEnd` of its file in CLDR's `common/main`, or, where
// its file has none, of the parent that CLDR's `parentLocales` names for it
// (`nb` and `nn` have those of `no`). Only the values that CLDR has approved
// or that a contributor confirmed count, which are the ones ICU reads.
constexpr auto kLanguages = std::to_array<Language>({
    {Code("ady"), Marks(kLaquo, kRaquo, kLsquo, kRsquo)},
    {Code("agq"), Marks(kBdquo, kRdquo, kSbquo, kRsquo)},
    {Code("am"), Marks(kLaquo, kRaquo, kLsaquo, kRsaquo)},
    {Code("ar"), Marks(kRdquo, kLdquo, kRsquo, kLsquo)},
    {Code("ast"), Marks(kLaquo, kRaquo, kLdquo, kRdquo)},
    {Code("bas"), Marks(kLaquo, kRaquo, kBdquo, kLdquo)},
    {Code("be"), Marks(kLaquo, kRaquo, kBdquo, kLdquo)},
    {Code("bg"), Marks(kBdquo, kLdquo, kBdquo, kLdquo)},
    {Code("blo"), Marks(kLaquo, kRaquo, kLdquo, kRdquo)},
    {Code("bm"), Marks(kLaquo, kRaquo, kLdquo, kRdquo)},
    {Code("br"), Marks(kLaquo, kRaquo, kLdquo, kRdquo)},
    {Code("bs"), Marks(kBdquo, kRdquo, kLsquo, kRsquo)},
    {Code("bua"), Marks(kLaquo, kRaquo, kBdquo, kLdquo)},
    {Code("ca"), Marks(kLaquo, kRaquo, kLdquo, kRdquo)},
    {Code("cs"), Marks(kBdquo, kLdquo, kSbquo, kLsquo)},
    {Code("cv"), Marks(kLaquo, kRaquo, kLdquo, kRdquo)},
    {Code("de"), Marks(kBdquo, kLdquo, kSbquo, kLsquo)},
    {Code("dsb"), Marks(kBdquo, kLdquo, kSbquo, kLsquo)},
    {Code("dua"), Marks(kLaquo, kRaquo, kLsquo, kRsquo)},
    {Code("dyo"), Marks(kLaquo, kRaquo, kLdquo, kRdquo)},
    {Code("el"), Marks(kLaquo, kRaquo, kLdquo, kRdquo)},
    {Code("eo"), Marks(kLdquo, kRdquo, kLaquo, kRaquo)},
    {Code("et"), Marks(kBdquo, kLdquo, kSbquo, kLsquo)},
    {Code("eu"), Marks(kLaquo, kRaquo, kLdquo, kRdquo)},
    {Code("ewo"), Marks(kLaquo, kRaquo, kLdquo, kRdquo)},
    {Code("fa"), Marks(kLaquo, kRaquo, kLsaquo, kRsaquo)},
    {Code("ff"), Marks(kBdquo, kRdquo, kSbquo, kRsquo)},
    {Code("fi"), Marks(kRdquo, kRdquo, kRsquo, kRsquo)},
    {Code("fr"), Marks(kLaquo, kRaquo, kLaquo, kRaquo)},
    {Code("fur"), Marks(kLsquo, kRsquo, kLdquo, kRdquo)},
    {Code("gsw"), Marks(kLaquo, kRaquo, kLsaquo, kRsaquo)},
    {Code("he"), Marks(kRdquo, kRdquo, kRsquo, kRsquo)},
    {Code("hr"), Marks(kBdquo, kLdquo, kSbquo, kLsquo)},
    {Code("hsb"), Marks(kBdquo, kLdquo, kSbquo, kLsquo)},
    {Code("hu"), Marks(kBdquo, kRdquo, kRaquo, kLaquo)},
    {Code("hy"), Marks(kLaquo, kRaquo, kLaquo, kRaquo)},
    {Code("ia"), Marks(kLsquo, kRsquo, kLdquo, kRdquo)},
    {Code("ie"), Marks(kLaquo, kRaquo, kLdquo, kRdquo)},
    {Code("is"), Marks(kBdquo, kLdquo, kSbquo, kLsquo)},
    {Code("it"), Marks(kLaquo, kRaquo, kLdquo, kRdquo)},
    {Code("ja"), Marks(kLeftCorner, kRightCorner, kLeftWhiteCorner, kRightWhiteCorner)},
    {Code("jgo"), Marks(kLaquo, kRaquo, kLsaquo, kRsaquo)},
    {Code("ka"), Marks(kBdquo, kLdquo, kLaquo, kRaquo)},
    {Code("kab"), Marks(kLaquo, kRaquo, kLdquo, kRdquo)},
    {Code("kbd"), Marks(kLaquo, kRaquo, kLsquo, kRsquo)},
    {Code("kk"), Marks(kLaquo, kRaquo, kLdquo, kRdquo)},
    {Code("kkj"), Marks(kLaquo, kRaquo, kLsaquo, kRsaquo)},
    {Code("ksf"), Marks(kLaquo, kRaquo, kLsquo, kRsquo)},
    {Code("ksh"), Marks(kBdquo, kLdquo, kSbquo, kLsquo)},
    {Code("ky"), Marks(kLaquo, kRaquo, kBdquo, kLdquo)},
    {Code("lag"), Marks(kRdquo, kRdquo, kRsquo, kRsquo)},
    {Code("lb"), Marks(kBdquo, kLdquo, kSbquo, kLsquo)},
    {Code("lij"), Marks(kLaquo, kRaquo, kLdquo, kRdquo)},
    {Code("lld"), Marks(kRdquo, kLdquo, kRsquo, kLsquo)},
    {Code("lt"), Marks(kBdquo, kLdquo, kBdquo, kLdquo)},
    {Code("luy"), Marks(kBdquo, kLdquo, kSbquo, kLsquo)},
    {Code("mg"), Marks(kLaquo, kRaquo, kLdquo, kRdquo)},
    {Code("mk"), Marks(kBdquo, kLdquo, kSbquo, kLsquo)},
    {Code("mua"), Marks(kLaquo, kRaquo, kLdquo, kRdquo)},
    {Code("mzn"), Marks(kLaquo, kRaquo, kLsaquo, kRsaquo)},
    {Code("nb"), Marks(kLaquo, kRaquo, kLsquo, kRsquo)},
    {Code("nds"), Marks(kBdquo, kLdquo, kSbquo, kLsquo)},
    {Code("nl"), Marks(kLsquo, kRsquo, kLsquo, kRsquo)},
    {Code("nmg"), Marks(kBdquo, kRdquo, kLaquo, kRaquo)},
    {Code("nn"), Marks(kLaquo, kRaquo, kLsquo, kRsquo)},
    {Code("nnh"), Marks(kLaquo, kRaquo, kLdquo, kRdquo)},
    {Code("no"), Marks(kLaquo, kRaquo, kLsquo, kRsquo)},
    {Code("oc"), Marks(kLaquo, kRaquo, kLaquo, kRaquo)},
    {Code("os"), Marks(kLaquo, kRaquo, kBdquo, kLdquo)},
    {Code("pl"), Marks(kBdquo, kRdquo, kLaquo, kRaquo)},
    {Code("pms"), Marks(kLaquo, kRaquo, kLdquo, kRdquo)},
    {Code("prg"), Marks(kBdquo, kLdquo, kBdquo, kLdquo)},
    {Code("rm"), Marks(kLaquo, kRaquo, kLsaquo, kRsaquo)},
    {Code("rn"), Marks(kRdquo, kRdquo, kRsquo, kRsquo)},
    {Code("ro"), Marks(kBdquo, kRdquo, kLaquo, kRaquo)},
    {Code("ru"), Marks(kLaquo, kRaquo, kBdquo, kLdquo)},
    {Code("rw"), Marks(kLaquo, kRaquo, kLsquo, kRsquo)},
    {Code("sah"), Marks(kLaquo, kRaquo, kBdquo, kLdquo)},
    {Code("sc"), Marks(kLaquo, kRaquo, kLdquo, kRdquo)},
    {Code("se"), Marks(kRdquo, kRdquo, kRsquo, kRsquo)},
    {Code("sg"), Marks(kLaquo, kRaquo, kLdquo, kRdquo)},
    {Code("shi"), Marks(kLaquo, kRaquo, kBdquo, kRdquo)},
    {Code("sk"), Marks(kBdquo, kLdquo, kSbquo, kLsquo)},
    {Code("sl"), Marks(kBdquo, kLdquo, kSbquo, kLsquo)},
    {Code("sn"), Marks(kRdquo, kRdquo, kRsquo, kRsquo)},
    {Code("sr"), Marks(kBdquo, kRdquo, kRsquo, kRsquo)},
    {Code("st"), Marks(kLdquo, kRsquo, kLdquo, kRdquo)},
    {Code("sv"), Marks(kRdquo, kRdquo, kRsquo, kRsquo)},
    {Code("syr"), Marks(kRdquo, kLdquo, kRsquo, kLsquo)},
    {Code("szl"), Marks(kBdquo, kRdquo, kRaquo, kLaquo)},
    {Code("ti"), Marks(kLaquo, kRaquo, kLdquo, kRdquo)},
    {Code("tk"), Marks(kLdquo, kRdquo, kLdquo, kRdquo)},
    {Code("tn"), Marks(kLdquo, kRdquo, kLdquo, kRdquo)},
    {Code("tyv"), Marks(kLaquo, kRaquo, kBdquo, kLdquo)},
    {Code("ug"), Marks(kRaquo, kLaquo, kRsaquo, kLsaquo)},
    {Code("uk"), Marks(kLaquo, kRaquo, kBdquo, kLdquo)},
    {Code("ur"), Marks(kRdquo, kLdquo, kRsquo, kLsquo)},
    {Code("uz"), Marks(kLdquo, kRdquo, kRsquo, kLsquo)},
    {Code("wae"), Marks(kLaquo, kRaquo, kLsaquo, kRsaquo)},
    {Code("yav"), Marks(kLaquo, kRaquo, kLaquo, kRaquo)},
    {Code("yi"), Marks(kRdquo, kRdquo, kRsquo, kRsquo)},
    {Code("yue"), Marks(kLeftCorner, kRightCorner, kLeftWhiteCorner, kRightWhiteCorner)},
    {Code("zgh"), Marks(kLaquo, kRaquo, kBdquo, kRdquo)},
});

static_assert(std::ranges::is_sorted(kLanguages, {}, &Language::code));

// Where a script or a region gives a language marks other than those of its
// first subtag, in CLDR 49 (THIRD_PARTY.md). Chinese in its traditional script
// has the marks of `zh_Hant`, as has Chinese in a region whose likely script
// is that one, by CLDR's `likelySubtags`. Portuguese in Portugal has the marks
// of `pt_PT`, as has Portuguese in the regions for which CLDR's
// `parentLocales` names `pt_PT` as the parent. French in Canada and in
// Switzerland have those of `fr_CA` and `fr_CH`, which differ from France's in
// their inner pair. CLDR gives a few other scripts and regions marks of their
// own, such as Azerbaijani in Cyrillic, which this table leaves out.
constexpr std::uint16_t kTraditionalChinese = Marks(kLeftCorner, kRightCorner, kLeftWhiteCorner, kRightWhiteCorner);
constexpr auto kTraditionalChineseRegions = std::to_array<std::string_view>(
    {"au", "bn", "gb", "gf", "hk", "id", "mo", "pa", "pf", "ph", "sr", "th", "tw", "us", "vn"});
constexpr std::uint16_t kEuropeanPortuguese = Marks(kLaquo, kRaquo, kLdquo, kRdquo);
constexpr auto kEuropeanPortugueseRegions =
    std::to_array<std::string_view>({"ao", "ch", "cv", "fr", "gq", "gw", "lu", "mo", "mz", "pt", "st", "tl"});
constexpr std::uint16_t kCanadianFrench = Marks(kLaquo, kRaquo, kRdquo, kLdquo);
constexpr std::uint16_t kSwissFrench = Marks(kLaquo, kRaquo, kLsaquo, kRsaquo);

// `text` in lowercase into `out`, if it is `out.size()` letters; false
// otherwise.
template <std::size_t N>
bool LowerLetters(std::string_view text, std::array<char, N>& out) noexcept {
  if (text.size() != N) {
    return false;
  }
  for (std::size_t i = 0; i < N; ++i) {
    const char ch = text[i];
    const char lower = ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch;
    if (lower < 'a' || lower > 'z') {
      return false;
    }
    out[i] = lower;
  }
  return true;
}

// The marks that the script or the region after a tag's first subtag gives
// the language numbered `code`, where they differ from the language's own.
// `rest` is what follows the first subtag and its separator.
std::optional<std::uint16_t> VariantMarks(std::uint16_t code, std::string_view rest) noexcept {
  // The script, of four letters, may come first; the region, of two, follows
  // it, or comes first where there is no script. A subtag of one character
  // begins an extension, and nothing after it is a script or a region.
  std::array<char, 4> script{};
  std::array<char, 2> region{};
  bool hasScript = false;
  bool hasRegion = false;
  while (!rest.empty() && !hasRegion) {
    const std::size_t end = std::min(rest.find_first_of("-_"), rest.size());
    const std::string_view subtag = rest.substr(0, end);
    rest.remove_prefix(std::min(end + 1, rest.size()));
    if (subtag.size() == 1) {
      break;
    }
    if (!hasScript && LowerLetters(subtag, script)) {
      hasScript = true;
    } else {
      hasRegion = LowerLetters(subtag, region);
    }
  }
  const std::string_view theScript = hasScript ? std::string_view(script.data(), script.size()) : std::string_view();
  const std::string_view theRegion = hasRegion ? std::string_view(region.data(), region.size()) : std::string_view();
  if (code == Code("zh")) {
    const bool traditional =
        hasScript ? theScript == "hant" : std::ranges::contains(kTraditionalChineseRegions, theRegion);
    return traditional ? std::optional<std::uint16_t>(kTraditionalChinese) : std::nullopt;
  }
  if (code == Code("pt") && std::ranges::contains(kEuropeanPortugueseRegions, theRegion)) {
    return kEuropeanPortuguese;
  }
  if (code == Code("fr") && theRegion == "ca") {
    return kCanadianFrench;
  }
  if (code == Code("fr") && theRegion == "ch") {
    return kSwissFrench;
  }
  return std::nullopt;
}

QuoteMarks Unpack(std::uint16_t marks) noexcept {
  const auto mark = [marks](unsigned shift) { return kMarks[(unsigned{marks} >> shift) & 0x0FU]; };
  return {.open = mark(0), .close = mark(4), .innerOpen = mark(8), .innerClose = mark(12)};
}

}  // namespace

QuoteMarks QuoteMarksOf(std::string_view tag) noexcept {
  const std::size_t end = std::min(tag.find_first_of("-_"), tag.size());
  const std::string_view first = tag.substr(0, end);
  std::array<char, 3> small{};
  std::array<char, 2> two{};
  std::size_t size = 0;
  if (LowerLetters(first, two)) {
    std::copy(two.begin(), two.end(), small.begin());
    size = 2;
  } else if (LowerLetters(first, small)) {
    size = 3;
  } else {
    return {};
  }
  const std::uint16_t code = Code({small.data(), size});
  if (const std::optional<std::uint16_t> variant = VariantMarks(code, tag.substr(std::min(end + 1, tag.size())))) {
    return Unpack(*variant);
  }
  const auto found = std::ranges::lower_bound(kLanguages, code, {}, &Language::code);
  if (found == kLanguages.end() || found->code != code) {
    return {};
  }
  return Unpack(found->marks);
}

std::size_t QuoteMarkLanguages() noexcept { return kLanguages.size(); }

}  // namespace bn::epub
