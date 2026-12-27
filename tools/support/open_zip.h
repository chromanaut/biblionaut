#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "core/block_file.h"
#include "core/inflate.h"
#include "core/storage.h"
#include "epub/zip.h"
#include "support/one_file.h"

namespace bn::tools {

// A ZIP file, such as an EPUB, that a desktop tool opens as the firmware opens
// one: twice, once for its directory and once for the entry being read.
struct OpenZip {
  explicit OpenZip(std::string file) : path(std::move(file)), storage(path) {}

  // Opens the file and finds its directory. If it cannot, it reports why on
  // the standard error and returns false.
  [[nodiscard]] bool Open() {
    const core::StorageStatus started = storage.Start();
    if (started != core::StorageStatus::kOk ||
        directory.Open(storage, "/zip", core::OpenMode::kRead) != core::StorageStatus::kOk ||
        entries.Open(storage, "/zip", core::OpenMode::kRead) != core::StorageStatus::kOk) {
      std::fprintf(stderr, "error: cannot read %s%s\n", path.c_str(),
                   started == core::StorageStatus::kTooBig ? ": it is 4 GB or more" : "");
      return false;
    }
    if (const epub::ZipStatus status = archive.Open(directory); status != epub::ZipStatus::kOk) {
      std::fprintf(stderr, "error: %s: %s\n", path.c_str(), epub::ZipStatusName(status));
      return false;
    }
    return true;
  }

  std::string path;
  OneFile storage;
  alignas(4) std::array<std::uint8_t, 4096> directoryBuffer{};
  alignas(4) std::array<std::uint8_t, 4096> entryBuffer{};
  core::BlockFile directory{directoryBuffer};
  core::BlockFile entries{entryBuffer};
  epub::ZipArchive archive;
  std::vector<std::uint8_t> window = std::vector<std::uint8_t>(core::Inflater::kWindowBytes);
  epub::ZipEntryReader reader{window};
  std::vector<char> name = std::vector<char>(65536);  // Room for the longest name there can be.
};

}  // namespace bn::tools
