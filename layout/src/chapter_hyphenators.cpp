#include "layout/chapter_hyphenators.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string_view>

namespace bn::layout {

namespace {

// Every ISO 639-2 three-letter code that has an ISO 639-1 two-letter code,
// in both its bibliographic and its terminological forms where it has two
// (`ger` and `deu`), each followed by that two-letter code: five letters per
// code, in the order of the three-letter codes, so that a binary search can
// find a code. The codes come from the list that the Library of Congress
// publishes as the standard's registration authority, which gives each
// code's ISO 639-1 code beside it; THIRD_PARTY.md records this.
constexpr std::string_view kLanguageCodes =
    "aaraaabkabafrafakaakalbsqamhamaraararganarmhyasmasavaavaveaeaymayazeazbakbabambmbaqeubelbebenbnbisbi"
    "bodbobosbsbrebrbulbgburmycatcacescschachchecechizhchucuchvcvcorkwcoscocrecrcymcyczecsdandadeudedivdv"
    "dutnldzodzellelengenepoeoesteteuseueweeefaofofasfafijfjfinfifrafrfrefrfryfyfulffgeokagerdeglagdglega"
    "glgglglvgvgreelgrngngujguhaththauhahebheherhzhinhihmohohrvhrhunhuhyehyiboigiceisidoioiiiiiikuiuileie"
    "inaiaindidipkikislisitaitjavjvjpnjakalklkanknkaskskatkakaukrkazkkkhmkmkikkikinrwkirkykomkvkonkgkorko"
    "kuakjkurkulaololatlalavlvlimlilinlnlitltltzlblubluluglgmacmkmahmhmalmlmaomimarmrmaymsmkdmkmlgmgmltmt"
    "monmnmrimimsamsmyamynaunanavnvnblnrndendndongnepnenldnlnnonnnobnbnornonyanyociocojiojoriorormomossos"
    "panpaperfaplipipolplporptpuspsquequrohrmronrorumrorunrnrusrusagsgsansasinsislksksloskslvslsmesesmosm"
    "snasnsndsdsomsosotstspaessqisqsrdscsrpsrsswsssunsuswaswswesvtahtytamtatatttteltetgktgtgltlthathtibbo"
    "tirtitontotsntntsotstuktkturtrtwitwuigugukrukurduruzbuzvenvevievivolvowelcywlnwawolwoxhoxhyidyiyoryo"
    "zhazazhozhzulzu";
constexpr std::size_t kCodeLetters = 5;
static_assert(kLanguageCodes.size() % kCodeLetters == 0);

// What comes before a tag's first hyphen or underscore.
std::string_view PrimarySubtag(std::string_view tag) noexcept {
  const std::size_t end = tag.find_first_of("-_");
  if (end != std::string_view::npos) {
    tag.remove_suffix(tag.size() - end);
  }
  return tag;
}

char Small(char ch) noexcept { return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch; }

// Whether the two have the same letters, ignoring case.
bool SameLetters(std::string_view one, std::string_view other) noexcept {
  return one.size() == other.size() &&
         std::equal(one.begin(), one.end(), other.begin(), [](char x, char y) { return Small(x) == Small(y); });
}

// A primary subtag, or its two-letter code if it is a three-letter code that
// has one.
std::string_view CodeOf(std::string_view primary) noexcept {
  if (primary.size() != 3) {
    return primary;
  }
  const std::array<char, 3> small = {Small(primary[0]), Small(primary[1]), Small(primary[2])};
  const std::string_view three(small.data(), small.size());
  std::size_t low = 0;
  std::size_t high = LanguageCodeCount();
  while (low < high) {
    const std::size_t middle = low + ((high - low) / 2);
    const LanguageCode code = LanguageCodeAt(middle);
    if (code.three == three) {
      return code.two;
    }
    if (code.three < three) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  return primary;
}

}  // namespace

std::size_t LanguageCodeCount() noexcept { return kLanguageCodes.size() / kCodeLetters; }

LanguageCode LanguageCodeAt(std::size_t index) noexcept {
  if (index >= LanguageCodeCount()) {
    return {};
  }
  const auto code = kLanguageCodes.begin() + static_cast<std::ptrdiff_t>(index * kCodeLetters);
  return {.three = std::string_view(code, code + 3), .two = std::string_view(code + 3, code + kCodeLetters)};
}

bool SameLanguage(std::string_view tag, std::string_view language) noexcept {
  const std::string_view one = CodeOf(PrimarySubtag(tag));
  return !one.empty() && SameLetters(one, CodeOf(PrimarySubtag(language)));
}

ChapterHyphenators::ChapterHyphenators(std::span<Hyphenator> hyphenators, std::string_view fallback,
                                       std::string_view book, std::span<const std::string_view> chapter) noexcept {
  Choose(hyphenators, fallback, book, chapter);
}

ChapterHyphenators::ChapterHyphenators(std::span<Hyphenator> hyphenators, std::string_view fallback,
                                       std::string_view book, const epub::SegmentReader& chapter) noexcept {
  std::array<std::string_view, kNumbers - 1> tags{};
  const std::size_t count = std::min(chapter.Languages(), tags.size());
  for (std::size_t i = 0; i < count; ++i) {
    tags[i] = chapter.Language(i + 1);
  }
  Choose(hyphenators, fallback, book, std::span(tags).first(count));
}

void ChapterHyphenators::Choose(std::span<Hyphenator> hyphenators, std::string_view fallback, std::string_view book,
                                std::span<const std::string_view> chapter) noexcept {
  // The first hyphenator whose table is of the language `tag`, or none.
  const auto hyphenatorFor = [hyphenators](std::string_view tag) -> Hyphenator* {
    for (Hyphenator& hyphenator : hyphenators) {
      if (hyphenator.Status() == HyphenStatus::kOk && SameLanguage(tag, hyphenator.Language())) {
        return &hyphenator;
      }
    }
    return nullptr;
  };
  which_.fill(nullptr);
  which_[0] = hyphenatorFor(book.empty() ? fallback : book);
  const std::size_t count = std::min(chapter.size(), kNumbers - 1);
  for (std::size_t i = 0; i < count; ++i) {
    which_[i + 1] = hyphenatorFor(chapter[i]);
  }
}

}  // namespace bn::layout
