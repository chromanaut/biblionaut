// The host viewer test and the X4 trial read the same illustrated EPUB.
#include <fstream>
#include <string>

#include "png_builder.h"
#include "test_books.h"

namespace {
namespace test = bn::test;

auto IllustratedBook() {
  auto files = test::BookOfManyFiles(2, 1);
  files.at(2).contents = R"(<html xmlns="http://www.w3.org/1999/xhtml"><body><p>AV office</p><p>Café</p><p>After</p>)"
                         R"(<p><img src="p0.png" alt=""/></p>)"
                         R"(<p style="page-break-before: always">AV office</p><p>The office is full of waffles.</p>)"
                         R"(<p style="page-break-before: always">The wind ruffled the sail.</p></body></html>)";
  // The seed covers "office" but lacks the ffl ligature. Ask for it
  // again after import in a paragraph long enough to resume mid-block.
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
  if (argc != 2) {
    return 1;
  }
  std::ofstream out(argv[1], std::ios::binary);
  for (const auto byte : IllustratedBook()) {
    out.put(static_cast<char>(byte));
  }
  out.close();
  return out.good() ? 0 : 1;
}
