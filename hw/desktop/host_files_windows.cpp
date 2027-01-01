// Implements desktop/host_files.h on Windows. It uses the C library's
// wide-character calls, which accept a UTF-16 path and set errno as on the
// other systems. It uses the Windows API to read and write at an offset, as
// pread and pwrite do elsewhere, and to list a directory, because that
// describes each entry too.

#ifndef NOMINMAX
#define NOMINMAX  // Windows' min and max macros would hide std::min and std::max.
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <windows.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>

#include "desktop/host_files.h"

namespace bn::hw::host {

namespace {

// Converts `path` to UTF-16 for the Windows API. Returns false, with errno set,
// if `path` is not valid UTF-8.
bool Wide(const std::string& path, std::wstring& wide) {
  wide.clear();
  if (path.empty()) {
    return true;
  }
  const int size = static_cast<int>(path.size());
  const int length = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(), size, nullptr, 0);
  if (length <= 0) {
    errno = EINVAL;
    return false;
  }
  wide.resize(static_cast<std::size_t>(length));
  ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(), size, wide.data(), length);
  return true;
}

// Converts a name from Windows to UTF-8. Returns false if the name is not valid
// UTF-16, such as a name with half of a surrogate pair.
bool Narrow(const wchar_t* name, std::string& narrow) {
  narrow.clear();
  const int length = ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name, -1, nullptr, 0, nullptr, nullptr);
  if (length <= 0) {
    return false;
  }
  narrow.resize(static_cast<std::size_t>(length));
  ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name, -1, narrow.data(), length, nullptr, nullptr);
  narrow.pop_back();  // The terminating null.
  return true;
}

// Removes the separator at the end of a directory's path, so that the caller
// can open or extend the path. Keeps the separator of a drive's root directory
// ("C:\").
std::wstring WithoutTrailingSeparator(std::wstring path) {
  while (path.size() > 1 && (path.back() == L'\\' || path.back() == L'/') && !(path.size() == 3 && path[1] == L':')) {
    path.pop_back();
  }
  return path;
}

Entry EntryOf(const struct _stat64& found) {
  return Entry{.isDirectory = (found.st_mode & _S_IFMT) == _S_IFDIR,
               .isFile = (found.st_mode & _S_IFMT) == _S_IFREG,
               .size = static_cast<std::uint64_t>(found.st_size),
               .modified = static_cast<std::int64_t>(found.st_mtime)};
}

// Converts a Windows error code to an errno value.
int ErrnoOf(DWORD error) {
  switch (error) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_NAME:
    case ERROR_BAD_NETPATH:
      return ENOENT;
    case ERROR_DIRECTORY:
      return ENOTDIR;
    case ERROR_ACCESS_DENIED:
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
      return EACCES;
    case ERROR_ALREADY_EXISTS:
    case ERROR_FILE_EXISTS:
      return EEXIST;
    case ERROR_DIR_NOT_EMPTY:
      return ENOTEMPTY;
    case ERROR_DISK_FULL:
    case ERROR_HANDLE_DISK_FULL:
      return ENOSPC;
    default:
      return EIO;
  }
}

// Converts a Windows time, in units of 100 ns since the start of 1601, to
// seconds since the start of 1970.
std::int64_t SecondsOf(const FILETIME& time) {
  constexpr std::int64_t kTicksBefore1970 = 116444736000000000;
  constexpr std::int64_t kTicksPerSecond = 10000000;
  const std::uint64_t ticks = (static_cast<std::uint64_t>(time.dwHighDateTime) << 32U) | time.dwLowDateTime;
  return (static_cast<std::int64_t>(ticks) - kTicksBefore1970) / kTicksPerSecond;
}

// Returns the description of a file or a directory from its Windows attributes.
Entry EntryOf(DWORD attributes, DWORD sizeHigh, DWORD sizeLow, const FILETIME& written) {
  const bool directory = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
  return Entry{.isDirectory = directory,
               .isFile = !directory && (attributes & FILE_ATTRIBUTE_DEVICE) == 0,
               .size = (static_cast<std::uint64_t>(sizeHigh) << 32U) | sizeLow,
               .modified = SecondsOf(written)};
}

