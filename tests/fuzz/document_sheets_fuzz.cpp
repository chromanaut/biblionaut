// The fuzz target for finding the sheets a document requests
// (epub/document_sheets.h).
//
// The input:
//
//   byte 0   bits 0 to 1: how much memory there is for the sheets' names
//            bits 2 to 3: how much for a document's `<style>` text
//            bits 4 to 5: how much memory the rule table has
//            bits 6 to 7: how many bytes a file returns from one read
//   byte 1   bits 0 to 2: which of the files fails part way, 7 for none
//            bits 3 to 7: after how many bytes it fails, in units of eight
//   byte 2   how many steps the target takes into the first document
//            before it abandons the search and begins again; 0 for never.
//            Its low two bits, plus one, are also how many steps the book
//            takes to open a file, so that the target abandons some
//            searches part way through an opening
//   the rest up to eight files of a book, separated by zero bytes. A file
//            is its path, a line end, and its contents. Of the files whose
//            paths differ only in the case of ASCII letters, the book has
//            the first. The documents are the files whose paths end in
//            ".xhtml".
//
// The target finds the sheets of each document, in the order of the files,
// and then those of the first document again, and compares each result
// with the reference (tests/support), which computes it the plain way. It
// opens every other document itself and passes it in open, as a caller
// that knows where a book's documents are does. What has to hold, whatever
// the bytes:
//
//   - the search for every document ends with a list, except for a document
//     whose path is longer than a book's path may be (kMaxBookPath), which
//     names no document. It takes no more steps than reading the book's bytes
//     one at a time and opening every sheet would take, and kMostMoves;
//   - a step does at most one step of opening a file, reads at most
//     kMostBytesPerStep bytes of the book, and never does both;
//   - a list holds no sheet twice, every sheet in it is in the rule table,
//     and each sheet except the document's own has the path of a file of
//     the book;
//   - the rule table holds the book's sheets that DocumentSheets read, plus
//     one more while a document's own rules are in it, and no others. The
//     sheets' names occupy no more memory than the target provided for them;
//   - what DocumentSheets reports as left out, kind by kind, matches its
//     counts;
//   - as long as DocumentSheets has left nothing out for lack of room, and
//     the reference has not met more chains of imports than it goes along, the
//     list and the counts match the reference's. Where the table had room
//     for every rule it received, so does the number of rules in the
//     document's own `<style>` elements;
//   - a document found a second time has the same list, and DocumentSheets
//     then opens nothing for it but the document;
//   - DocumentSheets opens no file twice for the book, in whatever case the
//     book names it, except a document and the sheet it was reading when the
//     target abandoned a document;
//   - the digest of the lists that the documents received
//     (epub/sheets_digest.h) counts what DocumentSheets found. As long as
//     the results can still be compared with the reference and the target
//     abandoned no document, the digest is the checksum of the lines that
//     the reference produces.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "book_fakes.h"
#include "core/checksum.h"
#include "core/text.h"
#include "epub/css.h"
#include "epub/css_rules.h"
#include "epub/document_sheets.h"
#include "epub/sheets_digest.h"
#include "epub/xml.h"
#include "fuzz_support.h"
#include "sheets_reference.h"

