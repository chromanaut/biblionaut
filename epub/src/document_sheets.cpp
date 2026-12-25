#include "epub/document_sheets.h"

#include <algorithm>
#include <cstring>
#include <utility>

#include "core/text.h"
#include "core/trace.h"
#include "epub/trace_ids.h"

namespace bn::epub {

namespace {

// Whether `word` is one of the words of `list`, which HTML white space
// separates, regardless of case.
bool HasWord(std::string_view list, std::string_view word) noexcept {
  while (true) {
    list = core::TrimAsciiSpace(list);
    if (list.empty()) {
      return false;
    }
    std::size_t length = 0;
    while (length < list.size() && !core::IsAsciiSpace(list[length])) {
      ++length;
    }
    std::string_view first = list;
    first.remove_suffix(list.size() - length);
    if (core::SameButForCase(first, word)) {
      return true;
    }
    list.remove_prefix(length);
  }
}

// Whether a `type` names CSS, or is empty.
bool IsCss(std::string_view type) noexcept {
  type = core::TrimAsciiSpace(type);
  return type.empty() || core::SameButForCase(type, "text/css");
}

}  // namespace

const char* SheetLeftOutName(SheetLeftOut what) noexcept {
  switch (what) {
    case SheetLeftOut::kLinkMedia:
      return "link for another medium";
    case SheetLeftOut::kLinkNotInBook:
      return "link to a file not in the book";
    case SheetLeftOut::kLinkTooMany:
      return "link over the limit";
    case SheetLeftOut::kImportNotInBook:
      return "import of a file not in the book";
    case SheetLeftOut::kImportTooDeep:
      return "import too deep";
    case SheetLeftOut::kImportLoop:
      return "circular import";
    case SheetLeftOut::kImportTooMany:
      return "import over the limit";
    case SheetLeftOut::kSheetTooMany:
      return "sheet over the limit";
    case SheetLeftOut::kSheetNotRead:
      return "sheet read only in part";
    case SheetLeftOut::kStyleMedia:
      return "style for another medium";
    case SheetLeftOut::kStyleTooLong:
      return "style too long";
    case SheetLeftOut::kStyleImport:
      return "import in a style";
    case SheetLeftOut::kHeadNotRead:
      return "head read only in part";
  }
  return "?";
}

const char* SheetsStatusName(SheetsStatus status) noexcept {
  switch (status) {
    case SheetsStatus::kOk:
      return "ok";
    case SheetsStatus::kNotStarted:
      return "not started";
    case SheetsStatus::kNoDocument:
      return "no document";
  }
  return "?";
}

DocumentSheets::DocumentSheets(BookFiles& files, XmlParser& parser, CssReader& reader, CssRules& rules,
                               std::span<char> names, std::span<std::uint8_t> style) noexcept
    : files_(files),
      parser_(parser),
      reader_(reader),
      rules_(rules),
      // Sheet stores a name's offset in 16 bits.
      names_(names.first(std::min<std::size_t>(names.size(), UINT16_MAX))),
      style_(style) {}

void DocumentSheets::BeginBook() noexcept {
  if (phase_ == Phase::kSheet || phase_ == Phase::kFindingSheet || ownStyleBegun_) {
    rules_.EndSheet();
  }
  ForgetSheets();
  overflowed_ = false;
  leftOut_ = {};
  status_ = SheetsStatus::kNotStarted;
  phase_ = Phase::kIdle;
  linked_ = 0;
  linkAt_ = 0;
  listed_ = 0;
  depth_ = 0;
  pending_ = kNone;
  reading_ = kNone;
  styleUsed_ = 0;
  styleDepth_ = 0;
  ownStyle_ = false;
  ownStyleKept_ = false;
  ownStyleBegun_ = false;
  styleReading_ = false;
  given_ = nullptr;
}

void DocumentSheets::ForgetSheets() noexcept {
  overflowed_ = Overflowed();  // Clearing the table clears its counts.
  rules_.Clear();
  known_ = 0;
  sheetsRead_ = 0;
  namesUsed_ = 0;
  imported_ = 0;
  chosen_ = false;
  chooses_ = nullptr;
}

void DocumentSheets::Begin(std::string_view path) noexcept {
  // Drop any work in progress, and remove the last document's own rules.
  if (phase_ == Phase::kSheet || phase_ == Phase::kFindingSheet) {
    DropSheetInHand();
  }
  if (ownStyleBegun_) {
    rules_.EndSheet();
  }
  if (ownStyleKept_) {
    rules_.BackTo(ownStylePlace_);
  }
  if (chosen_) {
    ForgetSheets();
  }
  ownStyle_ = false;
  ownStyleKept_ = false;
  ownStyleBegun_ = false;
  styleReading_ = false;
  linked_ = 0;
  linkAt_ = 0;
  listed_ = 0;
  nearest_.fill(kNone);
  depth_ = 0;
  pending_ = kNone;
  reading_ = kNone;
  styleUsed_ = 0;
  styleDepth_ = 0;
  styleAt_ = 0;
  rootSeen_ = false;
  given_ = nullptr;
  began_ = BN_TRACE_NOW();
  if (path.empty() || path.size() > document_.size()) {
    documentLength_ = 0;
    status_ = SheetsStatus::kNoDocument;
    phase_ = Phase::kDone;
    return;
  }
  std::memcpy(document_.data(), path.data(), path.size());
  documentLength_ = path.size();
  status_ = SheetsStatus::kOk;
  phase_ = Phase::kOpening;
}

void DocumentSheets::Begin(std::string_view path, core::ByteSource& source) noexcept {
  Begin(path);
  if (phase_ == Phase::kOpening) {
    given_ = &source;
  }
}

void DocumentSheets::Begin(std::string_view path, core::ByteSource& source, const DocumentNames& names) noexcept {
  Begin(path, source);
  ForgetSheets();
  chosen_ = true;
  chooses_ = &names;
}

bool DocumentSheets::Step() noexcept {
  switch (phase_) {
    case Phase::kIdle:
    case Phase::kDone:
      return false;
    case Phase::kOpening: {
      // The document that the caller opened, or else find it now by its path,
      // which document_ keeps until the next Begin().
      core::ByteSource* source = given_;
      given_ = nullptr;
      if (source == nullptr) {
        files_.BeginOpen({document_.data(), documentLength_});
        if (files_.StepOpen(source)) {
          phase_ = Phase::kFindingDocument;
          break;
        }
      }
      BeginHead(source);
      break;
    }
    case Phase::kFindingDocument: {
      core::ByteSource* source = nullptr;
      if (!files_.StepOpen(source)) {
        BeginHead(source);
      }
      break;
    }
    case Phase::kFindingSheet:
      StepFindSheet();
      break;
    case Phase::kHead:
      StepHead();
      break;
    case Phase::kWalking:
      StepWalk();
      break;
    case Phase::kSheet:
      StepSheet();
      break;
    case Phase::kOwnStyle:
      StepOwnStyle();
      break;
  }
  return phase_ != Phase::kDone;
}

SheetsStatus DocumentSheets::Find(std::string_view path) noexcept {
  Begin(path);
  while (Step()) {
  }
  return status_;
}

SheetsStatus DocumentSheets::Find(std::string_view path, core::ByteSource& source) noexcept {
  Begin(path, source);
  while (Step()) {
  }
  return status_;
}

std::string_view DocumentSheets::PathOf(std::uint8_t sheet) const noexcept {
  for (std::size_t i = 0; i < known_; ++i) {
    if (sheets_[i].known == Known::kRead && sheets_[i].number == sheet) {
      return NameOf(sheets_[i]);
    }
  }
  return {};
}

// ---- The head ----

void DocumentSheets::OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept {
  if (styleDepth_ > 0) {
    // An element inside a `<style>`: its text joins the `<style>` text.
    ++styleDepth_;
    return;
  }
  const std::string_view local = XmlLocalName(name);
  if (!rootSeen_) {
    rootSeen_ = true;
    // A document that is not HTML has no head to read.
    if (!core::SameButForCase(local, "html")) {
      parser_.Stop();
    }
    return;
  }
  if (core::SameButForCase(local, "body")) {
    parser_.Stop();
    return;
  }
  if (core::SameButForCase(local, "link")) {
    Link(attributes);
    return;
  }
  if (!core::SameButForCase(local, "style")) {
    return;
  }
  styleDepth_ = 1;
  styleBegan_ = styleUsed_;
  styleFits_ = true;
  std::string_view type;
  std::string_view media;
  static_cast<void>(attributes.Find("type", type));
  static_cast<void>(attributes.Find("media", media));
  styleTaken_ = IsCss(type);
  if (styleTaken_ && !CssMediaApplies(media)) {
    Leave(SheetLeftOut::kStyleMedia, media);
    styleTaken_ = false;
  }
}

void DocumentSheets::OnEndElement(std::string_view /*name*/) noexcept {
  if (styleDepth_ == 0) {
    return;
  }
  --styleDepth_;
  if (styleDepth_ > 0 || !styleTaken_) {
    return;
  }
  if (!styleFits_) {
    styleUsed_ = styleBegan_;
    Leave(SheetLeftOut::kStyleTooLong, {});
  } else if (styleUsed_ > styleBegan_) {
    // The terminating byte, for which OnText() left room. XML has no
    // character zero, so the text contains none.
    style_[styleUsed_++] = 0;
  }
}

void DocumentSheets::OnText(std::string_view text) noexcept {
  if (styleDepth_ == 0 || !styleTaken_ || !styleFits_) {
    return;
  }
  if (text.size() >= style_.size() - styleUsed_) {
    styleFits_ = false;
    return;
  }
  std::memcpy(style_.data() + styleUsed_, text.data(), text.size());
  styleUsed_ += text.size();
}

void DocumentSheets::OnEntity(std::string_view /*name*/) noexcept {}

void DocumentSheets::BeginHead(core::ByteSource* source) noexcept {
  if (source == nullptr) {
    status_ = SheetsStatus::kNoDocument;
    phase_ = Phase::kDone;
    BN_TRACE_SPAN_SINCE(kSpanDocumentSheets, began_, 0);
    return;
  }
  // As the importer reads the document: repaired, so that the sheets are the
  // ones that a page of HTML with a mistake in it names.
  const XmlStatus begun = parser_.Begin(*source, *this, XmlParser::kAllTags, XmlRepairs::kHtml);
  if (begun != XmlStatus::kOk) {
    Leave(SheetLeftOut::kHeadNotRead, XmlStatusName(begun));
    phase_ = Phase::kWalking;
  } else {
    phase_ = Phase::kHead;
  }
}

void DocumentSheets::Link(const XmlAttributes& attributes) noexcept {
  std::string_view href;
  std::string_view rel;
  std::string_view type;
  std::string_view media;
  if (!attributes.Find("href", href)) {
    return;
  }
  static_cast<void>(attributes.Find("rel", rel));
  static_cast<void>(attributes.Find("type", type));
  static_cast<void>(attributes.Find("media", media));
  if (!HasWord(rel, "stylesheet") || HasWord(rel, "alternate") || !IsCss(type)) {
    return;
  }
  if (!CssMediaApplies(media)) {
    Leave(SheetLeftOut::kLinkMedia, href);
    return;
  }
  const std::size_t length = ResolveBookPath(BookDirectory({document_.data(), documentLength_}), href, path_);
  if (length == 0) {
    Leave(SheetLeftOut::kLinkNotInBook, href);
    return;
  }
  const std::string_view path(path_.data(), length);
  if (linked_ == kMaxLinks) {
    Leave(SheetLeftOut::kLinkTooMany, path);
    return;
  }
  const std::uint8_t sheet = Know(path, Known::kUnread);
  if (sheet == kNone) {
    Leave(SheetLeftOut::kSheetTooMany, path);
    return;
  }
  links_[linked_++] = sheet;
}

void DocumentSheets::StepHead() noexcept {
  if (parser_.Step()) {
    return;
  }
  if (styleDepth_ > 0) {
    // The head ended inside a `<style>`: discard its text.
    styleUsed_ = styleBegan_;
    styleDepth_ = 0;
  }
  const XmlStatus ended = parser_.Status();
  if (ended != XmlStatus::kOk && ended != XmlStatus::kStopped) {
    Leave(SheetLeftOut::kHeadNotRead, XmlStatusName(ended));
  }
  phase_ = Phase::kWalking;
}

// ---- The list ----

void DocumentSheets::StepWalk() noexcept {
  if (pending_ != kNone) {
    // A sheet to enter: read it first, if it has not been read.
    if (sheets_[pending_].known == Known::kUnread) {
      OpenSheet(pending_);
      return;
    }
    if (depth_ == 0 && NotInBook(pending_)) {
      Leave(SheetLeftOut::kLinkNotInBook, NameOf(sheets_[pending_]));
    }
    static_cast<void>(Enter(pending_, nearest_));
    pending_ = kNone;
    return;
  }
  if (depth_ == 0) {
    // The next link; or, after the last, the list, and then the document's own
    // rules.
    if (linkAt_ == linked_) {
      ListSheets();
      styleAt_ = 0;
      phase_ = Phase::kOwnStyle;
      return;
    }
    pending_ = links_[linkAt_++];
    return;
  }
  Level& level = way_[depth_ - 1];
  const Sheet& sheet = sheets_[level.sheet];
  if (level.next == sheet.imports || depth_ > kMaxDepth) {
    --depth_;
    return;
  }
  pending_ = imports_[sheet.firstImport + level.next];
  ++level.next;
}

bool DocumentSheets::Enter(std::uint8_t index, std::span<std::uint8_t, kMaxSheets> entered) noexcept {
  // A sheet that the book does not have, or one for which the table had no
  // room, has no imports. From a sheet that was entered through as few imports
  // as now, the walk has reached everything that it could reach again.
  if (sheets_[index].known != Known::kRead || entered[index] <= depth_) {
    return false;
  }
  const bool first = entered[index] == kNone;
  entered[index] = static_cast<std::uint8_t>(depth_);
  way_[depth_++] = {.sheet = index, .next = 0};
  return first;
}

void DocumentSheets::ListSheets() noexcept {
  // A sheet's place is where it is named last, and it comes after the sheets
  // that it imports. So the walk goes from the last link to the first, and from
  // each sheet's last import to its first, and lists a sheet when it first
  // enters it. The list comes out from its end to its start.
  std::array<std::uint8_t, kMaxSheets> entered{};
  entered.fill(kNone);
  // What each import is left out as; kNone for one that is not.
  std::array<std::uint8_t, kMaxImports> left{};
  left.fill(kNone);
  const auto enter = [this, &entered](std::uint8_t index) {
    if (Enter(index, entered)) {
      list_[listed_++] = sheets_[index].number;
    }
  };
  for (std::size_t link = linked_; link > 0; --link) {
    enter(links_[link - 1]);
    while (depth_ > 0) {
      Level& level = way_[depth_ - 1];
      const Sheet& sheet = sheets_[level.sheet];
      if (level.next == sheet.imports) {
        --depth_;
        continue;
      }
      ++level.next;
      const std::size_t at = std::size_t{sheet.firstImport} + sheet.imports - level.next;
      const std::uint8_t target = imports_[at];
      std::uint8_t what = kNone;
      if (depth_ > kMaxDepth) {
        what = std::to_underlying(SheetLeftOut::kImportTooDeep);
      } else if (OnTheWay(target)) {
        what = std::to_underlying(SheetLeftOut::kImportLoop);
      } else if (NotInBook(target)) {
        what = std::to_underlying(SheetLeftOut::kImportNotInBook);
      }
      // Each time the walk enters a sheet again, fewer imports lead to it. So the
      // last time, along the shortest chain, decides.
      left[at] = what;
      if (what == kNone) {
        enter(target);
      }
    }
  }
  std::reverse(list_.begin(), list_.begin() + static_cast<std::ptrdiff_t>(listed_));
  // In the order in which the sheets name them.
  for (std::size_t at = 0; at < imported_; ++at) {
    if (left[at] != kNone) {
      Leave(static_cast<SheetLeftOut>(left[at]), NameOf(sheets_[imports_[at]]));
    }
  }
}

bool DocumentSheets::NotInBook(std::uint8_t index) const noexcept {
  return sheets_[index].known == Known::kMissing || sheets_[index].known == Known::kNowhere;
}

bool DocumentSheets::OnTheWay(std::uint8_t index) const noexcept {
  return std::any_of(way_.begin(), way_.begin() + static_cast<std::ptrdiff_t>(depth_),
                     [index](const Level& level) { return level.sheet == index; });
}

void DocumentSheets::OpenSheet(std::uint8_t index) noexcept {
  Sheet& sheet = sheets_[index];
  // Its place in the table first: if the table has no room, do not open
  // the file.
  sheetPlace_ = rules_.Here();
  std::uint8_t number = 0;
  if (!rules_.BeginSheet(number)) {
    Leave(SheetLeftOut::kSheetTooMany, NameOf(sheet));
    pending_ = kNone;
    return;
  }
  sheet.number = number;
  sheet.firstImport = static_cast<std::uint8_t>(imported_);
  sheet.imports = 0;
  reading_ = index;
  // Its name is in names_, which keeps it for the whole book.
  files_.BeginOpen(NameOf(sheet));
  phase_ = Phase::kFindingSheet;
  StepFindSheet();
}

void DocumentSheets::StepFindSheet() noexcept {
  core::ByteSource* source = nullptr;
  if (files_.StepOpen(source)) {
    return;
  }
  if (source == nullptr) {
    // The next step reports and counts it, and so does every later step
    // that reaches it.
    rules_.EndSheet();
    rules_.BackTo(sheetPlace_);
    sheets_[reading_].known = Known::kMissing;
    reading_ = kNone;
    phase_ = Phase::kWalking;
    return;
  }
  reader_.Begin(*source, *this);
  phase_ = Phase::kSheet;
}

void DocumentSheets::StepSheet() noexcept {
  if (reader_.Step()) {
    return;
  }
  rules_.EndSheet();
  Sheet& sheet = sheets_[reading_];
  sheet.known = Known::kRead;
  ++sheetsRead_;
  if (listener_ != nullptr) {
    listener_->OnSheetRead(NameOf(sheet), sheet.number, reader_);
  }
  if (reader_.Status() != CssStatus::kOk) {
    Leave(SheetLeftOut::kSheetNotRead, NameOf(sheet));
  }
  reading_ = kNone;
  // It is still the pending sheet, and the next step enters it.
  phase_ = Phase::kWalking;
}

void DocumentSheets::DropSheetInHand() noexcept {
  rules_.EndSheet();
  rules_.BackTo(sheetPlace_);
  Sheet& sheet = sheets_[reading_];
  sheet.known = Known::kUnread;
  // Its imports were the last remembered.
  imported_ = sheet.firstImport;
  sheet.imports = 0;
  reading_ = kNone;
}

void DocumentSheets::StepOwnStyle() noexcept {
  if (styleReading_) {
    styleReading_ = reader_.Step();
    return;
  }
  if (NextOwnStyle()) {
    return;
  }
  if (ownStyleBegun_) {
    rules_.EndSheet();
    ownStyleBegun_ = false;
    // There is room: the list holds no sheet twice, and the table has no more
    // sheets than the list has places.
    list_[listed_++] = ownStyleNumber_;
    ownStyle_ = true;
  }
  Finish();
}

bool DocumentSheets::NextOwnStyle() noexcept {
  if (styleAt_ >= styleUsed_) {
    return false;
  }
  if (!ownStyleBegun_) {
    // The document's own sheet, which the next Begin() removes again.
    ownStylePlace_ = rules_.Here();
    if (!rules_.BeginSheet(ownStyleNumber_)) {
      Leave(SheetLeftOut::kSheetTooMany, "style");
      styleAt_ = styleUsed_;
      return false;
    }
    ownStyleBegun_ = true;
    ownStyleKept_ = true;
  }
  std::size_t end = styleAt_;
  while (end < styleUsed_ && style_[end] != 0) {
    ++end;
  }
  styleSource_ = core::MemoryByteSource(style_.subspan(styleAt_, end - styleAt_));
  styleAt_ = end + 1;
  reader_.Begin(styleSource_, *this);
  styleReading_ = true;
  return true;
}

void DocumentSheets::Finish() noexcept {
  phase_ = Phase::kDone;
  chooses_ = nullptr;
  BN_TRACE_SPAN_SINCE(kSpanDocumentSheets, began_, static_cast<std::uint32_t>(listed_));
}

// ---- A sheet ----

void DocumentSheets::OnRuleBegin() noexcept { rules_.OnRuleBegin(); }
void DocumentSheets::OnSelector(const CssSelector& selector) noexcept {
  if (chooses_ == nullptr || chooses_->MayMatch(selector)) {
    rules_.OnSelector(selector);
  }
}
void DocumentSheets::OnDeclaration(const CssDeclaration& declaration) noexcept { rules_.OnDeclaration(declaration); }
void DocumentSheets::OnRuleEnd() noexcept { rules_.OnRuleEnd(); }
void DocumentSheets::OnDropped(CssDropped dropped, std::string_view text) noexcept { rules_.OnDropped(dropped, text); }

void DocumentSheets::OnImport(std::string_view url) noexcept {
  if (phase_ == Phase::kOwnStyle) {
    Leave(SheetLeftOut::kStyleImport, url);
    return;
  }
  Sheet& sheet = sheets_[reading_];
  // Resolve the import from the folder of the sheet that names it.
  // DocumentSheets remembers an import that names no file of the book as
  // written, and reports it for each document that reaches it.
  const std::size_t length = ResolveBookPath(BookDirectory(NameOf(sheet)), url, path_);
  const std::string_view name = length == 0 ? url : std::string_view(path_.data(), length);
  if (imported_ == kMaxImports) {
    Leave(SheetLeftOut::kImportTooMany, name);
    return;
  }
  const std::uint8_t target = Know(name, length == 0 ? Known::kNowhere : Known::kUnread);
  if (target == kNone) {
    Leave(SheetLeftOut::kSheetTooMany, name);
    return;
  }
  imports_[imported_++] = target;
  ++sheet.imports;
}

// ---- What is kept ----

std::uint8_t DocumentSheets::Know(std::string_view name, Known as) noexcept {
  // Two paths are the same file in any case of their ASCII letters, as
  // BookFiles finds it. A reference that names no file of the book is kept as
  // written, and is the same only byte for byte.
  const bool nowhere = as == Known::kNowhere;
  for (std::size_t i = 0; i < known_; ++i) {
    if ((sheets_[i].known == Known::kNowhere) != nowhere) {
      continue;
    }
    const std::string_view known = NameOf(sheets_[i]);
    if (nowhere ? known == name : core::SameButForCase(known, name)) {
      return static_cast<std::uint8_t>(i);
    }
  }
  if (known_ == kMaxSheets || name.size() > names_.size() - namesUsed_) {
    return kNone;
  }
  if (!name.empty()) {
    std::memcpy(names_.data() + namesUsed_, name.data(), name.size());
  }
  sheets_[known_] = {.nameAt = static_cast<std::uint16_t>(namesUsed_),
                     .nameLength = static_cast<std::uint16_t>(name.size()),
                     .known = as,
                     .number = 0,
                     .firstImport = 0,
                     .imports = 0};
  namesUsed_ += name.size();
  return static_cast<std::uint8_t>(known_++);
}

std::string_view DocumentSheets::NameOf(const Sheet& sheet) const noexcept {
  return {names_.data() + sheet.nameAt, sheet.nameLength};
}

void DocumentSheets::Leave(SheetLeftOut what, std::string_view text) noexcept {
  ++leftOut_[std::to_underlying(what)];
  overflowed_ = overflowed_ || what == SheetLeftOut::kSheetTooMany || what == SheetLeftOut::kImportTooMany;
  if (listener_ != nullptr) {
    listener_->OnLeftOut(what, text);
  }
}

}  // namespace bn::epub
