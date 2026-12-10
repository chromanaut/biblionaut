#include "core/storage.h"

namespace bn::core {

const char* StorageStatusName(StorageStatus status) noexcept {
  switch (status) {
    case StorageStatus::kOk:
      return "ok";
    case StorageStatus::kAbsent:
      return "absent";
    case StorageStatus::kNotFound:
      return "not found";
    case StorageStatus::kExists:
      return "exists";
    case StorageStatus::kBadPath:
      return "bad path";
    case StorageStatus::kTooManyOpen:
      return "too many open";
    case StorageStatus::kTooBig:
      return "too big";
    case StorageStatus::kNoSpace:
      return "no space";
    case StorageStatus::kFailed:
      return "failed";
  }
  return "unknown";
}

namespace {

// Whether `ch` may be in the name of a file or a directory.
bool IsNameByte(char ch) noexcept {
  constexpr std::string_view kNotInNames = "/\\:*?\"<>|";
  const auto byte = static_cast<unsigned char>(ch);
  return byte >= 0x20 && byte != 0x7F && !kNotInNames.contains(ch);
}

}  // namespace

bool IsStorageName(std::string_view name) noexcept {
  // A path that contains the name has at least a '/' in front of it.
  if (name.empty() || name.size() > Storage::kMaxPath - 1 || name.back() == '.' || name.back() == ' ') {
    return false;
  }
  for (const char ch : name) {
    if (!IsNameByte(ch)) {
      return false;
    }
  }
  return true;
}

bool IsStoragePath(std::string_view path) noexcept {
  if (path.empty() || path.size() > Storage::kMaxPath || path.front() != '/') {
    return false;
  }
  if (path.size() == 1) {
    return true;  // The top directory.
  }
  std::size_t partLength = 0;
  for (std::size_t i = 1; i < path.size(); ++i) {
    const char ch = path[i];
    if (ch == '/') {
      // What came before must be a name: not empty, and not ending in a
      // dot or a space.
      if (partLength == 0 || path[i - 1] == '.' || path[i - 1] == ' ') {
        return false;
      }
      partLength = 0;
      continue;
    }
    if (!IsNameByte(ch)) {
      return false;
    }
    ++partLength;
  }
  // And so must the last part: a path does not end in '/'.
  return partLength > 0 && path.back() != '.' && path.back() != ' ';
}

StorageStatus MakeDirectories(Storage& storage, std::string_view path) noexcept {
  const StorageStatus made = storage.MakeDirectory(path);
  if (made != StorageStatus::kNotFound) {
    return made;
  }
  // A parent is missing: make each level from the top, past those that
  // exist, then the directory itself.
  for (std::size_t at = path.find('/', 1); at != std::string_view::npos; at = path.find('/', at + 1)) {
    std::string_view parent = path;
    parent.remove_suffix(path.size() - at);
    const StorageStatus level = storage.MakeDirectory(parent);
    if (level != StorageStatus::kOk && level != StorageStatus::kExists) {
      return level;
    }
  }
  return storage.MakeDirectory(path);
}

}  // namespace bn::core
