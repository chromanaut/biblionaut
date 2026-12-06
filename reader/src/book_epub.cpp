#include "reader/book_epub.h"

#include "core/storage.h"

namespace bn::reader {

namespace {

constexpr std::string_view kBundleEnding = ".bundle";
constexpr std::string_view kBookEnding = ".epub";
constexpr std::string_view kBooks = "/books";

}  // namespace

bool NextEpubPath(std::string_view bundlePath, std::size_t& at, std::string& path) noexcept {
  const std::size_t slash = bundlePath.rfind('/');
  const std::string_view folder = slash == std::string_view::npos ? std::string_view() : bundlePath.substr(0, slash);
  std::string_view stem = slash == std::string_view::npos ? bundlePath : bundlePath.substr(slash + 1);
  if (stem.ends_with(kBundleEnding)) {
    stem.remove_suffix(kBundleEnding.size());
  }
  if (stem.empty()) {
    path.clear();
    return false;
  }
  std::size_t dashes = 0;
  for (const char ch : stem) {
    dashes += ch == '-' ? 1 : 0;
  }
  std::string beside(folder);
  beside.append("/").append(stem).append(kBookEnding);
  // Beside the bundle; then in /books and at the top, each with the whole
  // name and then with each '-' in turn taken for where a folder's name
  // ended.
  const std::size_t ways = 1 + dashes;
  const std::size_t names = 1 + (2 * ways);
  while (at < names) {
    const std::size_t which = at++;
    if (which == 0) {
      path = beside;
    } else {
      const std::size_t within = (which - 1) % ways;
      path = (which - 1) < ways ? kBooks : std::string_view();
      path.push_back('/');
      std::size_t seen = 0;
      for (const char ch : stem) {
        const bool ends = ch == '-' && ++seen == within;
        path.push_back(ends ? '/' : ch);
      }
      path.append(kBookEnding);
      if (path == beside) {
        continue;  // Looked at already.
      }
    }
    if (core::IsStoragePath(path)) {
      return true;
    }
  }
  path.clear();
  return false;
}

}  // namespace bn::reader
