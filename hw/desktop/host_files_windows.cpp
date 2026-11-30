// The computer's own files on Windows (desktop/host_files.h): the C
// library's wide-character calls, which take a path as Windows keeps it
// (UTF-16) and set errno as the other systems do; and Windows' own calls
// for reading and writing at a place, which are what pread and pwrite are
// elsewhere, and for listing a directory, which say what each entry is as
// they go.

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

// `path` in UTF-16, as Windows' calls take it. False, with errno set, if
// it is not UTF-8.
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

// A name from Windows in UTF-8; false if it cannot be had so, which a name
// with half of a pair of UTF-16 surrogates cannot.
bool Narrow(const wchar_t* name, std::string& narrow) {
  narrow.clear();
  const int length = ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name, -1, nullptr, 0, nullptr, nullptr);
  if (length <= 0) {
    return false;
  }
  narrow.resize(static_cast<std::size_t>(length));
  ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name, -1, narrow.data(), length, nullptr, nullptr);
  narrow.pop_back();  // The null that ends it.
  return true;
}

// A path naming a directory may end in a separator, which is taken off
// before it is opened or added to; but not the one that is the whole of a
// drive's top directory ("C:\").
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

// What one of Windows' own error codes comes to, as errno has it.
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

// Seconds since 1970 began, of a time as Windows keeps it: in hundreds of
// nanoseconds since 1601 began.
std::int64_t SecondsOf(const FILETIME& time) {
  constexpr std::int64_t kTicksBefore1970 = 116444736000000000;
  constexpr std::int64_t kTicksPerSecond = 10000000;
  const std::uint64_t ticks = (static_cast<std::uint64_t>(time.dwHighDateTime) << 32U) | time.dwLowDateTime;
  return (static_cast<std::int64_t>(ticks) - kTicksBefore1970) / kTicksPerSecond;
}

// What is said of a file or a directory, from what Windows keeps of it.
Entry EntryOf(DWORD attributes, DWORD sizeHigh, DWORD sizeLow, const FILETIME& written) {
  const bool directory = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
  return Entry{.isDirectory = directory,
               .isFile = !directory && (attributes & FILE_ATTRIBUTE_DEVICE) == 0,
               .size = (static_cast<std::uint64_t>(sizeHigh) << 32U) | sizeLow,
               .modified = SecondsOf(written)};
}

// What is at `path`, following a link to what it links to, as stat does on
// the other systems; the C library's stat on Windows says what the link
// itself is, and finds a link to nothing as readily as any other. So the
// path is opened, which follows a link and fails where it leads nowhere,
// for its attributes alone, as a directory can be with backup semantics,
// and sharing everything with whoever else has it open.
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

// Where in a file an OVERLAPPED says a read or a write is to be.
OVERLAPPED At(std::uint64_t offset) {
  OVERLAPPED at = {};
  at.Offset = static_cast<DWORD>(offset & 0xFFFFFFFFU);
  at.OffsetHigh = static_cast<DWORD>(offset >> 32U);
  return at;
}

// The most one call of Windows' reads or writes, which take a DWORD.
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
  } else if (how == OpenFor::kChanging) {
    flags |= _O_RDWR;
  } else {
    flags |= _O_RDONLY;
  }
  int file = -1;
  const errno_t error = ::_wsopen_s(&file, wide.c_str(), flags, _SH_DENYNO, _S_IREAD | _S_IWRITE);
  if (error != 0) {
    // Windows will not open a directory as a file, and says only that it
    // may not.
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
      errno = EIO;  // Nothing written, and no reason given.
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
  bool waiting = false;  // `found` holds an entry not given yet.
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
    errno = ErrnoOf(::GetLastError());  // Among them: it is a file.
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
    return true;  // A name no card could hold, and nothing to look at.
  }
  if ((found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
    // A link: what it links to, as the other systems say, if anything.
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
