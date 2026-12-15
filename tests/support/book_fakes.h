#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/byte_source.h"
#include "core/text.h"
#include "epub/book_files.h"

namespace bn::test {

// A book that holds its files in memory and counts the requests made of
// it: how many files the caller opened and which ones, and how many bytes
// the caller read. A path names a file in any case of its ASCII letters, as
// in a ZIP file, so the book holds one file for all the cases of a path.
class FakeBook final : public epub::BookFiles {
 public:
  static constexpr std::size_t kNever = SIZE_MAX;

  void Put(std::string_view path, std::string_view contents) { files_[std::string(path)] = std::string(contents); }
  bool Has(std::string_view path) const { return files_.find(path) != files_.end(); }
  // What the file at `path` holds; nothing if there is none.
  std::string_view Contents(std::string_view path) const {
    const auto found = files_.find(path);
    return found == files_.end() ? std::string_view{} : std::string_view(found->second);
  }
  // Makes the file at `path` fail once the caller has read `bytes` of its
  // bytes, as a damaged entry of a ZIP file does. Pass kNever for a sound file.
  void FailAfter(std::string_view path, std::size_t bytes) { failAfter_[std::string(path)] = bytes; }
  std::size_t FailsAfter(std::string_view path) const {
    const auto found = failAfter_.find(path);
    return found == failAfter_.end() ? kNever : found->second;
  }

  // The fake keeps the path as the caller passed it, not a copy, so a caller
  // that lets the path go before the opening ends reads freed memory, which
  // the sanitizer reports.
  void BeginOpen(std::string_view path) noexcept override {
    opening_ = path;
    stepsLeft_ = std::max<std::size_t>(stepsToOpen, 1);
  }

  [[nodiscard]] bool StepOpen(core::ByteSource*& source) noexcept override {
    source = nullptr;
    if (stepsLeft_ == 0) {
      return false;
    }
    ++openSteps;
    if (--stepsLeft_ > 0) {
      return true;
    }
    ++opens;
    opened.emplace_back(opening_);
    const auto found = files_.find(opening_);
    if (found == files_.end()) {
      return false;
    }
    source_.Start(*this, found->second, FailsAfter(opening_));
    source = &source_;
    return false;
  }

  // How many steps an opening takes, as finding a file in a book of many
  // files does.
  std::size_t stepsToOpen = 1;
  // The openings that ended, with the path of each, and the steps of opening.
  std::size_t opens = 0;
  std::vector<std::string> opened;
  std::size_t openSteps = 0;
  std::uint64_t bytesRead = 0;
  // The most bytes that one read returns. A test sets it below what the caller
  // requests, to try the caller on pieces whose sizes differ from its own.
  std::size_t pieceBytes = kNever;

 private:
  // Orders paths by their bytes, with each ASCII capital as its small letter.
  struct InAnyCase {
    // std::map looks for this name, to find a std::string by a string_view.
    // NOLINTNEXTLINE(readability-identifier-naming)
    using is_transparent = void;
    bool operator()(std::string_view a, std::string_view b) const {
      return std::ranges::lexicographical_compare(a, b, {}, core::AsciiLower, core::AsciiLower);
    }
  };

  class Source final : public core::ByteSource {
   public:
    void Start(FakeBook& book, std::string_view bytes, std::size_t failAfter) {
      book_ = &book;
      bytes_ = bytes;
      failAfter_ = failAfter;
      at_ = 0;
    }
    [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override {
      const std::size_t end = std::min(bytes_.size(), failAfter_);
      if (at_ == end && failAfter_ <= bytes_.size()) {
        return kError;
      }
      const std::size_t count = std::min({dst.size(), end - at_, book_->pieceBytes});
      if (count > 0) {
        std::memcpy(dst.data(), bytes_.data() + at_, count);
      }
      at_ += count;
      book_->bytesRead += count;
      return static_cast<std::ptrdiff_t>(count);
    }

   private:
    FakeBook* book_ = nullptr;
    std::string_view bytes_;
    std::size_t failAfter_ = kNever;
    std::size_t at_ = 0;
  };

  std::map<std::string, std::string, InAnyCase> files_;
  std::string_view opening_;   // The path of the opening in progress,
  std::size_t stepsLeft_ = 0;  // and the steps it still takes: 0 for no opening.
  std::map<std::string, std::size_t, InAnyCase> failAfter_;
  Source source_;
};

}  // namespace bn::test