// Describes the file or directory at `path`, and follows a link to its target,
// as stat does on the other systems. The C library's stat on Windows describes
// the link itself, even if the link is broken. So this function opens the path,
// which follows a link and fails if it is broken. It requests only the
// attributes, which works for a directory with FILE_FLAG_BACKUP_SEMANTICS, and
// allows all other access to the file meanwhile.
int DescribeWide(const std::wstring& path, Entry& entry) {
  const HANDLE handle = ::CreateFileW(WithoutTrailingSeparator(path).c_str(), FILE_READ_ATTRIBUTES,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                      FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    errno = ErrnoOf(::GetLastError());
    return -1;
  }
  BY_HANDLE_FILE_INFORMATION found = {};
  const bool described = ::GetFileInformationByHandle(handle, &found) != 0;
  const DWORD error = ::GetLastError();
  ::CloseHandle(handle);
  if (!described) {
    errno = ErrnoOf(error);
    return -1;
  }
  entry = EntryOf(found.dwFileAttributes, found.nFileSizeHigh, found.nFileSizeLow, found.ftLastWriteTime);
  return 0;
}

HANDLE HandleOf(int file) { return reinterpret_cast<HANDLE>(::_get_osfhandle(file)); }

// Returns an OVERLAPPED that makes a read or a write start at `offset` in a
// file.
OVERLAPPED At(std::uint64_t offset) {
  OVERLAPPED at = {};
  at.Offset = static_cast<DWORD>(offset & 0xFFFFFFFFU);
  at.OffsetHigh = static_cast<DWORD>(offset >> 32U);
  return at;
}

// The most bytes for one call of ReadFile() or WriteFile(), which accept a
// DWORD.
constexpr std::size_t kMostAtOnce = 1U << 30U;

}  // namespace

int Open(const std::string& path, OpenFor how) noexcept {
  std::wstring wide;
  if (!Wide(path, wide)) {
    return -1;
  }
  int flags = _O_BINARY | _O_NOINHERIT;
  if (how == OpenFor::kMaking) {
    flags |= _O_RDWR | _O_CREAT | _O_TRUNC;
  } else if (how == OpenFor::kChangingOrMaking) {
    flags |= _O_RDWR | _O_CREAT;
  } else if (how == OpenFor::kChanging) {
    flags |= _O_RDWR;
  } else {
    flags |= _O_RDONLY;
  }
  int file = -1;
  const errno_t error = ::_wsopen_s(&file, wide.c_str(), flags, _SH_DENYNO, _S_IREAD | _S_IWRITE);
  if (error != 0) {
    // Windows cannot open a directory as a file, and reports only that access
    // is denied.
    const DWORD attributes = ::GetFileAttributesW(wide.c_str());
    const bool directory = attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    errno = error == EACCES && directory ? EISDIR : error;
    return -1;
  }
  return file;
}

void Close(int file) noexcept { ::_close(file); }

std::int64_t ReadAt(int file, std::span<std::uint8_t> into, std::uint64_t offset) noexcept {
  const HANDLE handle = HandleOf(file);
  std::size_t done = 0;
  while (done < into.size()) {
    OVERLAPPED at = At(offset + done);
    const auto ask = static_cast<DWORD>(std::min(into.size() - done, kMostAtOnce));
    DWORD count = 0;
    if (::ReadFile(handle, into.data() + done, ask, &count, &at) == 0) {
      const DWORD error = ::GetLastError();
      if (error == ERROR_HANDLE_EOF) {
        break;  // The end of the file.
      }
      errno = ErrnoOf(error);
      return -1;
    }
    if (count == 0) {
      break;
    }
    done += count;
  }
  return static_cast<std::int64_t>(done);
}

