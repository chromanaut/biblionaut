#include "epub/toc.h"

#include <algorithm>
#include <array>
#include <expected>

#include "names.h"

namespace bn::epub {

namespace {

// The number of levels of a nav's lists for which TocReader tracks whether an
// item has an entry (itemHasEntry_). Books nest lists less deeply than this.
constexpr int kTrackedLevels = 32;
// The greatest depth of a TocEntry.
constexpr int kMaxDepth = 0xFFFF;

bool IsList(std::string_view local) noexcept { return local == "ol" || local == "ul"; }

// Returns whether a nav element is the table of contents: an attribute named
// type, such as epub:type, has the word "toc". A document can use another
// prefix than "epub:", so any prefix counts.
bool IsTocNav(const XmlAttributes& attributes) noexcept {
  for (std::size_t i = 0; i < attributes.Count(); ++i) {
    if (XmlLocalName(attributes.Name(i)) == "type" && HasWord(attributes.Value(i), "toc")) {
      return true;
    }
  }
  return false;
}

}  // namespace

const char* TocStatusName(TocStatus status) noexcept {
  switch (status) {
    case TocStatus::kOk:
      return "ok";
    case TocStatus::kNotStarted:
      return "not started";
    case TocStatus::kNoToc:
      return "no table of contents";
    case TocStatus::kNotToc:
      return "not a table of contents";
    case TocStatus::kNoMemory:
      return "no memory";
    case TocStatus::kUnreadable:
      return "unreadable";
    case TocStatus::kStopped:
      return "stopped";
  }
  return "unknown";
}

const char* TocKindName(TocKind kind) noexcept {
  switch (kind) {
    case TocKind::kBest:
      return "best";
    case TocKind::kNav:
      return "nav";
    case TocKind::kNcx:
      return "ncx";
  }
  return "unknown";
}

TocStatus TocReader::End(TocStatus status) noexcept {
  running_ = false;
  status_ = status;
  return status;
}

TocStatus TocReader::Begin(const Package& package, core::BlockFile& entries, ZipEntryReader& reader, XmlParser& xml,
                           TocHandler& handler, TocKind kind) noexcept {
  package_ = &package;
  entriesFile_ = &entries;
  reader_ = &reader;
  xml_ = &xml;
  handler_ = &handler;
  ncxNext_ = false;
  beginNcx_ = false;
  kind_ = TocKind::kBest;
  cutShort_ = false;
  stopped_ = false;
  entries_ = 0;
  ownPath_.Clear();
  depth_ = 0;
  tableDepth_ = 0;
  foundTable_ = false;
  level_ = 0;
  captureDepth_ = 0;
  itemHasEntry_ = 0;
  // Clear the label of the previous read. It would otherwise affect text before
  // the first entry of this file.
  BeginEntry(0);
  pending_ = false;

  const ZipEntry* entry = nullptr;
  if (kind != TocKind::kNcx && package.Nav() != nullptr) {
    entry = package.Nav();
    kind_ = TocKind::kNav;
    ncxNext_ = kind == TocKind::kBest && package.Ncx() != nullptr;
  } else if (kind != TocKind::kNav && package.Ncx() != nullptr) {
    entry = package.Ncx();
    kind_ = TocKind::kNcx;
  }
  if (entry == nullptr) {
    return End(TocStatus::kNoToc);
  }

  // Read the file's own path, which Package does not keep. Its folder is the
  // base for the links in the file.
  std::array<char, kMaxBookPath> name{};
  // Package found the entry by a name of at most kMaxBookPath bytes, so a
  // longer name means damage.
  const std::expected<std::size_t, ZipStatus> length = ReadZipEntryName(entries, *entry, name);
  if (!length || *length > name.size() || reader.Open(entries, *entry) != ZipStatus::kOk) {
    return End(TocStatus::kUnreadable);
  }
  ownPath_.Append(std::string_view(name.data(), *length));

  // SpineIndexOf() compares a link with every file of the manifest, and a start
  // tag has at most one link. So a limit on the tags of a step also limits the
  // comparisons. The parser treats a limit of 0 as 1.
  const std::size_t tagsPerStep = Package::kComparesPerStep / std::max<std::size_t>(package.ManifestItems(), 1);
  if (xml.Begin(reader, *this, tagsPerStep) != XmlStatus::kOk) {
    return End(TocStatus::kNoMemory);  // Here, Begin() fails only if the parser's memory is too small.
  }
  running_ = true;
  status_ = TocStatus::kOk;
  return status_;
}

bool TocReader::Step() noexcept {
  if (!running_) {
    return false;
  }
  if (beginNcx_) {
    // This step only opens the NCX. The NCX then determines the outcome.
    return Begin(*package_, *entriesFile_, *reader_, *xml_, *handler_, TocKind::kNcx) == TocStatus::kOk;
  }
  if (xml_->Step()) {
    return true;
  }
  const XmlStatus ended = xml_->Status();
  if (ncxNext_ && entries_ == 0 && !stopped_ && ended != XmlStatus::kStopped && ended != XmlStatus::kNoMemory &&
      ended != XmlStatus::kSourceFailed) {
    // The nav has no entries, so read the NCX instead. Begin it in the next
    // step, so that no step both parses and opens a file.
    beginNcx_ = true;
    return true;
  }
  switch (ended) {
    case XmlStatus::kOk:
      (void)End(foundTable_ ? TocStatus::kOk : TocStatus::kNotToc);
      break;
    case XmlStatus::kStopped:
      (void)End(TocStatus::kStopped);
      break;
    case XmlStatus::kNoMemory:
      (void)End(TocStatus::kNoMemory);
      break;
    case XmlStatus::kSourceFailed:
      (void)End(TocStatus::kUnreadable);
      break;
    default:
      // An XML error.
      cutShort_ = entries_ > 0;
      (void)End(cutShort_ ? TocStatus::kOk : TocStatus::kNotToc);
      break;
  }
  return false;
}

TocStatus TocReader::Read(const Package& package, core::BlockFile& entries, ZipEntryReader& reader, XmlParser& xml,
                          TocHandler& handler, TocKind kind) noexcept {
  if (Begin(package, entries, reader, xml, handler, kind) == TocStatus::kOk) {
    while (Step()) {
    }
  }
  return status_;
}

void TocReader::BeginEntry(int depth) noexcept {
  pending_ = true;
  hasLabel_ = false;
  hasTarget_ = false;
  pendingDepth_ = static_cast<std::uint16_t>(std::clamp(depth, 0, kMaxDepth));
  document_ = Package::kNotInSpine;
  label_.Clear();
  fragment_.Clear();
}

void TocReader::SetTarget(std::string_view reference) noexcept {
  hasTarget_ = true;
  std::array<char, kMaxBookPath> path{};
  const std::size_t length = ResolveBookPath(BookDirectory(ownPath_.View()), reference, path);
  std::string_view file(path.data(), length);
  if (length == 0 && reference.starts_with('#')) {
    file = ownPath_.View();  // The link leads to a place in this file.
  }
  document_ = file.empty() ? Package::kNotInSpine : package_->SpineIndexOf(file);
  if (document_ == Package::kNotInSpine) {
    return;
  }
  std::array<char, kMaxFragment> fragment{};
  fragment_.Append(std::string_view(fragment.data(), ReferenceFragment(reference, fragment)));
}

void TocReader::Emit() noexcept {
  pending_ = false;
  label_.RemoveTrailingSpace();
  ++entries_;
  const TocEntry entry{.label = label_.View(),
                       .labelCut = label_.Truncated(),
                       .depth = pendingDepth_,
                       .document = document_,
                       .fragment = fragment_.View()};
  if (!handler_->OnEntry(entry)) {
    stopped_ = true;
    xml_->Stop();
  }
}

void TocReader::OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept {
  ++depth_;
  if (stopped_) {
    return;  // The parser may still report the end of the current element.
  }
  const std::string_view local = XmlLocalName(name);
  if (kind_ == TocKind::kNcx) {
    StartInNcx(local, attributes);
  } else {
    StartInNav(local, attributes);
  }
}

void TocReader::StartInNcx(std::string_view local, const XmlAttributes& attributes) noexcept {
  if (tableDepth_ == 0) {
    if (local == "navMap" && !foundTable_) {
      tableDepth_ = depth_;
      foundTable_ = true;
      level_ = 0;
    }
    return;
  }
  if (local == "navPoint") {
    // Pass on the entry above this navPoint, if it is still pending.
    if (pending_) {
      Emit();
    }
    BeginEntry(level_);
    ++level_;
    return;
  }
  // The label is the entry's first `text` element, and the link is its first
  // `content` element. TocReader also captures text outside the navPoints, such
  // as a note about the map, and discards it when the next entry begins.
  if (local == "text" && !hasLabel_) {
    hasLabel_ = true;
    captureDepth_ = depth_;
  } else if (local == "content" && !hasTarget_) {
    std::string_view source;
    if (attributes.Find("src", source)) {
      SetTarget(source);
    }
  }
}

void TocReader::StartInNav(std::string_view local, const XmlAttributes& attributes) noexcept {
  if (tableDepth_ == 0) {
    if (local == "nav" && !foundTable_ && IsTocNav(attributes)) {
      tableDepth_ = depth_;
      foundTable_ = true;
      level_ = 0;
    }
    return;
  }
  if (captureDepth_ != 0) {
    // The text of any element inside a label belongs to the label. A link
    // inside a span gives the entry its target.
    std::string_view reference;
    if (local == "a" && pending_ && !hasTarget_ && attributes.Find("href", reference)) {
      SetTarget(reference);
    }
    return;
  }
  if (IsList(local)) {
    ++level_;
    return;
  }
  if (level_ == 0) {
    return;  // Not in a list yet, but in the table's heading, for example.
  }
  const std::uint32_t bit = level_ <= kTrackedLevels ? std::uint32_t{1} << static_cast<unsigned>(level_ - 1) : 0;
  if (local == "li") {
    itemHasEntry_ &= ~bit;
    return;
  }
  if (local == "a") {
    BeginEntry(level_ - 1);
    std::string_view reference;
    if (attributes.Find("href", reference)) {
      SetTarget(reference);
    }
    captureDepth_ = depth_;
  } else if (local == "span" && (itemHasEntry_ & bit) == 0) {
    // A heading without a link.
    BeginEntry(level_ - 1);
    captureDepth_ = depth_;
  }
}

void TocReader::OnEndElement(std::string_view name) noexcept {
  const std::string_view local = XmlLocalName(name);
  if (!stopped_ && tableDepth_ != 0) {
    if (captureDepth_ == depth_) {
      // The label ends. In a nav, the entry ends with it.
      captureDepth_ = 0;
      if (kind_ == TocKind::kNav && pending_) {
        if (level_ >= 1 && level_ <= kTrackedLevels) {
          itemHasEntry_ |= std::uint32_t{1} << static_cast<unsigned>(level_ - 1);
        }
        Emit();
      }
    } else if (captureDepth_ == 0) {
      if (kind_ == TocKind::kNcx && local == "navPoint") {
        if (pending_) {
          Emit();  // The entry has no entries under it.
        }
        --level_;
      } else if (kind_ == TocKind::kNav && IsList(local)) {
        --level_;
      }
    }
    if (depth_ == tableDepth_) {
      tableDepth_ = 0;
    }
  }
  --depth_;
}

void TocReader::OnText(std::string_view text) noexcept {
  if (captureDepth_ != 0) {
    label_.AppendCollapsed(text);
  }
}

// Called for an entity that the parser did not expand. Tables of contents use
// the no-break space. TocReader ignores the others.
void TocReader::OnEntity(std::string_view name) noexcept {
  if (name == "nbsp") {
    OnText(" ");
  }
}

}  // namespace bn::epub