namespace {

using bn::epub::CssRules;
using bn::epub::DocumentSheets;
using bn::epub::SheetLeftOut;
using bn::test::FakeBook;

constexpr std::array<std::size_t, 4> kNamesBytes = {2048, 96, 24, 0};
constexpr std::array<std::size_t, 4> kStyleBytes = {4096, 64, 8, 0};
constexpr std::array<std::size_t, 4> kTableBytes = {65535, 2048, 200, 40};
constexpr std::array<std::size_t, 4> kPieceBytes = {FakeBook::kNever, 300, 7, 1};
constexpr std::size_t kMostFiles = 8;
// The most steps that opening one file takes: see byte 2.
constexpr std::size_t kMostStepsToOpen = 4;

using Counts = std::array<std::uint32_t, bn::epub::kSheetLeftOutKinds>;

// Counts what DocumentSheets reports it left out.
struct Told final : public bn::epub::SheetsListener {
  void OnSheetRead(std::string_view path, std::uint8_t /*sheet*/,
                   const bn::epub::CssReader& /*reader*/) noexcept override {
    (void)bn::fuzz::Touch(path);
    ++read;
  }
  void OnLeftOut(SheetLeftOut what, std::string_view text) noexcept override {
    BN_FUZZ_CHECK(std::size_t{std::to_underlying(what)} < bn::epub::kSheetLeftOutKinds,
                  "a kind of thing left out that there is not");
    (void)bn::fuzz::Touch(text);
    ++leftOut[std::to_underlying(what)];
  }
  Counts leftOut{};
  std::size_t read = 0;
};

Counts CountsOf(const DocumentSheets& sheets) {
  Counts counts{};
  for (std::size_t kind = 0; kind < counts.size(); ++kind) {
    counts[kind] = sheets.LeftOut(static_cast<SheetLeftOut>(kind));
  }
  return counts;
}

// The most steps that one search may take in a book of `size` bytes: each of
// the document's bytes, of a sheet's and of a `<style>`'s in a step of its own,
// with a step to begin and to end each file and each `<style>`, which take more
// bytes than that to write; the opening of the document and of every sheet that
// the book may name; and the moves from sheet to sheet.
constexpr std::size_t MostStepsFor(std::size_t size) {
  return (2 * size) + (kMostStepsToOpen * (DocumentSheets::kMaxSheets + 1)) + DocumentSheets::kMostMoves;
}

// Runs at most `most` steps of finding a document's sheets, and checks that
// each step does only what a step may do. Returns whether the search ended.
bool Run(DocumentSheets& sheets, FakeBook& book, std::size_t most) {
  for (std::size_t steps = 0; steps < most; ++steps) {
    const std::size_t opens = book.openSteps;
    const std::uint64_t bytes = book.bytesRead;
    const bool more = sheets.Step();
    const std::size_t opened = book.openSteps - opens;
    const std::uint64_t read = book.bytesRead - bytes;
    BN_FUZZ_CHECK(opened <= 1, "a step did more than one step of opening a file");
    BN_FUZZ_CHECK(read <= DocumentSheets::kMostBytesPerStep, "a step read more of the book than a step may");
    BN_FUZZ_CHECK(opened == 0 || read == 0, "a step did a step of opening a file and read from one");
    if (!more) {
      return true;
    }
  }
  return false;
}

// Returns the document's list as paths, and checks what any list must be.
std::vector<std::string> Listed(const DocumentSheets& sheets, const CssRules& rules, const FakeBook& book) {
  std::vector<std::string> paths;
  const std::span<const std::uint8_t> list = sheets.Sheets();
  BN_FUZZ_CHECK(list.size() <= CssRules::kMaxSheets, "a list longer than the table has sheets");
  for (std::size_t i = 0; i < list.size(); ++i) {
    BN_FUZZ_CHECK(list[i] < rules.Sheets(), "a sheet in the list that the table has not");
    BN_FUZZ_CHECK(std::count(list.begin(), list.end(), list[i]) == 1, "a sheet twice in a list");
    const std::string_view path = sheets.PathOf(list[i]);
    const bool own = sheets.HasOwnStyle() && i + 1 == list.size();
    BN_FUZZ_CHECK(path.empty() == own, "a sheet with no path that is not the document's own, or the other way");
    BN_FUZZ_CHECK(own || book.Has(path), "a sheet in the list that is no file of the book");
    paths.emplace_back(own ? bn::test::SheetsReference::kOwnStyle : path);
  }
  return paths;
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const unsigned choices = input.Byte();
  const unsigned failing = input.Byte();
  const std::size_t givenUpAfter = input.Byte();
  const std::span<const std::uint8_t> rest = input.Rest();
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): bytes, as the characters they are.
  std::string_view text(reinterpret_cast<const char*>(rest.data()), rest.size());

  // Splits the input into files: each a path, a line end, and its contents.
  FakeBook book;
  std::vector<std::string> documents;
  std::vector<std::string> paths;
  while (!text.empty() && paths.size() < kMostFiles) {
    const std::size_t zero = std::min(text.find('\0'), text.size());
    std::string_view file = text;
    file.remove_suffix(text.size() - zero);
    text.remove_prefix(std::min(zero + 1, text.size()));
    const std::size_t line = std::min(file.find('\n'), file.size());
    std::string_view path = file;
    path.remove_suffix(file.size() - line);
    file.remove_prefix(std::min(line + 1, file.size()));
    if (path.empty() || book.Has(path)) {
      continue;
    }
    book.Put(path, file);
    paths.emplace_back(path);
    if (path.ends_with(".xhtml")) {
      documents.emplace_back(path);
    }
  }
  // Seven means that no file fails, even in a book of eight files.
  if ((failing & 7U) != 7 && (failing & 7U) < paths.size()) {
    book.FailAfter(paths[failing & 7U], std::size_t{failing >> 3U} * 8);
  }
  book.pieceBytes = kPieceBytes[(choices >> 6U) & 3U];
  book.stepsToOpen = 1 + (givenUpAfter % kMostStepsToOpen);

