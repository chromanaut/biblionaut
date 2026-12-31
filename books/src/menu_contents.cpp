#include "books/menu_contents.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

#include "books/trace_ids.h"
#include "core/log_line.h"
#include "core/trace.h"
#include "core/work_slice.h"
#include "epub/bundle.h"
#include "epub/contents_index.h"

namespace bn::reader {

void MenuContents::Begin(epub::Bundle& bundle, std::size_t chapter) noexcept {
  entries_ = bundle.Book().contents;
  chapters_ = bundle.Book().documents;
  index_.Begin(bundle, chapter);
}

void MenuContents::Forget() noexcept {
  entries_ = 0;
  chapters_ = 0;
  index_.Forget();
}

void MenuContents::ReadUntil(std::uint64_t until) noexcept {
  if (!Reading()) {
    return;
  }
  BN_TRACE_PROFILE_SCOPE(kSpanViewerContents);
  (void)core::RunSlice({clock_, until}, true, [this] { return index_.Step(); });
  if (!Reading() && index_.Status() != epub::BundleStatus::kOk) {
    core::LogLine line;
    line.Text("book: the menu has ")
        .Number(index_.Count())
        .Text(" of the ")
        .Number(entries_)
        .Text(" entries of the contents (")
        .Text(epub::BundleStatusName(index_.Status()))
        .Text(")");
    stream_.SendText(line.View());
  }
}

std::string MenuContents::Label(std::size_t index) noexcept {
  const std::expected<epub::ContentsEntry, epub::BundleStatus> entry = index_.Read(index);
  if (!entry) {
    return {};
  }
  std::array<char, kMostLabelBytes> room{};
  return std::string(index_.ReadLabel(*entry, room).value_or(std::string_view()));
}

std::size_t MenuContents::Depth(std::size_t index) noexcept {
  return index_.Read(index).value_or(epub::ContentsEntry{}).depth;
}

std::optional<MenuContents::Destination> MenuContents::Find(std::size_t index) noexcept {
  core::LogLine line;
  line.Text("book: entry ").Number(index + 1).Text(" of the contents: ");
  const std::expected<Entry, epub::BundleStatus> leading = ReadLeading(index);
  std::array<char, UINT8_MAX> room{};
  const std::expected<std::string_view, epub::BundleStatus> id =
      leading ? index_.ReadId(leading->read, room) : std::unexpected(leading.error());
  std::optional<Destination> found;
  if (!id) {
    line.Text("the viewer could not read it (").Text(epub::BundleStatusName(id.error())).Text(")");
  } else if (leading->read.document >= chapters_) {
    line.Text("it leads to no chapter");
  } else {
    line.Text("chapter ").Number(leading->read.document + 1).Text(id->empty() ? "" : ", at an id");
    found = Destination{.entry = leading->index, .chapter = leading->read.document, .id = std::string(*id)};
  }
  stream_.SendText(line.View());
  return found;
}

std::expected<MenuContents::Entry, epub::BundleStatus> MenuContents::ReadLeading(std::size_t index) noexcept {
  const std::expected<epub::ContentsEntry, epub::BundleStatus> chosen = index_.Read(index);
  if (!chosen) {
    return std::unexpected(chosen.error());
  }
  if (chosen->document < chapters_) {
    return Entry{.index = index, .read = *chosen};
  }
  for (std::size_t under = index + 1; under <= index + kMostUnderHeading && under < index_.Count(); ++under) {
    const std::expected<epub::ContentsEntry, epub::BundleStatus> next = index_.Read(under);
    if (!next) {
      return std::unexpected(next.error());
    }
    if (next->depth <= chosen->depth) {
      break;
    }
    if (next->document < chapters_) {
      return Entry{.index = under, .read = *next};
    }
  }
  return Entry{.index = index, .read = *chosen};
}

}  // namespace bn::reader
