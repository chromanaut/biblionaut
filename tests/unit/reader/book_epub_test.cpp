#include "reader/book_epub.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace {

using bn::reader::NextEpubPath;

std::vector<std::string> AllPaths(std::string_view bundlePath) {
  std::vector<std::string> paths;
  std::size_t at = 0;
  std::string path;
  while (NextEpubPath(bundlePath, at, path)) {
    paths.push_back(path);
  }
  EXPECT_TRUE(path.empty());
  return paths;
}

TEST(BookEpub, LooksBesideTheBundleThenInBooksThenAtTheTop) {
  EXPECT_EQ(AllPaths("/pages/a.bundle"), (std::vector<std::string>{"/pages/a.epub", "/books/a.epub", "/a.epub"}));
  // A bundle whose name does not end in `.bundle` belongs to the EPUB of its
  // whole name.
  EXPECT_EQ(AllPaths("/pages/a"), (std::vector<std::string>{"/pages/a.epub", "/books/a.epub", "/a.epub"}));
}

TEST(BookEpub, TreatsEachDashInTurnAsTheEndOfAFoldersName) {
  EXPECT_EQ(AllPaths("/pages/core-a-b.bundle"),
            (std::vector<std::string>{"/pages/core-a-b.epub", "/books/core-a-b.epub", "/books/core/a-b.epub",
                                      "/books/core-a/b.epub", "/core-a-b.epub", "/core/a-b.epub", "/core-a/b.epub"}));
}

TEST(BookEpub, ReturnsEachPathOnce) {
  // A bundle in /books is beside the EPUB that is also in /books.
  EXPECT_EQ(AllPaths("/books/a.bundle"), (std::vector<std::string>{"/books/a.epub", "/a.epub"}));
}

TEST(BookEpub, ReturnsNoPathForABundleWithNoName) {
  EXPECT_TRUE(AllPaths("/pages/.bundle").empty());
  EXPECT_TRUE(AllPaths("").empty());
}

}  // namespace