  // Far more than a head of this size needs, and little enough to clear
  // for every input.
  std::vector<std::uint8_t> parserMemory(65536);
  bn::epub::XmlParser parser(parserMemory);
  bn::epub::CssReader reader;
  const std::size_t tableBytes = kTableBytes[(choices >> 4U) & 3U];
  std::vector<std::uint8_t> tableMemory(tableBytes);
  CssRules rules(tableMemory);
  std::vector<char> names(kNamesBytes[choices & 3U]);
  const std::size_t styleBytes = kStyleBytes[(choices >> 2U) & 3U];
  std::vector<std::uint8_t> style(styleBytes);
  DocumentSheets sheets(book, parser, reader, rules, names, style);
  Told told;
  sheets.SetListener(&told);
  sheets.BeginBook();
  bn::test::SheetsReference reference(book, styleBytes, parserMemory.size());

  // A document that the book does not have gets no list, and DocumentSheets
  // counts nothing for it. (If the input made a file of that name, it is a
  // document like any other.) Then the target begins the book again, which
  // forgets that document and whatever it requested, so what follows starts
  // the book afresh.
  BN_FUZZ_CHECK(sheets.Find("no such document") == bn::epub::SheetsStatus::kNoDocument || book.Has("no such document"),
                "a document that is not there was found");
  sheets.BeginBook();
  BN_FUZZ_CHECK(
      rules.Sheets() == 0 && sheets.SheetsRead() == 0 && sheets.NamesBytes() == 0 && CountsOf(sheets) == Counts{},
      "a book begun again was not begun from nothing");
  told.leftOut = {};
  told.read = 0;
  book.opens = 0;
  book.opened.clear();

  // Whether the results of DocumentSheets can still be compared with the
  // reference: not once it has had no room for something, or the reference has
  // not gone to the end of a document's chains of imports, and not its
  // count of damaged sheets once the target has abandoned a document part
  // way, since it may have counted a damaged sheet then.
  bool comparable = true;
  bool gaveUp = false;
  // A digest of the lists that the documents received, and the lines from
  // the reference that the digest should be the checksum of.
  bn::epub::SheetsDigest digest;
  digest.Reset();
  std::string lines;
  std::uint64_t given = 0;
  std::vector<std::string> firstList;
  std::uint32_t firstRules = 0;

