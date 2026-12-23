#include "epub/toc.h"

#include <algorithm>
#include <array>

#include "names.h"

namespace bn::epub {

namespace {

// How many levels of a nav's lists TocReader tracks separately when it
// decides whether a span is an entry. Books do not nest lists that deep.
constexpr int kTrackedLevels = 32;
// The greatest depth that TocReader reports for an entry.
constexpr int kMaxDepth = 0xFFFF;

bool IsList(std::string_view local) noexcept { return local == "ol" || local == "ul"; }

// Whether a nav element marks itself as the table of contents: an attribute
// called type, with whatever prefix the document assigned to EPUB's names (it
// is always "epub:"), has "toc" among its words.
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
  // Clear any entry left from the previous reading: a label captured there
  // would decide whether text before this file's first entry counts as one.
  BeginEntry(0);
  pending_ = false;

  const ZipEntry* entry = nullptr;
  if (kind != TocKind::kNcx && package.Nav() != nullptr) {
    entry = package.Nav();
    kind_ = TocKind::kNav;
    // Asked for the best of the two, TocReader reads the NCX after a nav
    // that gives it no entry.
    ncxNext_ = kind == TocKind::kBest && package.Ncx() != nullptr;
  } else if (kind != TocKind::kNav && package.Ncx() != nullptr) {
    entry = package.Ncx();
    kind_ = TocKind::kNcx;
  }
  if (entry == nullptr) {
    return End(TocStatus::kNoToc);
  }

  // The file's own path, which Package did not keep: TocReader resolves the
  // file's links from the directory that holds it.
  std::array<char, kMaxBookPath> name{};
  std::size_t length = 0;
  ZipStatus opened = ReadZipEntryName(entries, *entry, name, length);
  if (opened == ZipStatus::kOk && length > name.size()) {
    opened = ZipStatus::kDamaged;  // Package found the entry by a name that fits.
  }
  if (opened == ZipStatus::kOk) {
    opened = reader.Open(entries, *entry);
  }
  if (opened != ZipStatus::kOk) {
    return End(TocStatus::kUnreadable);
  }
  ownPath_.Append(std::string_view(name.data(), length));

  // SpineIndexOf() compares a link with every file of the manifest, and
  // TocReader looks up at most one link for a start tag. So the limit on tags
  // holds a step to as many comparisons as a step of Package makes. The parser
  // counts a limit of 0 as 1.
  const std::size_t tagsPerStep = Package::kComparesPerStep / std::max<std::size_t>(package.ManifestItems(), 1);
  if (xml.Begin(reader, *this, tagsPerStep) != XmlStatus::kOk) {
    return End(TocStatus::kNoMemory);  // The only thing that can stop a parser from beginning.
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
    // The step after the nav's last: it opens the NCX and parses nothing.
    // However the reading of the NCX begins and ends is how this reading
    // ends.
    return Begin(*package_, *entriesFile_, *reader_, *xml_, *handler_, TocKind::kNcx) == TocStatus::kOk;
  }
  if (xml_->Step()) {
    return true;
  }
  const XmlStatus ended = xml_->Status();
  if (ncxNext_ && entries_ == 0 && !stopped_ && ended != XmlStatus::kStopped && ended != XmlStatus::kNoMemory &&
      ended != XmlStatus::kSourceFailed) {
    // The nav has no table of contents, has one with no entry, or stopped
    // being XML before its first entry. The handler has received nothing,
    // so TocReader reads the book's NCX in its place, beginning in the next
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
      // The file is not XML from here on. TocReader keeps the entries that
      // it passed before that.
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
    file = ownPath_.View();  // A place in the table of contents' own file.
  }
  document_ = file.empty() ? Package::kNotInSpine : package_->SpineIndexOf(file);
  if (document_ == Package::kNotInSpine) {
    return;  // With no document, a place within it means nothing.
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
    return;  // The parser may still report the end of the element it was in.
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
    // An entry goes to the handler before the entries under it: if the entry
    // that this one is under has not gone yet, it goes now.
    if (pending_) {
      Emit();
    }
    BeginEntry(level_);
    ++level_;
    return;
  }
  // The label is the entry's first text, and the target its first content.
  // (TocReader also captures what the map holds outside every point, such as
  // a note about the map itself, and drops it when the next entry begins.)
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
    // The first nav that marks itself as the table of contents.
    if (local == "nav" && !foundTable_ && IsTocNav(attributes)) {
      tableDepth_ = depth_;
      foundTable_ = true;
      level_ = 0;
    }
    return;
  }
  if (captureDepth_ != 0) {
    // Inside a label: whatever this element is, its text belongs to the
    // label. A link inside a heading that had no link gives the heading a
    // target.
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
    return;  // Not in the list yet: the table's heading, for example.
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
    // A heading with no link, in place of a link.
    BeginEntry(level_ - 1);
    captureDepth_ = depth_;
  }
}

void TocReader::OnEndElement(std::string_view name) noexcept {
  const std::string_view local = XmlLocalName(name);
  if (!stopped_ && tableDepth_ != 0) {
    if (captureDepth_ == depth_) {
      // The end of a label. In a nav, that is the end of the entry.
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
          Emit();  // No entry under it triggered this sooner.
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

// An entity that the parser did not expand. The one that appears is the
// no-break space; TocReader ignores any other.
void TocReader::OnEntity(std::string_view name) noexcept {
  if (name == "nbsp") {
    OnText(" ");
  }
}

}  // namespace bn::epub
