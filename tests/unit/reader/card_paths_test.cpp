#include "reader/card_paths.h"

#include <gtest/gtest.h>

#include <string>

#include "core/storage.h"

namespace {

using bn::reader::BundleName;

// The checksums are Python's zlib.crc32 of each path in lower case.
TEST(CardPaths, TakesAFileForABookByItsEndingInAnyCaseUnlessItIsHidden) {
  EXPECT_TRUE(bn::reader::IsBookName("Dune.epub"));
  EXPECT_TRUE(bn::reader::IsBookName("Dune.EPUB"));
  EXPECT_FALSE(bn::reader::IsBookName("Dune.epub.txt"));
  EXPECT_FALSE(bn::reader::IsBookName("._Dune.epub"));
  EXPECT_FALSE(bn::reader::IsBookName(".epub"));
  EXPECT_FALSE(bn::reader::IsBookName("epub"));
  EXPECT_FALSE(bn::reader::IsBookName(""));
}

TEST(CardPaths, NamesABookAsItsFileIsNamedWithoutTheEnding) {
  EXPECT_EQ(bn::reader::BookLabel("Emma.epub"), "Emma");
  EXPECT_EQ(bn::reader::BookLabel("Emma.EPUB"), "Emma");
  EXPECT_EQ(bn::reader::BookLabel("a.b.epub"), "a.b");
  EXPECT_EQ(bn::reader::BookLabel(".epub"), ".epub");
}

TEST(BundleName, IsTheEpubsNameAndTheChecksumOfItsPath) {
  EXPECT_EQ(BundleName("/books/Dune.epub"), "Dune~5dc9a6b3.bundle");
  EXPECT_EQ(BundleName("/books/a.b.epub"), "a.b~37581491.bundle");
  // A name that does not end in .epub keeps its whole name.
  EXPECT_EQ(BundleName("/books/notes.txt"), "notes.txt~2cd775c8.bundle");
}

TEST(BundleName, IgnoresTheCaseOfThePathAsACardDoes) {
  EXPECT_EQ(BundleName("/books/dune.EPUB"), "dune~5dc9a6b3.bundle");
  EXPECT_EQ(BundleName("/BOOKS/Dune.Epub"), "Dune~5dc9a6b3.bundle");
}

TEST(BundleName, TellsApartTwoEpubsOfOneNameInTwoFolders) {
  EXPECT_EQ(BundleName("/books/sf/Dune.epub"), "Dune~256a2daf.bundle");
  EXPECT_NE(BundleName("/books/sf/Dune.epub"), BundleName("/books/Dune.epub"));
}

TEST(BundleName, CutsALongNameBetweenTwoCharacters) {
  std::string accents;
  for (int i = 0; i < 40; ++i) {
    accents += "\xC3\xA9";  // é, two bytes.
  }
  // 'a' and 31 of the accents are 63 bytes; the 32nd would end past 64.
  const std::string name = BundleName("/books/a" + accents + ".epub");
  EXPECT_EQ(name, "a" + accents.substr(0, 62) + "~298d85f1.bundle");
  EXPECT_LE(name.size(), bn::reader::kBundleNameStart + 16);
}

TEST(BundleName, MakesAPathThatFitsOnTheCardWhateverTheEpubsName) {
  const std::string path = "/books/" + std::string(248, 'x') + ".epub";
  for (const std::string_view folder : {bn::reader::kBundleFolder, bn::reader::kPlaceFolder}) {
    const std::string bundle = std::string(folder) + "/" + BundleName(path);
    EXPECT_TRUE(bn::core::IsStoragePath(bundle)) << bundle;
  }
}

TEST(PicturesPath, IsNamedByTheChecksumInTheBundlesName) {
  using bn::reader::PicturesPath;
  EXPECT_EQ(PicturesPath("/.biblionaut/pictures", "/books/Dune.epub"), "/.biblionaut/pictures/5dc9a6b3");
  EXPECT_EQ(PicturesPath("/p", "/BOOKS/dune.EPUB"), "/p/5dc9a6b3");
  EXPECT_EQ(PicturesPath("/p", "/books/sf/Dune.epub"), "/p/256a2daf");
  EXPECT_EQ(PicturesPath("", "/books/a.b.epub").size(), bn::reader::kPicturesNameBytes);
}

}  // namespace
