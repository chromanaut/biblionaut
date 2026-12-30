#include "epub/package.h"

#include <algorithm>
#include <array>
#include <new>  // IWYU pragma: keep (placement new)
#include <utility>

#include "core/endian.h"
#include "core/flags.h"
#include "core/metrics.h"
#include "core/text.h"
#include "core/trace.h"
#include "epub/trace_ids.h"
#include "names.h"

namespace bn::epub {

namespace {

using core::Has;
using core::With;
using core::Without;

// Packages that Begin() started to read, and those that failed.
core::Counter packagesRead{"packages_read"};
core::Counter packagesFailed{"packages_failed"};

constexpr std::string_view kContainerName = "META-INF/container.xml";
constexpr std::string_view kPackageMediaType = "application/oebps-package+xml";

// The flags that Package records for an item of the manifest, beside its
// numbers.
constexpr std::uint32_t kIsNav = 0x01;           // The package marks it as the EPUB 3 table of contents,
constexpr std::uint32_t kIsCoverImage = 0x02;    // or the cover picture.
constexpr std::uint32_t kWanted = 0x04;          // It is a document of the spine, the cover or a table of contents.
constexpr std::uint32_t kIsNamedAsCover = 0x08;  // Its names say that it is the cover (IsNamedAsCover()).

bool IsPicture(MediaType type) noexcept {
  return type == MediaType::kJpeg || type == MediaType::kPng || type == MediaType::kGif || type == MediaType::kSvg;
}

// Whether `name` has a word that begins with `word`, in any case of ASCII
// letters: no ASCII letter comes directly before it. If `whole`, the word ends
// there too.
bool HasWordFrom(std::string_view name, std::string_view word, bool whole) noexcept {
  for (std::size_t at = 0; at + word.size() <= name.size(); ++at) {
    const std::size_t end = at + word.size();
    if ((at == 0 || !core::IsAsciiLetter(name[at - 1])) &&
        (!whole || end == name.size() || !core::IsAsciiLetter(name[end])) &&
        SameButForCase(std::string_view(name.data() + at, word.size()), word)) {
      return true;
    }
  }
  return false;
}

// Whether the names of a picture say that it is the book's cover: its id or the
// name of its file has a word that begins with "cover", such as "cover",
// "my-cover" or "coverimage". "discover" and "backcover" have none. A picture with
// the word "back" in either name is the back cover.
bool IsNamedAsCover(std::string_view id, std::string_view path) noexcept {
  const std::string_view folder = BookDirectory(path);
  const std::string_view file(path.data() + folder.size(), path.size() - folder.size());
  const auto has = [id, file](std::string_view word, bool whole) {
    return HasWordFrom(id, word, whole) || HasWordFrom(file, word, whole);
  };
  return has("cover", false) && !has("back", true);
}

}  // namespace

const char* PackageStatusName(PackageStatus status) noexcept {
  switch (status) {
    case PackageStatus::kOk:
      return "ok";
    case PackageStatus::kNoContainer:
      return "no container";
    case PackageStatus::kNoPackage:
      return "no package";
    case PackageStatus::kNotPackage:
      return "not a package";
    case PackageStatus::kNoMemory:
      return "no memory";
    case PackageStatus::kUnreadable:
      return "unreadable";
  }
  return "unknown";
}

MediaType MediaTypeOf(std::string_view name) noexcept {
  // The type alone: without parameters ("; charset=utf-8") and without the
  // spaces that a package may leave around it.
  if (const std::size_t end = name.find(';'); end != std::string_view::npos) {
    name.remove_suffix(name.size() - end);
  }
  const auto isSpace = [](char ch) { return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r'; };
  while (!name.empty() && isSpace(name.front())) {
    name.remove_prefix(1);
  }
  while (!name.empty() && isSpace(name.back())) {
    name.remove_suffix(1);
  }
  struct Known {
    std::string_view name;
    MediaType type;
  };
  constexpr std::array<Known, 11> kKnown = {{
      {"application/xhtml+xml", MediaType::kXhtml},
      {"text/html", MediaType::kXhtml},
      // The types of the Open eBook Publication Structure, which EPUB 2
      // allows and books converted from it keep.
      {"text/x-oeb1-document", MediaType::kXhtml},
      {"text/x-oeb1-css", MediaType::kCss},
      {"text/css", MediaType::kCss},
      {"application/x-dtbncx+xml", MediaType::kNcx},
      {"image/jpeg", MediaType::kJpeg},
      {"image/jpg", MediaType::kJpeg},  // Not a media type, but books use it.
      {"image/png", MediaType::kPng},
      {"image/gif", MediaType::kGif},
      {"image/svg+xml", MediaType::kSvg},
  }};
  for (const Known& known : kKnown) {
    if (SameButForCase(name, known.name)) {
      return known.type;
    }
  }
  // Fonts have a dozen media types: "font/otf", "application/x-font-ttf",
  // "application/vnd.ms-opentype", "application/font-sfnt", ...
  for (const std::string_view part : {"font", "opentype", "truetype"}) {
    for (std::size_t at = 0; at + part.size() <= name.size(); ++at) {
      if (SameButForCase(std::string_view(name.data() + at, part.size()), part)) {
        return MediaType::kFont;
      }
    }
  }
  return MediaType::kOther;
}

MediaType MediaTypeOfPath(std::string_view path) noexcept {
  struct Known {
    std::string_view ending;
    MediaType type;
  };
  constexpr std::array<Known, 9> kKnown = {{
      {".xhtml", MediaType::kXhtml},
      {".html", MediaType::kXhtml},
      {".htm", MediaType::kXhtml},
      {".css", MediaType::kCss},
      {".ncx", MediaType::kNcx},
      {".jpg", MediaType::kJpeg},
      {".jpeg", MediaType::kJpeg},
      {".png", MediaType::kPng},
      {".gif", MediaType::kGif},
  }};
  // The file's own name, after the folders it is in: a name that is only an
  // ending (".xhtml") has no kind, in a folder or not.
  std::string_view name = path;
  if (const std::size_t slash = name.rfind('/'); slash != std::string_view::npos) {
    name.remove_prefix(slash + 1);
  }
  for (const Known& known : kKnown) {
    if (name.size() > known.ending.size() &&
        SameButForCase(std::string_view(name.data() + (name.size() - known.ending.size()), known.ending.size()),
                       known.ending)) {
      return known.type;
    }
  }
  return MediaType::kOther;
}

const char* MediaTypeName(MediaType type) noexcept {
  switch (type) {
    case MediaType::kOther:
      return "other";
    case MediaType::kXhtml:
      return "xhtml";
    case MediaType::kCss:
      return "css";
    case MediaType::kNcx:
      return "ncx";
    case MediaType::kJpeg:
      return "jpeg";
    case MediaType::kPng:
      return "png";
    case MediaType::kGif:
      return "gif";
    case MediaType::kSvg:
      return "svg";
    case MediaType::kFont:
      return "font";
  }
  return "unknown";
}

// ---- The handlers for container.xml and for the package file ----

void Package::OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept {
  const std::string_view local = XmlLocalName(name);
  if (stage_ == Stage::kReadContainer) {
    StartInContainer(local, attributes);
    return;
  }
  ++depth_;
  if (depth_ == 1) {
    // The package element, which names the identifier that the book is
    // known by.
    std::string_view unique;
    if (attributes.Find("unique-identifier", unique) && !unique.empty()) {
      uniqueId_ = NameHash(unique);
      hasUniqueId_ = true;
    }
    return;
  }
  if (depth_ == 2) {
    // The parts of a package.
    section_ = local == "metadata"   ? Section::kMetadata
               : local == "manifest" ? Section::kManifest
               : local == "spine"    ? Section::kSpine
                                     : Section::kOther;
    std::string_view toc;
    if (section_ == Section::kSpine && attributes.Find("toc", toc) && !toc.empty()) {
      ncxId_ = NameHash(toc);
      hasNcxId_ = true;
    }
    return;
  }
  if (depth_ < 3) {
    return;
  }
  switch (section_) {
    case Section::kMetadata:
      StartInMetadata(local, attributes);
      break;
    case Section::kManifest:
      if (depth_ == 3 && local == "item") {
        ManifestItem(attributes);
      }
      break;
    case Section::kSpine:
      if (depth_ == 3 && local == "itemref" && KeepsFiles()) {
        SpineReference(attributes);
      }
      break;
    case Section::kOther:
      break;
  }
}

void Package::OnEndElement(std::string_view /*name*/) noexcept {
  if (stage_ != Stage::kReadPackage) {
    return;
  }
  if (capture_ != Capture::kNone && depth_ == captureDepth_) {
    title_.RemoveTrailingSpace();
    author_.RemoveTrailingSpace();
    language_.RemoveTrailingSpace();
    identifier_.RemoveTrailingSpace();
    uniqueIdentifier_.RemoveTrailingSpace();
    capture_ = Capture::kNone;
  }
  namesRead_ = namesRead_ || (depth_ == 2 && section_ == Section::kMetadata) ||
               (capture_ == Capture::kNone && !title_.Empty() && !author_.Empty());
  --depth_;
}

void Package::OnText(std::string_view text) noexcept {
  switch (capture_) {
    case Capture::kNone:
      break;
    case Capture::kTitle:
      title_.AppendCollapsed(text);
      break;
    case Capture::kAuthor:
      author_.AppendCollapsed(text);
      break;
    case Capture::kLanguage:
      language_.AppendCollapsed(text);
      break;
    case Capture::kIdentifier:
      identifier_.AppendCollapsed(text);
      break;
    case Capture::kUniqueIdentifier:
      uniqueIdentifier_.AppendCollapsed(text);
      break;
  }
}

// An entity that the parser did not expand. The one that appears in titles
// is the no-break space; Package ignores any other.
void Package::OnEntity(std::string_view name) noexcept {
  if (name == "nbsp") {
    OnText(" ");
  }
}

void Package::StartInContainer(std::string_view local, const XmlAttributes& attributes) noexcept {
  if (local != "rootfile") {
    return;
  }
  std::string_view fullPath;
  if (!attributes.Find("full-path", fullPath) || fullPath.empty()) {
    return;
  }
  // Take the first rootfile whose media type marks it as a package; failing
  // that, the first rootfile.
  std::string_view type;
  const bool isPackage = attributes.Find("media-type", type) && SameButForCase(type, kPackageMediaType);
  if (packagePath_.Empty() || (isPackage && !foundPackage_)) {
    packagePath_.Clear();
    packagePath_.Append(fullPath);
    foundPackage_ = isPackage;
  }
}

void Package::StartInMetadata(std::string_view local, const XmlAttributes& attributes) noexcept {
  if (capture_ != Capture::kNone) {
    return;  // Inside a title: whatever this element is, its text belongs to the title.
  }
  // Capture the first title, the first creator and the first language that
  // are not empty. Old books capitalize these names.
  if (SameButForCase(local, "title") && title_.Empty()) {
    capture_ = Capture::kTitle;
  } else if (SameButForCase(local, "creator") && author_.Empty()) {
    capture_ = Capture::kAuthor;
  } else if (SameButForCase(local, "language") && language_.Empty()) {
    capture_ = Capture::kLanguage;
  } else if (SameButForCase(local, "identifier")) {
    // Capture the identifier that the package named, the first time it is
    // not empty, and separately the first identifier that is not empty.
    std::string_view id;
    const bool unique = hasUniqueId_ && attributes.Find("id", id) && NameHash(id) == uniqueId_;
    if (unique && uniqueIdentifier_.Empty()) {
      capture_ = Capture::kUniqueIdentifier;
    } else if (identifier_.Empty()) {
      capture_ = Capture::kIdentifier;
    }
  } else if (local == "meta") {
    // EPUB 2's way of naming the cover: <meta name="cover" content="the-id"/>.
    // Some books give the picture's path there.
    std::string_view metaName;
    std::string_view content;
    if (!hasCoverId_ && attributes.Find("name", metaName) && metaName == "cover" &&
        attributes.Find("content", content) && !content.empty()) {
      coverId_ = NameHash(content);
      hasCoverId_ = true;
      std::array<char, kMaxBookPath> path{};
      const std::size_t length = ResolveBookPath(base_, content, path);
      coverIdAsPath_ = length == 0 ? kNoHash : PathHash(std::string_view(path.data(), length));
      if (!KeepsFiles() && pictureCount_ != 0) {
        // The manifest can have listed that picture already.
        coverNamedLate_ = true;
        if (coverClue_ != CoverClue::kMark) {
          coverClue_ = CoverClue::kNone;
          cover_ = {};
          coverPath_.reset();
          coverPicture_ = kNotPicture;
        }
      }
    }
  }
  captureDepth_ = depth_;
}

void Package::ManifestItem(const XmlAttributes& attributes) noexcept {
  std::string_view href;
  (void)attributes.Find("href", href);
  std::array<char, kMaxBookPath> path{};
  const std::size_t length = ResolveBookPath(base_, href, path);
  if (length == 0) {
    return;  // Not a file of the book: the reference points elsewhere, or nowhere at all.
  }
  std::string_view id;
  std::string_view type;
  std::string_view properties;
  std::uint8_t flags = 0;
  // An item with no id gets the hash of an empty id, which no lookup uses.
  (void)attributes.Find("id", id);
  (void)attributes.Find("media-type", type);
  if (attributes.Find("properties", properties)) {
    if (HasWord(properties, "nav")) {
      flags = With(flags, kIsNav);
    }
    if (HasWord(properties, "cover-image")) {
      flags = With(flags, kIsCoverImage);
    }
  }
  // An item that declares no media type has the kind that its name ends in.
  const std::string_view resolved(path.data(), length);
  const MediaType kind = type.empty() ? MediaTypeOfPath(resolved) : MediaTypeOf(type);
  // No screen shows a drawing as the cover, and the manifest may list a picture
  // of the cover after it.
  if (IsPicture(kind) && kind != MediaType::kSvg && IsNamedAsCover(id, resolved)) {
    flags = With(flags, kIsNamedAsCover);
  }
  if (!KeepsFiles()) {
    NoteCover(NameHash(id), PathHash(resolved), kind, flags);
  } else if (!AddItem(NameHash(id), PathHash(resolved), kind, flags)) {
    OutOfMemory();
  }
}

Package::CoverClue Package::ClueOf(std::uint64_t idHash, std::uint64_t pathHash, MediaType type,
                                   std::uint8_t flags) const noexcept {
  if (Has(flags, kIsCoverImage)) {
    return CoverClue::kMark;
  }
  if (!IsPicture(type)) {
    return CoverClue::kNone;  // Some books give the id of the cover's page, not of its picture.
  }
  if (hasCoverId_ && idHash == coverId_) {
    return CoverClue::kId;
  }
  if (pathHash == coverIdAsPath_) {
    return CoverClue::kPath;
  }
  return Has(flags, kIsNamedAsCover) ? CoverClue::kName : CoverClue::kNone;
}

void Package::NoteCover(std::uint64_t idHash, std::uint64_t pathHash, MediaType type, std::uint8_t flags) noexcept {
  // The same choice as ResolveRest() makes among the files that it has kept.
  const bool picture = IsPicture(type);
  const CoverClue clue = ClueOf(idHash, pathHash, type, flags);
  if (clue > coverClue_ && (clue == CoverClue::kMark || !coverNamedLate_)) {
    coverClue_ = clue;
    cover_.type = type;
    coverPath_ = pathHash;
    coverPicture_ = picture ? pictureCount_ : kNotPicture;
  }
  pictureCount_ += picture ? 1 : 0;
}

void Package::SpineReference(const XmlAttributes& attributes) noexcept {
  std::string_view idref;
  if (!attributes.Find("idref", idref) || idref.empty()) {
    return;
  }
  std::string_view linear;
  const bool isLinear = !attributes.Find("linear", linear) || linear != "no";
  if (!AddSpine(NameHash(idref), isLinear)) {
    OutOfMemory();
  }
}

void Package::OutOfMemory() noexcept {
  outOfMemory_ = true;
  xml_->Stop();
}

// ---- The package ----

Package::Package(std::span<std::uint8_t> memory, std::span<std::uint8_t> lent) noexcept { UseMemory(memory, lent); }

std::span<std::uint8_t> Package::UsablePart(std::span<std::uint8_t> memory) noexcept {
  // Align both ends to a boundary that suits either kind of record.
  constexpr std::size_t kAlignment = std::max(alignof(SpineItem), alignof(Item));
  const auto address = reinterpret_cast<std::uintptr_t>(memory.data());  // NOLINT(*-reinterpret-cast): to align it.
  const std::size_t skipped = static_cast<std::size_t>((kAlignment - (address % kAlignment)) % kAlignment);
  if (memory.data() == nullptr || memory.size() <= skipped) {
    return {};
  }
  const std::size_t usable = (memory.size() - skipped) / kAlignment * kAlignment;
  return {memory.data() + skipped, usable};
}

void Package::UseMemory(std::span<std::uint8_t> memory, std::span<std::uint8_t> lent) noexcept {
  Clear();
  stage_ = Stage::kIdle;
  status_ = PackageStatus::kNoContainer;
  const std::span<std::uint8_t> usable = UsablePart(memory);
  const std::span<std::uint8_t> usableLent = UsablePart(lent);
  // The blocks are raw bytes; AddItem() and AddSpine() construct the records
  // in them as they add them.
  spine_ = reinterpret_cast<SpineItem*>(usable.data());                // NOLINT(*-reinterpret-cast)
  itemsEnd_ = reinterpret_cast<Item*>(usable.data() + usable.size());  // NOLINT(*-reinterpret-cast)
  capacityBytes_ = usable.size();
  lent_ = reinterpret_cast<Item*>(usableLent.data());  // NOLINT(*-reinterpret-cast)
  lentItems_ = static_cast<std::uint32_t>(usableLent.size() / sizeof(Item));
}

void Package::ForgetFiles() noexcept {
  if (Reading()) {
    UseMemory({});
    return;
  }
  spine_ = nullptr;
  itemsEnd_ = nullptr;
  capacityBytes_ = 0;
  lent_ = nullptr;
  lentItems_ = 0;
  spineCount_ = 0;
  itemCount_ = 0;
  pictureCount_ = 0;
}

void Package::Clear() noexcept {
  spineCount_ = 0;
  itemCount_ = 0;
  memoryUsed_ = 0;
  cutShort_ = false;
  outOfMemory_ = false;
  unknownSpineItems_ = 0;
  title_.Clear();
  author_.Clear();
  language_.Clear();
  identifier_.Clear();
  uniqueIdentifier_.Clear();
  uniqueId_ = 0;
  hasUniqueId_ = false;
  pictureCount_ = 0;
  packagePath_.Clear();
  cover_ = {};
  nav_ = {};
  ncx_ = {};
  coverId_ = 0;
  coverIdAsPath_ = kNoHash;
  ncxId_ = 0;
  hasCoverId_ = false;
  hasNcxId_ = false;
  coverPicture_ = kNotPicture;
  coverClue_ = CoverClue::kNone;
  coverNamedLate_ = false;
  coverPath_.reset();
  namesRead_ = false;
  cursor_ = {};
  looked_ = 0;
  triedDecoded_ = false;
  resolved_ = 0;
  kept_ = 0;
  wanted_ = 0;
  depth_ = 0;
  section_ = Section::kOther;
  capture_ = Capture::kNone;
  captureDepth_ = 0;
  base_ = {};
  foundPackage_ = false;
}

void Package::EndPart() noexcept {
  // Record the part of the reading that has just ended in the trace.
  // Finding a file and parsing it form one part, and so do the two halves of
  // the matching.
  switch (stage_) {
    case Stage::kIdle:
      break;
    case Stage::kFindContainer:
    case Stage::kReadContainer:
      BN_TRACE_SPAN_SINCE(kSpanPackageContainer, partBegan_, 0);
      break;
    case Stage::kFindPackage:
    case Stage::kReadPackage:
      BN_TRACE_SPAN_SINCE(kSpanPackageFile, partBegan_, 0);
      break;
    case Stage::kResolveSpine:
    case Stage::kResolveRest:
      // How many documents the spine named: those kept and those dropped.
      BN_TRACE_SPAN_SINCE(kSpanPackageResolve, partBegan_,
                          static_cast<std::uint32_t>(spineCount_) + unknownSpineItems_);
      break;
    case Stage::kFindFiles:
      BN_TRACE_SPAN_SINCE(kSpanPackageFindFiles, partBegan_, itemCount_);
      break;
  }
  partBegan_ = BN_TRACE_NOW();
}

PackageStatus Package::End(PackageStatus status) noexcept {
  EndPart();
  stage_ = Stage::kIdle;
  if (status != PackageStatus::kOk) {
    // Leave nothing partly found that a caller could mistake for an answer.
    spineCount_ = 0;
    pictureCount_ = 0;
    cover_ = {};
    nav_ = {};
    ncx_ = {};
    packagesFailed.Add();
  }
  status_ = status;
  BN_TRACE_TOP_SPAN_SINCE(kSpanPackageRead, began_, std::uint32_t{std::to_underlying(status)});
  return status;
}

void Package::MoveTo(Stage stage) noexcept {
  const bool samePart = (stage_ == Stage::kFindContainer && stage == Stage::kReadContainer) ||
                        (stage_ == Stage::kFindPackage && stage == Stage::kReadPackage) ||
                        (stage_ == Stage::kResolveSpine && stage == Stage::kResolveRest);
  if (!samePart) {
    EndPart();
  }
  stage_ = stage;
}

std::size_t Package::UsedOfBlock() const noexcept {
  const std::size_t items = itemCount_ > lentItems_ ? itemCount_ - lentItems_ : 0;
  return (spineCount_ * sizeof(SpineItem)) + (items * sizeof(Item));
}

bool Package::AddItem(std::uint64_t idHash, std::uint64_t pathHash, MediaType type, std::uint8_t flags) noexcept {
  if (itemCount_ >= lentItems_ && capacityBytes_ - UsedOfBlock() < sizeof(Item)) {
    return false;
  }
  ::new (static_cast<void*>(&ItemAt(itemCount_))) Item{.idLow = static_cast<std::uint32_t>(idHash),
                                                       .pathLow = static_cast<std::uint32_t>(pathHash),
                                                       .idHigh = static_cast<std::uint16_t>(idHash >> 32U),
                                                       .pathHigh = static_cast<std::uint16_t>(pathHash >> 32U),
                                                       .type = type,
                                                       .flags = flags,
                                                       .spineIndex = kNoSpineIndex};
  ++itemCount_;
  memoryUsed_ += sizeof(Item);
  return true;
}

bool Package::AddSpine(std::uint64_t idHash, bool linear) noexcept {
  if (capacityBytes_ - UsedOfBlock() < sizeof(SpineItem)) {
    return false;
  }
  // Until Package matches the ids, the document's two numbers hold the id that
  // the spine gave, whose hash is 48 bits: ResolveSpine() puts the item's index
  // in the first, and FindFiles() where the file's record is.
  ::new (static_cast<void*>(spine_ + spineCount_)) SpineItem{.record = static_cast<std::uint32_t>(idHash),
                                                             .whileReading = static_cast<std::uint16_t>(idHash >> 32U),
                                                             .linear = linear};
  ++spineCount_;
  memoryUsed_ += sizeof(SpineItem);
  return true;
}

std::uint32_t Package::ItemWithId(std::uint64_t idHash) const noexcept {
  const auto low = static_cast<std::uint32_t>(idHash);
  const auto high = static_cast<std::uint16_t>(idHash >> 32U);
  for (std::uint32_t index = 0; index < itemCount_; ++index) {
    const Item& item = ItemAt(index);
    if (item.idLow == low && item.idHigh == high) {
      return index;
    }
  }
  return kNoItem;
}

std::size_t Package::SpineIndexOf(std::string_view path) const noexcept {
  if (spineCount_ == 0 || Reading()) {
    return kNotInSpine;  // No book, a book that could not be read, or a book that has not been read yet.
  }
  const std::uint64_t hash = PathHash(path);
  const auto low = static_cast<std::uint32_t>(hash);
  const auto high = static_cast<std::uint16_t>(hash >> 32U);
  // Two items can have the same path, and the spine may use either or both
  // of them: the index is the first that any of them has.
  std::size_t first = kNotInSpine;
  for (std::uint32_t index = 0; index < itemCount_; ++index) {
    const Item& item = ItemAt(index);
    if (item.pathLow == low && item.pathHigh == high && item.spineIndex != kNoSpineIndex) {
      first = std::min<std::size_t>(first, item.spineIndex);
    }
  }
  return first;
}

Package::Picture Package::PictureOf(std::string_view path) const noexcept {
  Picture picture;
  if (Reading() || status_ != PackageStatus::kOk) {
    return picture;
  }
  const std::uint64_t hash = PathHash(path);
  const auto low = static_cast<std::uint32_t>(hash);
  const auto high = static_cast<std::uint16_t>(hash >> 32U);
  // Its index is the number of pictures that the manifest lists before it.
  std::size_t before = 0;
  for (std::uint32_t index = 0; index < itemCount_; ++index) {
    const Item& item = ItemAt(index);
    if (!IsPicture(item.type)) {
      continue;
    }
    if (item.pathLow == low && item.pathHigh == high) {
      picture.index = before;
      picture.type = item.type;
      picture.isCover = cover_.item == index;
      return picture;
    }
    ++before;
  }
  return picture;
}

bool Package::CopyPathHashes(std::size_t first, std::span<std::uint8_t> out) const noexcept {
  const std::size_t all = std::size_t{spineCount_} + pictureCount_;
  const std::size_t count = out.size() / kPathHashBytes;
  if (Reading() || spineCount_ == 0 || out.size() % kPathHashBytes != 0 || first > all || count > all - first) {
    return false;
  }
  const auto store = [&](const Item& item, std::size_t number) {
    if (number >= first && number - first < count) {
      const std::span<std::uint8_t> at = out.subspan((number - first) * kPathHashBytes, kPathHashBytes);
      core::StoreLe32(at.first<4>(), item.pathLow);
      core::StoreLe16(at.last<2>(), item.pathHigh);
    }
  };
  // The first document's hash for every document, and then each file's own for
  // the first document that is that file.
  for (std::uint32_t index = 0; index < itemCount_; ++index) {
    if (ItemAt(index).spineIndex == 0) {
      for (std::size_t document = first; document < std::min<std::size_t>(spineCount_, first + count); ++document) {
        store(ItemAt(index), document);
      }
      break;
    }
  }
  std::size_t picture = spineCount_;
  for (std::uint32_t index = 0; index < itemCount_; ++index) {
    const Item& item = ItemAt(index);
    if (item.spineIndex != kNoSpineIndex) {
      store(item, item.spineIndex);
    }
    if (IsPicture(item.type)) {
      store(item, picture);
      ++picture;
    }
  }
  return true;
}

// ---- The reading, a piece at a time ----

PackageStatus Package::Begin(ZipArchive& archive, core::BlockFile& entries, ZipEntryReader& reader, XmlParser& xml,
                             PackageExtent extent) noexcept {
  Clear();
  extent_ = extent;
  packagesRead.Add();
  archive_ = &archive;
  entries_ = &entries;
  reader_ = &reader;
  xml_ = &xml;
  began_ = BN_TRACE_NOW();
  partBegan_ = began_;
  if (spine_ == nullptr && KeepsFiles()) {
    return End(PackageStatus::kNoMemory);
  }
  status_ = PackageStatus::kOk;
  stage_ = Stage::kFindContainer;
  return status_;
}

bool Package::Step() noexcept {
  compares_ = 0;
  switch (stage_) {
    case Stage::kIdle:
      break;
    case Stage::kFindContainer:
      FindContainer();
      break;
    case Stage::kReadContainer:
      ReadContainer();
      break;
    case Stage::kFindPackage:
      FindPackage();
      break;
    case Stage::kReadPackage:
      ReadPackageFile();
      break;
    case Stage::kResolveSpine:
      ResolveSpine();
      break;
    case Stage::kResolveRest:
      ResolveRest();
      break;
    case Stage::kFindFiles:
      KeepsFiles() ? FindFiles() : FindCover();
      break;
  }
  return Reading();
}

PackageStatus Package::Read(ZipArchive& archive, core::BlockFile& entries, ZipEntryReader& reader,
                            XmlParser& xml) noexcept {
  if (Begin(archive, entries, reader, xml) == PackageStatus::kOk) {
    while (Step()) {
    }
  }
  return status_;
}

ZipStatus Package::NextEntry(ZipEntry& entry, std::span<char> name, std::uint32_t& gone) noexcept {
  const bool first = cursor_.index == 0;
  const std::uint32_t before = cursor_.offset;
  const ZipStatus status = archive_->Next(cursor_, entry, name);
  if (status == ZipStatus::kOk || status == ZipStatus::kUnsupported) {
    // Only the archive knows where the first entry is, so count the least
    // that a record with a name of that length occupies.
    gone += first ? 46U + entry.nameLength : cursor_.offset - before;
  }
  return status;
}

Package::Looked Package::LookFor(std::string_view name, ZipEntry& entry) noexcept {
  std::array<char, kMaxBookPath> found{};
  std::uint32_t gone = 0;
  for (std::uint32_t entries = 0; entries < kEntriesPerStep && gone < kDirectoryBytesPerStep; ++entries) {
    if (looked_ >= archive_->EntryCount()) {
      // The search has looked at every entry. (An archive that is not open
      // has no entries, and reports that it is not open when a caller requests
      // one.)
      return archive_->IsOpen() ? Looked::kMissing : Looked::kUnreadable;
    }
    ZipEntry candidate;
    const ZipStatus status = NextEntry(candidate, found, gone);
    if (status == ZipStatus::kEnd) {
      // Wrap around to the start, for the entries before the point where the
      // search began. That ends this step's work: the next read is from
      // elsewhere in the file.
      cursor_ = {};
      return Looked::kMore;
    }
    if (status != ZipStatus::kOk && status != ZipStatus::kUnsupported) {
      return Looked::kUnreadable;
    }
    ++looked_;
    // A name in any case of ASCII letters, as ZipArchive::Find() matches it.
    if (candidate.nameLength == name.size() &&
        core::SameButForCase(std::string_view(found.data(), name.size()), name)) {
      if (status == ZipStatus::kUnsupported) {
        return Looked::kUnreadable;  // The entry exists, in a form that this code cannot read.
      }
      entry = candidate;
      return Looked::kFound;
    }
  }
  return Looked::kMore;
}

bool Package::BeginParsing(const ZipEntry& entry) noexcept {
  if (reader_->Open(*entries_, entry) != ZipStatus::kOk) {
    (void)End(PackageStatus::kUnreadable);
    return false;
  }
  if (xml_->Begin(*reader_, *this) != XmlStatus::kOk) {
    (void)End(PackageStatus::kNoMemory);  // The only thing that can stop a parser from beginning.
    return false;
  }
  return true;
}

// container.xml states where the package file is.
void Package::FindContainer() noexcept {
  ZipEntry entry;
  switch (LookFor(kContainerName, entry)) {
    case Looked::kMore:
      break;
    case Looked::kMissing:
      (void)End(PackageStatus::kNoContainer);
      break;
    case Looked::kUnreadable:
      (void)End(PackageStatus::kUnreadable);
      break;
    case Looked::kFound:
      if (BeginParsing(entry)) {
        MoveTo(Stage::kReadContainer);
      }
      break;
  }
}

void Package::ReadContainer() noexcept {
  if (xml_->Step()) {
    return;
  }
  switch (xml_->Status()) {
    case XmlStatus::kSourceFailed:
      (void)End(PackageStatus::kUnreadable);
      return;
    case XmlStatus::kNoMemory:
      (void)End(PackageStatus::kNoMemory);
      return;
    default:
      break;  // What matters is whether container.xml named a package before parsing ended, however it ended.
  }
  if (packagePath_.Empty() || packagePath_.Truncated()) {
    (void)End(PackageStatus::kNoContainer);
    return;
  }
  // The search continues from where container.xml was, which is usually
  // just before the package file.
  looked_ = 0;
  MoveTo(Stage::kFindPackage);
}

// The package file. Package first looks for its path as written; if no
// entry has that name, it decodes the path's %XX escapes, as it would for a
// reference, and looks again.
void Package::FindPackage() noexcept {
  ZipEntry entry;
  switch (LookFor(PackagePath(), entry)) {
    case Looked::kMore:
      break;
    case Looked::kUnreadable:
      (void)End(PackageStatus::kUnreadable);
      break;
    case Looked::kMissing: {
      std::array<char, kMaxBookPath> decoded{};
      const std::size_t length = triedDecoded_ ? 0 : ResolveBookPath("", PackagePath(), decoded);
      const std::string_view other(decoded.data(), length);
      if (length == 0 || other == PackagePath()) {
        (void)End(PackageStatus::kNoPackage);
        break;
      }
      packagePath_.Clear();
      packagePath_.Append(other);
      triedDecoded_ = true;
      looked_ = 0;
      break;
    }
    case Looked::kFound:
      if (BeginParsing(entry)) {
        base_ = BookDirectory(PackagePath());
        depth_ = 0;
        section_ = Section::kOther;
        capture_ = Capture::kNone;
        MoveTo(Stage::kReadPackage);
      }
      break;
  }
}

void Package::ReadPackageFile() noexcept {
  if (xml_->Step()) {
    return;
  }
  const XmlStatus ended = xml_->Status();
  if (!KeepsFiles() && (namesRead_ || ended == XmlStatus::kOk) && reader_->Status() != ZipStatus::kStorageFailed) {
    // The document can also end without any metadata, and then the package names
    // nothing.
    if (!coverPath_ || ended == XmlStatus::kSourceFailed || ended == XmlStatus::kNoMemory) {
      (void)End(PackageStatus::kOk);
      return;
    }
    cursor_ = {};
    MoveTo(Stage::kFindFiles);
    return;
  }
  if (outOfMemory_ || ended == XmlStatus::kNoMemory) {
    (void)End(PackageStatus::kNoMemory);
    return;
  }
  if (ended == XmlStatus::kSourceFailed) {
    (void)End(PackageStatus::kUnreadable);
    return;
  }
  if (!KeepsFiles()) {
    (void)End(PackageStatus::kNotPackage);
    return;
  }
  // A package that goes wrong after its spine has already given everything
  // that Package needs.
  cutShort_ = ended != XmlStatus::kOk && ended != XmlStatus::kStopped;
  capture_ = Capture::kNone;
  resolved_ = 0;
  kept_ = 0;
  MoveTo(Stage::kResolveSpine);
}

void Package::ResolveSpine() noexcept {
  // Replace each document's id with the item it names, and drop a document
  // that names no item. Each lookup walks the manifest, so a step looks up
  // only as many ids as kComparesPerStep allows, and at least one.
  const std::uint32_t perDocument = itemCount_ + 1;
  for (; resolved_ < spineCount_ && (compares_ == 0 || compares_ + perDocument <= kComparesPerStep); ++resolved_) {
    compares_ += perDocument;
    const SpineItem& in = spine_[resolved_];
    const std::uint64_t id = in.record | (std::uint64_t{in.whileReading} << 32U);
    const std::uint32_t index = ItemWithId(id);
    if (index == kNoItem) {
      ++unknownSpineItems_;
      continue;
    }
    Item& item = ItemAt(index);
    item.flags = With(item.flags, kWanted);
    if (item.spineIndex == kNoSpineIndex && kept_ < kNoSpineIndex) {
      item.spineIndex = static_cast<std::uint16_t>(kept_);
    }
    const bool linear = in.linear;
    spine_[kept_++] = SpineItem{.record = index, .type = item.type, .linear = linear};
  }
  if (resolved_ < spineCount_) {
    return;
  }
  spineCount_ = kept_;
  MoveTo(Stage::kResolveRest);
}

void Package::ResolveRest() noexcept {
  // The cover is the first item with the strongest clue (CoverClue). The tables
  // of contents are the item marked as the nav, and the NCX that the spine names,
  // or failing that the first item that is an NCX.
  for (std::uint32_t index = 0; index < itemCount_; ++index) {
    const Item& item = ItemAt(index);
    const CoverClue clue = ClueOf(item.idLow | (std::uint64_t{item.idHigh} << 32U),
                                  item.pathLow | (std::uint64_t{item.pathHigh} << 32U), item.type, item.flags);
    if (clue > coverClue_) {
      coverClue_ = clue;
      cover_.item = index;
    }
    if (Has(item.flags, kIsNav) && nav_.item == kNoItem) {
      nav_.item = index;
    }
  }
  if (hasNcxId_) {
    ncx_.item = ItemWithId(ncxId_);
  }
  for (std::uint32_t index = 0; index < itemCount_ && ncx_.item == kNoItem; ++index) {
    if (ItemAt(index).type == MediaType::kNcx) {
      ncx_.item = index;
    }
  }
  for (Found* found : {&cover_, &nav_, &ncx_}) {
    if (found->item != kNoItem) {
      ItemAt(found->item).flags = With(ItemAt(found->item).flags, kWanted);
      found->type = ItemAt(found->item).type;
    }
  }
  // Count the files to search the directory for, and the manifest's files
  // that are pictures.
  wanted_ = 0;
  pictureCount_ = 0;
  for (std::uint32_t index = 0; index < itemCount_; ++index) {
    const bool picture = IsPicture(ItemAt(index).type);
    if (index == cover_.item && picture) {
      coverPicture_ = pictureCount_;
    }
    wanted_ += Has(ItemAt(index).flags, kWanted) ? 1 : 0;
    pictureCount_ += picture ? 1 : 0;
  }
  if (spineCount_ == 0) {
    (void)End(PackageStatus::kNotPackage);
    return;
  }
  cursor_ = {};
  MoveTo(Stage::kFindFiles);
}

void Package::FindFiles() noexcept {
  // Walk the directory once, in its own order, some entries at each step.
  // Hash each entry's name and look for the hash among the files wanted: the
  // documents of the spine, then the cover and the tables of contents. One
  // walk of the spine finds every document that is the entry's file, however
  // many ids the manifest gives the file and however often the spine lists
  // it. Each document and each of the three counts as a comparison, so a
  // step looks at only as many entries as kComparesPerStep allows, and at
  // least one. A path matches a name in any case of ASCII letters
  // (PathHash()). If the ZIP file has a name twice, or in two cases, the
  // first entry counts.
  const std::array<Found*, 3> named = {&cover_, &nav_, &ncx_};
  const auto perEntry = static_cast<std::uint32_t>(spineCount_ + named.size());
  const auto markFound = [this](Item& item) {
    if (Has(item.flags, kWanted)) {
      item.flags = Without(item.flags, kWanted);
      --wanted_;
    }
  };
  std::array<char, kMaxBookPath> name{};
  std::uint32_t gone = 0;
  bool ended = false;
  for (std::uint32_t entries = 0; wanted_ > 0 && entries < kEntriesPerStep && gone < kDirectoryBytesPerStep &&
                                  (compares_ == 0 || compares_ + perEntry <= kComparesPerStep);
       ++entries) {
    ZipEntry entry;
    const std::uint32_t record = archive_->RecordOffset(cursor_);
    const ZipStatus status = NextEntry(entry, name, gone);
    if (status == ZipStatus::kEnd) {
      ended = true;
      break;
    }
    if (status == ZipStatus::kUnsupported || (status == ZipStatus::kOk && entry.nameLength > name.size())) {
      continue;  // An entry that cannot be read, or whose name is longer than any path the manifest hashed.
    }
    if (status != ZipStatus::kOk) {
      (void)End(PackageStatus::kUnreadable);
      return;
    }
    compares_ += perEntry;
    const std::uint64_t hash = PathHash(std::string_view(name.data(), entry.nameLength));
    const auto low = static_cast<std::uint32_t>(hash);
    const auto high = static_cast<std::uint16_t>(hash >> 32U);
    const auto isThisFile = [low, high](const Item& item) { return item.pathLow == low && item.pathHigh == high; };
    for (std::size_t i = 0; i < spineCount_; ++i) {
      SpineItem& document = spine_[i];
      // Until a document is found, its `record` is its item's index.
      if (document.present || !isThisFile(ItemAt(document.record))) {
        continue;
      }
      markFound(ItemAt(document.record));
      document.record = record;
      document.present = true;
    }
    for (Found* file : named) {
      if (file->item == kNoItem || file->present || !isThisFile(ItemAt(file->item))) {
        continue;
      }
      markFound(ItemAt(file->item));
      file->entry = entry;
      file->present = true;
    }
  }
  if (wanted_ > 0 && !ended) {
    return;
  }
  // A document that the search did not find has no record.
  for (std::size_t i = 0; i < spineCount_; ++i) {
    if (!spine_[i].present) {
      spine_[i].record = 0;
    }
  }
  (void)End(PackageStatus::kOk);
}

void Package::FindCover() noexcept {
  std::array<char, kMaxBookPath> name{};
  std::uint32_t gone = 0;
  for (std::uint32_t entries = 0; entries < kEntriesPerStep && gone < kDirectoryBytesPerStep; ++entries) {
    ZipEntry entry;
    const ZipStatus status = NextEntry(entry, name, gone);
    if (status == ZipStatus::kUnsupported || (status == ZipStatus::kOk && entry.nameLength > name.size())) {
      continue;  // As in FindFiles().
    }
    if (status != ZipStatus::kOk) {
      // The names are known also where the directory ends without the cover, or
      // is damaged before it.
      (void)End(status == ZipStatus::kStorageFailed ? PackageStatus::kUnreadable : PackageStatus::kOk);
      return;
    }
    if (PathHash(std::string_view(name.data(), entry.nameLength)) == coverPath_) {
      cover_.entry = entry;
      cover_.present = true;
      (void)End(PackageStatus::kOk);
      return;
    }
  }
}

}  // namespace bn::epub
