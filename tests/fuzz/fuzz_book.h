#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/block_file.h"
#include "core/inflate.h"
#include "epub/xml.h"
#include "epub/zip.h"
#include "storage_fakes.h"
#include "zip_builder.h"

// The code that the targets that read a book share: a ZIP file in a fake
// storage that counts the reads, the bounds on those reads, and a function that
// builds a ZIP file (docs/fuzzing.md).

namespace bn::fuzz {

// The size of a BlockFile's buffer, as on the device.
inline constexpr std::size_t kBlockBytes = 4096;

// Returns the most bytes that one call may read from storage when it requests
// `wanted` bytes of an entry.
//
// ZipEntryReader reads only what the inflater consumes: MostInputFor() for the
// call, and MostInputFor() for one more byte, which ZipEntryReader requests to
// check that the data ends where the directory says. The result is in whole
// blocks, with one more because the data may start inside a block.
constexpr std::size_t MostStorageFor(std::size_t wanted) noexcept {
  const std::size_t taken = core::Inflater::MostInputFor(wanted) + core::Inflater::MostInputFor(1);
  return (((taken + kBlockBytes - 1) / kBlockBytes) + 1) * kBlockBytes;
}

// The most bytes that a step may read from storage if it parses one chunk of a
// file (XmlParser::kChunkBytes): five blocks.
inline constexpr std::size_t kMostStorageForAStep = MostStorageFor(epub::XmlParser::kChunkBytes);
static_assert(kMostStorageForAStep == 5 * kBlockBytes);

// A ZIP file in storage, opened as the device opens a book: once for the
// directory, and once for the entries.
class Book {
 public:
  explicit Book(std::span<const std::uint8_t> file) {
    storage_.Put("/book.epub", test::FakeStorage::Bytes(file.begin(), file.end()));
    // Fills the window with a pattern, which must never reach the output.
    std::ranges::fill(window_, std::uint8_t{0xA5});
    const bool opened = storage_.Start() == core::StorageStatus::kOk &&
                        directory.Open(storage_, "/book.epub", core::OpenMode::kRead) == core::StorageStatus::kOk &&
                        entries.Open(storage_, "/book.epub", core::OpenMode::kRead) == core::StorageStatus::kOk;
    if (!opened) {
      std::abort();  // The fake storage never fails here.
    }
  }

  // Returns the number of reads of storage so far, to pass to the two functions
  // below.
  std::size_t Mark() const noexcept { return storage_.reads.size(); }
  // Return the number of reads since `mark`, and the bytes that they requested.
  std::size_t ReadsSince(std::size_t mark) const noexcept { return storage_.reads.size() - mark; }
  std::size_t BytesSince(std::size_t mark) const noexcept {
    std::size_t bytes = 0;
    for (std::size_t i = mark; i < storage_.reads.size(); ++i) {
      bytes += storage_.reads[i].size;
    }
    return bytes;
  }

 private:
  test::FakeStorage storage_;
  std::array<std::uint8_t, kBlockBytes> directoryBuffer_{};
  std::array<std::uint8_t, kBlockBytes> entriesBuffer_{};
  std::vector<std::uint8_t> window_ = std::vector<std::uint8_t>(core::Inflater::kWindowBytes);

 public:
  core::BlockFile directory{directoryBuffer_};
  core::BlockFile entries{entriesBuffer_};
  epub::ZipEntryReader reader{window_};
};

// The name and the contents of a file for MakeBook().
using BookFile = std::pair<std::string, std::vector<std::uint8_t>>;

inline std::vector<std::uint8_t> BytesOfText(std::string_view text) { return {text.begin(), text.end()}; }

// Returns a valid ZIP file of `files`, in this order or in reverse, compressed
// or stored, and with or without a comment at its end. A target that tests the
// reader of one file in a book puts the input's bytes into such a ZIP file. If
// the engine changed the bytes of the whole ZIP file, nearly every change would
// fail an entry's checksum, and the input would reach no code after that check.
inline std::vector<std::uint8_t> MakeBook(const std::vector<BookFile>& files, bool deflated, bool reversed,
                                          bool withComment) {
  test::ZipBuilder builder;
  for (std::size_t i = 0; i < files.size(); ++i) {
    const BookFile& file = files[reversed ? files.size() - 1 - i : i];
    builder.Add(file.first, file.second, {.deflate = deflated});
  }
  return builder.Finish(withComment ? BytesOfText("made by a fuzz target, to be read by anything")
                                    : std::vector<std::uint8_t>());
}

}  // namespace bn::fuzz
