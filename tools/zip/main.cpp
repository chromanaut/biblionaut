// bn-zip: lists, checks and extracts the entries of a ZIP file, such as an
// EPUB, with the code that the firmware uses to read one: the same ZIP
// reader, through the same kind of file object with the same 4 KB buffer.
//
// It opens the file twice, once for the directory and once for the entries.
// With one file object for both, every move from an entry back to the
// directory would read a block of the file again.

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <string>
#include <string_view>

#include "core/metrics.h"
#include "epub/zip.h"
#include "support/open_zip.h"
#include "support/text.h"

namespace {

using bn::epub::ZipArchive;
using bn::epub::ZipEntry;
using bn::epub::ZipStatus;
using bn::tools::OpenZip;
using bn::tools::Printable;

void PrintUsage(const char* program) {
  std::fprintf(stderr,
               "usage: %s list FILE\n"
               "       %s check FILE\n"
               "       %s cat FILE NAME\n"
               "\n"
               "Reads a ZIP file, such as an EPUB, the way the firmware does.\n"
               "\n"
               "  list   prints a line for each entry: its checksum, its size, its compressed\n"
               "         size, its compression method, its flags and its name\n"
               "  check  reads every entry to its end, checks its size and checksum, and\n"
               "         looks each one up by name; then reports the cost in reads of the file\n"
               "  cat    writes the entry called NAME to standard output\n"
               "\n"
               "In a name, a backslash and any byte below a space are printed as \\xNN.\n"
               "Exits with 0 if all went well, 1 if the file or an entry could not be read.\n",
               program, program, program);
}

std::string MethodName(const ZipEntry& entry) {
  if (entry.method == bn::epub::kZipStored) {
    return "stored";
  }
  if (entry.method == bn::epub::kZipDeflated) {
    return "deflated";
  }
  return "method-" + std::to_string(entry.method);
}

int List(OpenZip& zip) {
  ZipArchive::Cursor cursor;
  bool allRead = true;
  for (;;) {
    ZipEntry entry;
    const ZipStatus status = zip.archive.Next(cursor, entry, zip.name);
    if (status == ZipStatus::kEnd) {
      break;
    }
    if (status != ZipStatus::kOk && status != ZipStatus::kUnsupported) {
      std::fprintf(stderr, "error: cannot read the ZIP directory: %s\n", bn::epub::ZipStatusName(status));
      return 1;
    }
    const std::string name = Printable(std::string_view(zip.name.data(), entry.nameLength));
    if (status == ZipStatus::kUnsupported) {
      std::printf("-------- %10s %10s %-9s %04x %s\n", "?", "?", "zip64", static_cast<unsigned>(entry.flags),
                  name.c_str());
      allRead = false;
      continue;
    }
    std::printf("%08x %10u %10u %-9s %04x %s\n", static_cast<unsigned>(entry.crc32), static_cast<unsigned>(entry.size),
                static_cast<unsigned>(entry.compressedSize), MethodName(entry).c_str(),
                static_cast<unsigned>(entry.flags), name.c_str());
  }
  return allRead ? 0 : 1;
}

int Check(OpenZip& zip) {
  const auto start = std::chrono::steady_clock::now();
  ZipArchive::Cursor cursor;
  std::array<std::uint8_t, 4096> part{};
  std::uint32_t count = 0;
  std::uint32_t failed = 0;
  std::uint64_t bytesOut = 0;
  std::uint64_t bytesIn = 0;
  for (;;) {
    ZipEntry entry;
    ZipStatus status = zip.archive.Next(cursor, entry, zip.name);
    if (status == ZipStatus::kEnd) {
      break;
    }
    if (status != ZipStatus::kOk && status != ZipStatus::kUnsupported) {
      std::printf("FAILED  cannot read the ZIP directory: %s\n", bn::epub::ZipStatusName(status));
      ++failed;
      break;
    }
    ++count;
    const std::string_view name(zip.name.data(), entry.nameLength);
    if (status == ZipStatus::kOk) {
      status = zip.reader.Open(zip.entries, entry);
    }
    if (status == ZipStatus::kOk) {
      for (;;) {
        const std::ptrdiff_t read = zip.reader.Read(part);
        if (read <= 0) {
          break;
        }
        bytesOut += static_cast<std::uint64_t>(read);
      }
      status = zip.reader.Status();
      bytesIn += entry.compressedSize;
    }
    // The other way to reach an entry: by its name. The lookup must find the
    // same entry, unless another entry has the same name in some case of its
    // ASCII letters (ZipArchive::Find()).
    if (status == ZipStatus::kOk) {
      const std::expected<ZipEntry, ZipStatus> found = zip.archive.Find(name);
      if (!found) {
        status = found.error();
      } else if (found->headerOffset != entry.headerOffset) {
        std::printf("note    another entry has the same name, in some case: %s\n", Printable(name).c_str());
      }
    }
    if (status != ZipStatus::kOk) {
      std::printf("FAILED  %s: %s\n", bn::epub::ZipStatusName(status), Printable(name).c_str());
      ++failed;
    }
  }
  const double milliseconds =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  std::printf("%u entries, %u failed; %llu bytes read from %llu in the file, in %.1f ms\n",
              static_cast<unsigned>(count), static_cast<unsigned>(failed), static_cast<unsigned long long>(bytesOut),
              static_cast<unsigned long long>(bytesIn), milliseconds);
  std::array<char, 1024> metrics{};
  bn::core::DefaultMetrics().FormatLine(metrics);
  std::printf("%s\n", metrics.data());
  return failed == 0 ? 0 : 1;
}

int Cat(OpenZip& zip, const std::string& name) {
  const std::expected<ZipEntry, ZipStatus> entry = zip.archive.Find(name);
  ZipStatus status = entry ? zip.reader.Open(zip.entries, *entry) : entry.error();
  if (status == ZipStatus::kOk) {
    std::array<std::uint8_t, 4096> part{};
    for (;;) {
      const std::ptrdiff_t read = zip.reader.Read(part);
      if (read <= 0) {
        break;
      }
      if (std::fwrite(part.data(), 1, static_cast<std::size_t>(read), stdout) != static_cast<std::size_t>(read)) {
        std::fprintf(stderr, "error: cannot write the output\n");
        return 1;
      }
    }
    status = zip.reader.Status();
  }
  if (status != ZipStatus::kOk) {
    std::fprintf(stderr, "error: %s: %s\n", name.c_str(), bn::epub::ZipStatusName(status));
    return 1;
  }
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  const std::string command = argc > 1 ? argv[1] : "";
  const bool wantsName = command == "cat";
  if ((command != "list" && command != "check" && command != "cat") || argc != (wantsName ? 4 : 3)) {
    PrintUsage(argv[0]);
    return 2;
  }
  OpenZip zip(argv[2]);
  if (!zip.Open()) {
    return 1;
  }
  if (command == "list") {
    return List(zip);
  }
  if (command == "check") {
    return Check(zip);
  }
  return Cat(zip, argv[3]);
}
