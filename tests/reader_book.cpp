// Writes the EPUBs that the tests of the runtime faces read, on the desktop and
// on a device.
#include <cstdint>
#include <fstream>
#include <string>
#include <string_view>

#include "png_builder.h"
#include "test_books.h"

namespace {
namespace test = bn::test;

// A book whose first paragraph crosses a page boundary on the X4. Its text has
// only characters of the trial face, and includes the kerning pair AV and the
// letters of the ligatures ffi, fl, and ffl.
auto ProseBook() {
  auto files = test::BookOfChapters(1, 0);
  files.back().contents =
      R"(<html xmlns="http://www.w3.org/1999/xhtml"><body>)"
      "<p>The initials AV were painted on the office door. The office was still dark when the first flight came in. "
      "A soft wind ruffled the flags on the roof. We followed the narrow track along the river, past the mill and "
      "the old bridge. The train was late, so we had time for coffee and a waffle. At the far end of the platform "
      "a small dog sat beside a stack of mail. When the whistle sounded, it stood up and trotted off in search of "
      "its owner. We watched it try one carriage after another until it came to the last one. There it stopped, "
      "put its front paws up on the step and looked back at us. The guard seemed to know what was wanted. "
      "Without a word he picked up the smallest parcel and carried it over to the dog.</p>"
      "<p>We had just found our seats when the dog appeared in the aisle. The little parcel hung from a loop of "
      "string between its teeth. At each compartment the dog stopped and waited until someone opened the sliding "
      "door. Then it looked at each face in turn and moved on. The guard followed at a distance, punching tickets "
      "and looking out of the window from time to time. The river was on our left now. The last houses of the town "
      "gave way to high banks of yellow grass.</p>"
      "<p>At our door the dog came straight in. The parcel landed on my shoes. A corner of the paper had come "
      "loose and through it we could see the dull brass of a key. There were two letters on the tag, the same "
      "ones we had seen on the office door. We looked at the dog. The dog looked at the guard. The guard took "
      "a seat opposite us and opened his newspaper.</p></body></html>";
  return test::Epub(files);
}

// The book of the desktop's menu test and of the X4's menu check. Its first
// page shows all three sizes, and its second page shows only the body size.
auto MenuBook() {
  auto files = test::BookOfChapters(1, 0);
  auto& html = files.back().contents;
  html = R"(<html xmlns="http://www.w3.org/1999/xhtml"><body>)"
         R"(<p style="font-size:0.83em">The office</p><p style="font-size:1.23em">The first flight</p><p>)";
  for (int i = 0; i < 12; ++i) {
    html += "The office was still dark when the first flight came in. A soft wind ruffled the flags on the roof. ";
  }
  html += "</p></body></html>";
  return test::Epub(files);
}

auto EdgeBook(bool symbols) {
  auto files = test::BookOfChapters(1, 0);
  auto& html = files.back().contents;
  // At body sizes of 22 and 38 px, the inner two runs reach 18 and 47 px. At
  // each body size, one of the outer two runs is outside the range of the file
  // plans.
  html = R"(<html xmlns="http://www.w3.org/1999/xhtml"><body>)"
         R"(<p><span style="font-size:70%">ab</span> <i style="font-size:82%">cd</i> )"
         R"(<b style="font-size:123%">ef</b> <span style="font-size:140%">gh</span></p>)"
         R"(<p><span style="font-family:monospace">12 <b>ZX</b> 34</span> )"
         R"(<span style="font-family:sans-serif">AV</span> ЖΩ²ᴀᵃꝎ₃𐞀 A→B ≤∞ office</p><p>)";
  if (symbols) {
    // The symbols come from several font files on one page. They include a
    // character outside the Basic Multilingual Plane, and a symbol next to a
    // letter.
    html += "A∑ B♈ C☞ D🂡 <b>✓</b> ★ ⚠\uFE0F ☺\uFE0E ";
  }
  for (int i = 0; i < 20; ++i) {
    html += "Quiet at the office. A soft wind ruffled the flags on the roof. The first flight was late. ";
  }
  html += "</p></body></html>";
  return test::Epub(files);
}

// A book whose first paragraph changes its family twice on one line. The runs
// use digits and capitals that the seed of the size trial lacks
// (ReaderMeasure::kSeedText).
auto RunsBook(bool scaled, bool pictures, bool handles, bool styles) {
  auto files = pictures ? test::BookOfManyFiles(1, 1) : test::BookOfChapters(1, 0);
  auto& html = pictures ? files.at(2).contents : files.back().contents;
  html = R"(<html xmlns="http://www.w3.org/1999/xhtml"><body>)";
  // At a body size of 31 px, this paragraph is at 34 px, and its runs are at 26
  // and 37 px.
  html += scaled ? R"(<p style="font-size:110%"><span style="font-family:sans-serif;font-size:75%">Gate B7</span> )"
                   R"(<span style="font-family:monospace;font-size:108%">ZX-204</span></p><p>)"
                 : R"(<p><span style="font-family:sans-serif">Gate B7</span> )"
                   R"(<span style="font-family:monospace">ZX-204</span></p><p>)";
  if (styles) {
    // If the body is serif, these runs, the first line, and the body use all
    // nine faces, because the second group is sans-serif.
    constexpr auto kEmphasis = "<b>AV</b> <i>AV</i> <b><i>AV</i></b>";
    html += kEmphasis;
    html += R"( <span style="font-family:sans-serif">)";
    html += kEmphasis;
    html += "</span></p><p>";
  }
  if (handles) {
    // A specimen in three families. All of it must fit on the first page,
    // before a long paragraph begins.
    html += R"(<img src="p0.png" alt=""/></p>)";
    for (const auto* family : {"serif", "sans-serif", "monospace"}) {
      html += std::string(R"(<p style="font-family:)") + family +
              R"(;font-size:80%;margin:0">ABCDEF GHIJKL MNOPQR STUVWX YZ abcd efgh ijkl mnop qrst uvwx yz</p>)";
    }
    html += "<p>";
  } else if (pictures) {
    // Four sizes, and more letters of the body size than one measurement slot
    // holds.
    html += R"(<img src="p0.png" alt=""/></p><p style="font-size:0.8em">AV office</p>)"
            "<p>ABCDEF GHIJKL MNOPQR STUVWX</p><p>";
  }
  for (int i = 0; i < 14; ++i) {
    html += "Quiet at the office. A soft wind ruffled the flags on the roof. The first flight was late. ";
  }
  html += "</p></body></html>";
  if (pictures) {
    const auto png = test::LevelsPng(40, 30);
    files.push_back({.name = "p0.png", .contents = std::string(png.begin(), png.end())});
  }
  return test::Epub(files);
}

