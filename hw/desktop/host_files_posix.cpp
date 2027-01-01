// Implements desktop/host_files.h on macOS and Linux.

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <utility>

#include "desktop/host_files.h"

namespace bn::hw::host {

namespace {

Entry EntryOf(const struct stat& found) noexcept {
  return Entry{.isDirectory = S_ISDIR(found.st_mode),
               .isFile = S_ISREG(found.st_mode),
               .size = static_cast<std::uint64_t>(found.st_size),
               .modified = static_cast<std::int64_t>(found.st_mtime)};
}

}  // namespace

int Open(const std::string& path, OpenFor how) noexcept {
  // The flags are the system's own, and signed.
  // NOLINTBEGIN(bugprone-signed-bitwise,hicpp-signed-bitwise,cppcoreguidelines-pro-type-vararg,hicpp-vararg)
  int flags = O_RDONLY;
  if (how == OpenFor::kMaking) {
    flags = O_RDWR | O_CREAT | O_TRUNC;
  } else if (how == OpenFor::kChangingOrMaking) {
    flags = O_RDWR | O_CREAT;
  } else if (how == OpenFor::kChanging) {
    flags = O_RDWR;
  }
  const int file = ::open(path.c_str(), flags | O_CLOEXEC, 0644);
  // NOLINTEND(bugprone-signed-bitwise,hicpp-signed-bitwise,cppcoreguidelines-pro-type-vararg,hicpp-vararg)
  if (file < 0) {
    return -1;
  }
  // These systems can open a directory for reading. Reject it, as Windows does.
  struct stat found = {};
  if (::fstat(file, &found) == 0 && S_ISDIR(found.st_mode)) {
    ::close(file);
    errno = EISDIR;
    return -1;
  }
  return file;
}

void Close(int file) noexcept { ::close(file); }

std::int64_t ReadAt(int file, std::span<std::uint8_t> into, std::uint64_t offset) noexcept {
  std::size_t done = 0;
  while (done < into.size()) {
    const ssize_t count = ::pread(file, into.data() + done, into.size() - done, static_cast<off_t>(offset + done));
    if (count < 0) {
      if (errno == EINTR) {
        continue;
      }
      return -1;
    }
    if (count == 0) {
      break;  // The end of the file.
    }
    done += static_cast<std::size_t>(count);
  }
  return static_cast<std::int64_t>(done);
}

int WriteAt(int file, std::span<const std::uint8_t> from, std::uint64_t offset) noexcept {
  std::size_t done = 0;
  while (done < from.size()) {
    const ssize_t count = ::pwrite(file, from.data() + done, from.size() - done, static_cast<off_t>(offset + done));
    if (count < 0) {
      if (errno == EINTR) {
        continue;
      }
      return -1;
    }
    if (count == 0) {
      errno = EIO;  // The call wrote nothing and did not report a reason.
      return -1;
    }
    done += static_cast<std::size_t>(count);
  }
  return 0;
}

int Sync(int file) noexcept { return ::fsync(file); }

int Describe(int file, Entry& entry) noexcept {
  struct stat found = {};
  if (::fstat(file, &found) != 0) {
    return -1;
  }
  entry = EntryOf(found);
  return 0;
}

int Describe(const std::string& path, Entry& entry) noexcept {
  struct stat found = {};
  if (::stat(path.c_str(), &found) != 0) {
    return -1;
  }
  entry = EntryOf(found);
  return 0;
}

int MakeDirectory(const std::string& path) noexcept { return ::mkdir(path.c_str(), 0755); }
int RemoveFile(const std::string& path) noexcept { return ::unlink(path.c_str()); }
int RemoveEmptyDirectory(const std::string& path) noexcept { return ::rmdir(path.c_str()); }
int Rename(const std::string& from, const std::string& to) noexcept { return std::rename(from.c_str(), to.c_str()); }

struct Listing::Place {
  DIR* stream = nullptr;
  int descriptor = -1;  // The stream's descriptor, relative to which Next() describes each entry.
};

Listing::Listing(std::unique_ptr<Place> place) : place_(std::move(place)) {}

Listing::~Listing() { ::closedir(place_->stream); }

std::unique_ptr<Listing> Listing::Open(const std::string& path) {
  DIR* stream = ::opendir(path.c_str());
  if (stream == nullptr) {
    return nullptr;
  }
  const int descriptor = ::dirfd(stream);
  if (descriptor < 0) {
    const int error = errno;
    ::closedir(stream);
    errno = error;
    return nullptr;
  }
  return std::unique_ptr<Listing>(
      new Listing(std::make_unique<Place>(Place{.stream = stream, .descriptor = descriptor})));
}

bool Listing::Next(std::string& name, Entry& entry) {
  errno = 0;
  // NOLINTNEXTLINE(concurrency-mt-unsafe): safe where each stream has one user, which this one has.
  const struct dirent* item = ::readdir(place_->stream);
  if (item == nullptr) {
    return false;  // errno shows whether this is the end or a failure.
  }
  name = static_cast<const char*>(item->d_name);
  struct stat found = {};
  if (::fstatat(place_->descriptor, static_cast<const char*>(item->d_name), &found, 0) != 0) {
    entry = Entry{};  // A removed entry, or a broken link.
  } else {
    entry = EntryOf(found);
  }
  return true;
}

}  // namespace bn::hw::host