  std::vector<std::string> order = documents;
  if (!documents.empty()) {
    order.push_back(documents.front());
  }
  for (std::size_t turn = 0; turn < order.size(); ++turn) {
    const std::string& document = order[turn];
    if (turn == 0 && givenUpAfter != 0) {
      sheets.Begin(document);
      static_cast<void>(Run(sheets, book, givenUpAfter));
      gaveUp = true;
    }
    const Counts before = CountsOf(sheets);
    const std::size_t opens = book.opens;
    // The target passes every other document in open, from the book's one
    // source for whatever is open, and the list must be the same.
    bn::core::ByteSource* const handed =
        turn % 2 == 1 && document.size() <= bn::epub::kMaxBookPath ? book.Open(document) : nullptr;
    if (handed != nullptr) {
      sheets.Begin(document, *handed);
    } else {
      sheets.Begin(document);
    }
    BN_FUZZ_CHECK(Run(sheets, book, MostStepsFor(size)), "finding a document's sheets took more steps than it may");
    digest.Add(document, sheets);
    lines += "D " + document + "\n";
    if (document.size() > bn::epub::kMaxBookPath) {
      BN_FUZZ_CHECK(sheets.Status() == bn::epub::SheetsStatus::kNoDocument && sheets.Sheets().empty(),
                    "a document with a path too long to be one was given a list");
      BN_FUZZ_CHECK(book.opens == opens, "a file was opened for a path too long to be a document's");
      lines += "N\n";
      continue;
    }
    BN_FUZZ_CHECK(sheets.Status() == bn::epub::SheetsStatus::kOk && sheets.Finished(),
                  "a document of the book did not end with a list");
    const std::vector<std::string> listed = Listed(sheets, rules, book);
    given += listed.size();
    BN_FUZZ_CHECK(rules.Sheets() == sheets.SheetsRead() + (sheets.HasOwnStyle() ? 1U : 0U),
                  "the table has other sheets than those read and the document's own");
    BN_FUZZ_CHECK(sheets.SheetsRead() == told.read, "a sheet was read that was not told of, or the other way");
    BN_FUZZ_CHECK(sheets.NamesBytes() <= names.size(), "the names take more memory than there is for them");
    BN_FUZZ_CHECK(rules.Bytes() <= std::max<std::size_t>(tableBytes, 2), "the table holds more than it has room for");
    const Counts after = CountsOf(sheets);
    BN_FUZZ_CHECK(after == told.leftOut, "what was said to be left out is not what the counts come to");

    comparable = comparable && sheets.LeftOut(SheetLeftOut::kSheetTooMany) == 0 &&
                 sheets.LeftOut(SheetLeftOut::kImportTooMany) == 0;
    std::optional<std::uint32_t> ownRules;
    bn::test::SheetsExpected expected;
    if (comparable) {
      expected = reference.For(document);
      comparable = expected.whole;
    }
    if (comparable) {
      ownRules = bn::test::SheetsReference::OwnRules(expected);
      BN_FUZZ_CHECK(expected.document, "the plain working-out has no such document");
      BN_FUZZ_CHECK(listed == expected.sheets, "the list is not the one the plain working-out gives");
      for (const std::string& sheet : expected.sheets) {
        lines += "S " + sheet + "\n";
      }
      for (std::size_t kind = 0; kind < after.size(); ++kind) {
        if (expected.leftOut[kind] != 0) {
          lines += std::string("X ") + bn::epub::SheetLeftOutName(static_cast<SheetLeftOut>(kind)) + " " +
                   std::to_string(expected.leftOut[kind]) + "\n";
        }
        if (gaveUp && static_cast<SheetLeftOut>(kind) == SheetLeftOut::kSheetNotRead) {
          continue;
        }
        BN_FUZZ_CHECK(after[kind] - before[kind] == expected.leftOut[kind],
                      "what was left out is not what the plain working-out leaves out");
      }
    }
    if (turn == 0) {
      firstList = listed;
      firstRules = rules.Rules();
    } else if (turn + 1 == order.size() && comparable && order.front().size() <= bn::epub::kMaxBookPath) {
      // The first document again, all of whose sheets are known by now.
      BN_FUZZ_CHECK(listed == firstList, "a document found again has another list");
      BN_FUZZ_CHECK(book.opens - opens == 1, "a document found again had more opened for it than itself");
      BN_FUZZ_CHECK(order.size() != 2 || rules.Rules() == firstRules,
                    "a document found again straight away left the table with other rules");
    }
    // The document's own rules, which the next Begin() removes from the
    // table, number as many as its `<style>` texts hold, each read to its
    // own end. The target checks this only where the table kept every rule
    // it received.
    if (ownRules && rules.LeftOutForRoom() == 0 && rules.LeftOutForNodes() == 0) {
      const std::uint32_t with = rules.Rules();
      sheets.Begin(document);
      BN_FUZZ_CHECK(with - rules.Rules() == *ownRules,
                    "a document's own rules are not those of its styles, each read to its end");
    }
  }

  // The digest counted what the documents received, and is the lines' checksum.
  BN_FUZZ_CHECK(digest.Documents() == order.size(), "the digest has not as many documents as were found");
  BN_FUZZ_CHECK(digest.Given() == given, "the digest has not as many sheets as the lists had");
  BN_FUZZ_CHECK(digest.Unopened() <= digest.Documents(), "the digest has more documents unopened than there were");
  if (comparable && !gaveUp) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): characters as the bytes they are.
    const std::uint32_t expected = bn::core::Crc32({reinterpret_cast<const std::uint8_t*>(lines.data()), lines.size()});
    BN_FUZZ_CHECK(digest.Checksum() == expected, "the digest is not the checksum of the lines it is said to be");
  }

  // DocumentSheets reads a sheet once for the whole book, and looks for a
  // sheet that the book does not have once, but it begins again on the
  // sheet it was reading when the target abandoned a document.
  std::map<std::string, std::size_t> times;
  for (std::string name : book.opened) {
    std::ranges::transform(name, name.begin(), bn::core::AsciiLower);
    ++times[name];
  }
  std::size_t again = 0;
  for (const auto& [name, count] : times) {
    const bool isDocument = std::ranges::any_of(
        documents, [&name](const std::string& document) { return bn::core::SameButForCase(document, name); });
    if (!isDocument) {
      again += count - 1;
    }
  }
  BN_FUZZ_CHECK(again <= (gaveUp ? 1U : 0U), "a file that is no document was opened more than once for the book");
  return 0;
}
