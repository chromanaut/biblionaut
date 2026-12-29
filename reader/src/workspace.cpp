#include "reader/workspace.h"

#include <cstddef>
#include <memory>
#include <new>
#include <span>
#include <utility>

namespace bn::reader {

bool ReaderWorkspace::Reserve(const WorkspaceSizes& sizes) noexcept {
  if (Reserved() || !sizes.Fit()) {
    return false;
  }
  std::unique_ptr<std::byte[]> primary(new (std::nothrow) std::byte[sizes.first]);
  if (!primary) {
    return false;
  }
  std::unique_ptr<std::byte[]> secondary(new (std::nothrow) std::byte[sizes.second]);
  if (!secondary) {
    return false;
  }
  std::unique_ptr<std::byte[]> small(new (std::nothrow) std::byte[sizes.small]);
  if (!small) {
    return false;
  }
  small_ = std::move(small);
  auxiliary_.memory_ = {small_.get(), sizes.small};
  primary_ = std::move(primary);
  secondary_ = std::move(secondary);
  sizes_ = sizes;
  return SwitchTo(Use::kPages);
}

bool ReaderWorkspace::Unreserve() noexcept {
  if (!Empty()) {
    return false;
  }
  split_ = false;
  scratch_.memory_ = {};
  first_.memory_ = {};
  second_.memory_ = {};
  pictureBuffers_.memory_ = {};
  check_.memory_ = {};
  paths_.memory_ = {};
  auxiliary_.memory_ = {};
  small_.reset();
  primary_.reset();
  secondary_.reset();
  sizes_ = {};
  return true;
}

bool ReaderWorkspace::SwitchTo(Use use) noexcept {
  if (!Reserved() || !Empty()) {
    return false;
  }
  const std::span<std::byte> primary(primary_.get(), sizes_.first);
  const std::span<std::byte> secondary(secondary_.get(), sizes_.second);
  const auto split = use == Use::kPages ? sizes_.first : sizes_.importer;
  const auto tail = use == Use::kPages ? sizes_.check : 0;
  split_ = false;
  scratch_.memory_ = {};
  first_.memory_ = primary.first(split);
  paths_.memory_ = primary.subspan(split);
  const auto layout = use == Use::kPages ? sizes_.layout : sizes_.second;
  second_.memory_ = secondary.first(layout);
  pictureBuffers_.memory_ = secondary.subspan(layout, sizes_.second - layout - tail);
  check_.memory_ = secondary.last(tail);
  return true;
}

bool ReaderWorkspace::PrepareDecoder() noexcept {
  // Before the first picture the glyph source may need all of Primary.
  if (!Scratch().Empty() || first_.memory_.empty() || !paths_.memory_.empty()) {
    return false;
  }
  if (!split_) {
    scratch_.memory_ = first_.memory_.first(sizes_.scratch);
    first_.memory_ = first_.memory_.subspan(sizes_.scratch);
    split_ = true;
  }
  return true;
}

bool ReaderWorkspace::RejoinPrimary() noexcept {
  if (!Reserved() || !paths_.memory_.empty() || !first_.Empty() || !scratch_.Empty()) {
    return false;
  }
  split_ = false;
  scratch_.memory_ = {};
  first_.memory_ = {primary_.get(), sizes_.first};
  return true;
}

}  // namespace bn::reader