// kControl sets the sizes with CSS. With kMixed, the trial must choose the same
// sizes from the text alone, even if a page begins inside a paragraph.
enum class Page : std::uint8_t { kMixed, kControl, kSizes };

auto MixedBook(Page page, bool range) {
  auto files = test::BookOfManyFiles(1, 1);
  // Both books give vertical margins in CSS pixels, because the default margins
  // of one em would scale with the control's font size.
  const std::string start =
      page == Page::kControl ? R"(<p style="margin:8px 0;font-size:103.33%">)" : R"(<p style="margin:8px 0">)";
  std::string text;
  // With a range of sizes, the small paragraph must continue on a second X4
  // page even at 18 px.
  const int repeats = range ? 16 : 8;
  for (int i = 0; i < repeats; ++i) {
    text += "The office was still dark when the first flight came in. A soft wind ruffled the flags on the roof. ";
  }
  const std::string opening =
      page == Page::kSizes
          ? R"(<p style="font-size:0.83em">AV office</p><p>AV office</p><p style="font-size:1.23em">AV office</p>)"
            R"(<p>office at the café</p>)"
          : start + "AV office</p><p>office at the café</p>" + start + "A waffle.</p>";
  const std::string last = page == Page::kSizes ? R"(<p style="font-size:0.83em">)" : start;
  files.at(2).contents = R"(<html xmlns="http://www.w3.org/1999/xhtml"><body>)" + opening +
                         R"(<p><img src="p0.png" alt=""/></p>)" + last + text + "</p></body></html>";
  const auto png = test::LevelsPng(40, 30);
  files.push_back({.name = "p0.png", .contents = std::string(png.begin(), png.end())});
  return test::Epub(files);
}

auto IllustratedBook() {
  auto files = test::BookOfManyFiles(2, 1);
  files.at(2).contents = R"(<html xmlns="http://www.w3.org/1999/xhtml"><body><p>AV office</p><p>Café</p><p>After</p>)"
                         R"(<p><img src="p0.png" alt=""/></p>)"
                         R"(<p style="page-break-before: always">AV office</p><p>The office is full of waffles.</p>)"
                         R"(<p style="page-break-before: always">The wind ruffled the sail.</p></body></html>)";
  // The seed covers "office" but lacks the ffl ligature. This chapter needs the
  // ligature after the import, in a paragraph long enough for a resume inside
  // it.
  std::string text;
  for (int i = 0; i < 6; ++i) {
    text +=
        "Five efficient officers left the office. Their fleet sailed off after dark. "
        "A fine mist fell over the village. The wind ruffled the sail. ";
  }
  files.at(3).contents = R"(<html xmlns="http://www.w3.org/1999/xhtml"><body><p>)" + text + "</p></body></html>";
  const auto png = test::LevelsPng(40, 30);
  files.push_back({.name = "p0.png", .contents = std::string(png.begin(), png.end())});
  return test::Epub(files);
}

}  // namespace

int main(int argc, char** argv) {
  const bool symbols = argc == 3 && std::string_view(argv[2]) == "--symbols";
  const bool edges = symbols || (argc == 3 && std::string_view(argv[2]) == "--edges");
  const bool handles = argc == 3 && std::string_view(argv[2]) == "--handles";
  const bool pictures = handles || (argc == 3 && std::string_view(argv[2]) == "--pictures");
  const bool scaled = pictures || (argc == 3 && std::string_view(argv[2]) == "--scaled");
  const bool styles = argc == 3 && std::string_view(argv[2]) == "--styles";
  const bool runs = styles || scaled || (argc == 3 && std::string_view(argv[2]) == "--runs");
  const bool menu = argc == 3 && std::string_view(argv[2]) == "--menu";
  const bool prose = argc == 3 && std::string_view(argv[2]) == "--prose";
  const bool mixed = argc == 3 && std::string_view(argv[2]) == "--mixed";
  const bool control = argc == 3 && std::string_view(argv[2]) == "--control";
  const bool range = argc == 3 && std::string_view(argv[2]) == "--range";
  const bool sizes = range || (argc == 3 && std::string_view(argv[2]) == "--sizes");
  if (argc != 2 && !edges && !runs && !menu && !prose && !mixed && !control && !sizes) {
    return 1;
  }
  std::ofstream out(argv[1], std::ios::binary);
  const auto page = sizes ? Page::kSizes : (control ? Page::kControl : Page::kMixed);
  const auto book = edges                       ? EdgeBook(symbols)
                    : runs                      ? RunsBook(scaled, pictures, handles, styles)
                    : mixed || control || sizes ? MixedBook(page, range)
                                                : (menu ? MenuBook() : (prose ? ProseBook() : IllustratedBook()));
  for (const auto byte : book) {
    out.put(static_cast<char>(byte));
  }
  out.close();
  return out.good() ? 0 : 1;
}