int WriteAt(int file, std::span<const std::uint8_t> from, std::uint64_t offset) noexcept {
  const HANDLE handle = HandleOf(file);
  std::size_t done = 0;
  while (done < from.size()) {
    OVERLAPPED at = At(offset + done);
    const auto ask = static_cast<DWORD>(std::min(from.size() - done, kMostAtOnce));
    DWORD count = 0;
    if (::WriteFile(handle, from.data() + done, ask, &count, &at) == 0) {
      errno = ErrnoOf(::GetLastError());
      return -1;
    }
    if (count == 0) {
      errno = EIO;  // The call wrote nothing and did not report a reason.
      return -1;
    }
    done += count;
  }
  return 0;
}

int Sync(int file) noexcept { return ::_commit(file); }

int Describe(int file, Entry& entry) noexcept {
  struct _stat64 found = {};
  if (::_fstat64(file, &found) != 0) {
    return -1;
  }
  entry = EntryOf(found);
  return 0;
}

int Describe(const std::string& path, Entry& entry) noexcept {
  std::wstring wide;
  return Wide(path, wide) ? DescribeWide(wide, entry) : -1;
}

int MakeDirectory(const std::string& path) noexcept {
  std::wstring wide;
  return Wide(path, wide) ? ::_wmkdir(wide.c_str()) : -1;
}

int RemoveFile(const std::string& path) noexcept {
  std::wstring wide;
  return Wide(path, wide) ? ::_wunlink(wide.c_str()) : -1;
}

int RemoveEmptyDirectory(const std::string& path) noexcept {
  std::wstring wide;
  return Wide(path, wide) ? ::_wrmdir(wide.c_str()) : -1;
}

int Rename(const std::string& from, const std::string& to) noexcept {
  std::wstring wideFrom;
  std::wstring wideTo;
  return Wide(from, wideFrom) && Wide(to, wideTo) ? ::_wrename(wideFrom.c_str(), wideTo.c_str()) : -1;
}

struct Listing::Place {
  HANDLE search = INVALID_HANDLE_VALUE;
  WIN32_FIND_DATAW found = {};
  bool waiting = false;  // Whether `found` holds an entry that Next() has not returned yet.
  std::wstring directory;
};

Listing::Listing(std::unique_ptr<Place> place) : place_(std::move(place)) {}

Listing::~Listing() { ::FindClose(place_->search); }

std::unique_ptr<Listing> Listing::Open(const std::string& path) {
  auto place = std::make_unique<Place>();
  if (!Wide(path, place->directory)) {
    return nullptr;
  }
  place->directory = WithoutTrailingSeparator(place->directory);
  const std::wstring pattern = place->directory + L"\\*";
  place->search = ::FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &place->found, FindExSearchNameMatch, nullptr,
                                     FIND_FIRST_EX_LARGE_FETCH);
  if (place->search == INVALID_HANDLE_VALUE) {
    errno = ErrnoOf(::GetLastError());  // Possibly because `path` is a file.
    return nullptr;
  }
  place->waiting = true;
  return std::unique_ptr<Listing>(new Listing(std::move(place)));
}

bool Listing::Next(std::string& name, Entry& entry) {
  errno = 0;
  if (!place_->waiting && ::FindNextFileW(place_->search, &place_->found) == 0) {
    const DWORD error = ::GetLastError();
    if (error != ERROR_NO_MORE_FILES) {
      errno = ErrnoOf(error);
    }
    return false;
  }
  place_->waiting = false;
  const WIN32_FIND_DATAW& found = place_->found;
  entry = Entry{};
  if (!Narrow(static_cast<const wchar_t*>(found.cFileName), name)) {
    return true;  // No card can hold this name, so the entry stays empty.
  }
  if ((found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
    // Describe the target of a link, if it exists, as the other systems do.
    const std::wstring linked = place_->directory + L"\\" + static_cast<const wchar_t*>(found.cFileName);
    if (DescribeWide(linked, entry) != 0) {
      entry = Entry{};
    }
    return true;
  }
  entry = EntryOf(found.dwFileAttributes, found.nFileSizeHigh, found.nFileSizeLow, found.ftLastWriteTime);
  return true;
}

}  // namespace bn::hw::host
