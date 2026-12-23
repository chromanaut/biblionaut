#include "epub/toc.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "core/block_file.h"
#include "core/checksum.h"
#include "core/inflate.h"
#include "epub/package.h"
#include "epub/toc_digest.h"
#include "storage_fakes.h"
#include "zip_builder.h"

namespace {

using bn::core::StorageStatus;
using bn::epub::Package;
using bn::epub::PackageStatus;
using bn::epub::TocEntry;
using bn::epub::TocKind;
using bn::epub::TocReader;
using bn::epub::TocStatus;
using bn::test::FakeStorage;
using bn::test::ZipBuilder;
using Bytes = std::vector<std::uint8_t>;
using Lines = std::vector<std::string>;

// The files of a book, in the order that the test adds them to the ZIP
// file: (path, contents).
using Files = std::vector<std::pair<std::string, std::string>>;

Bytes BytesOf(const std::string& text) { return {text.begin(), text.end()}; }

// What a book that BookOf() builds holds. `spine` lists the documents in
// reading order, as paths relative to the folder that holds the package
// (OEBPS). BookOf() puts the NCX and the nav at the paths given, also
// relative to that folder, and leaves out either one if it is empty.
struct BookPlan {
  std::vector<std::string> spine = {"a.xhtml", "b.xhtml", "c.xhtml"};
  // The two members below have an initializer that they do not need,
  // because without one the compiler warns about every `{.ncx = ...}` that
  // leaves the other out.
  // NOLINTBEGIN(readability-redundant-member-init)
  std::string ncx{};
  std::string nav{};
  // NOLINTEND(readability-redundant-member-init)
  std::string ncxPath = "toc.ncx";
  std::string navPath = "nav.xhtml";
  bool navInSpine = false;
  // Files that the manifest lists and that are not part of the spine.
  std::vector<std::string> others = {"style.css"};
};

Files BookOf(const BookPlan& plan) {
  std::string manifest;
  std::string spine;
  Files files = {{"META-INF/container.xml",
                  "<container><rootfiles><rootfile full-path=\"OEBPS/content.opf\" "
                  "media-type=\"application/oebps-package+xml\"/></rootfiles></container>"},
                 {"OEBPS/content.opf", ""}};
  std::vector<std::string> placed;
  int number = 0;
  for (const std::string& document : plan.spine) {
    // A document that is in the spine twice is one file, listed once.
    std::size_t item = 0;
    while (item < placed.size() && placed[item] != document) {
      ++item;
    }
    if (item == placed.size()) {
      placed.push_back(document);
      manifest +=
          "<item id=\"d" + std::to_string(item) + "\" href=\"" + document + "\" media-type=\"application/xhtml+xml\"/>";
      files.emplace_back("OEBPS/" + document, "<html>" + std::to_string(number++) + "</html>");
    }
    spine += "<itemref idref=\"d" + std::to_string(item) + "\"/>";
  }
  for (const std::string& other : plan.others) {
    manifest += "<item id=\"o" + std::to_string(number++) + "\" href=\"" + other + "\" media-type=\"text/css\"/>";
    files.emplace_back("OEBPS/" + other, "other");
  }
  if (!plan.ncx.empty()) {
    manifest += "<item id=\"ncx\" href=\"" + plan.ncxPath + "\" media-type=\"application/x-dtbncx+xml\"/>";
    files.emplace_back("OEBPS/" + plan.ncxPath, plan.ncx);
  }
  if (!plan.nav.empty()) {
    manifest +=
        "<item id=\"nav\" href=\"" + plan.navPath + "\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>";
    files.emplace_back("OEBPS/" + plan.navPath, plan.nav);
    if (plan.navInSpine) {
      spine += "<itemref idref=\"nav\"/>";
    }
  }
  files[1].second = "<package><metadata><title>T</title></metadata><manifest>" + manifest +
                    "</manifest><spine toc=\"ncx\">" + spine + "</spine></package>";
  return files;
}

// An NCX with this in its navMap.
std::string Ncx(const std::string& navMap) {
  return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
         "<ncx xmlns=\"http://www.daisy.org/z3986/2005/ncx/\" version=\"2005-1\">\n"
         "<head><meta name=\"dtb:uid\" content=\"x\"/></head>\n"
         "<docTitle><text>The Title, Which Is No Entry</text></docTitle>\n"
         "<navMap>\n" +
         navMap + "</navMap>\n</ncx>\n";
}

// One navPoint: its label, where it points, and the navPoints under it.
std::string Point(const std::string& label, const std::string& src, const std::string& under = "") {
  return "<navPoint id=\"p\" playOrder=\"1\"><navLabel><text>" + label + "</text></navLabel><content src=\"" + src +
         "\"/>" + under + "</navPoint>\n";
}

// A nav document with this in its body.
std::string NavDocument(const std::string& body) {
  return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
         "<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\">\n"
         "<head><title>Contents</title></head>\n<body>\n" +
         body + "</body>\n</html>\n";
}

// The nav that is the table of contents, with this list in it.
std::string TocNav(const std::string& list) {
  return "<nav epub:type=\"toc\" id=\"toc\"><h1>Contents</h1>\n" + list + "</nav>\n";
}

// Records each entry that it receives as a line: the depth, the document,
// the place within the document, and the label, with "-" for no document
// and for no place, and "(cut)" after a label that was truncated.
class Collector final : public bn::epub::TocHandler {
 public:
  bool OnEntry(const TocEntry& entry) noexcept override {
    lines.push_back(std::to_string(entry.depth) + " " +
                    (entry.document == Package::kNotInSpine ? "-" : std::to_string(entry.document)) + " " +
                    (entry.fragment.empty() ? "-" : std::string(entry.fragment)) + " " + std::string(entry.label) +
                    (entry.labelCut ? " (cut)" : ""));
    return stopAfter == 0 || lines.size() < stopAfter;
  }
  Lines lines;
  std::size_t stopAfter = 0;  // Requests no more entries once it has this many; 0 for never.
};

// Everything needed to read the table of contents of a book built for
// the test.
struct TocFixture {
  TocFixture() { EXPECT_EQ(storage.Start(), StorageStatus::kOk); }

  // Makes a ZIP file of `files`, every one compressed, and reads its
  // package.
  PackageStatus Open(const Files& files) {
    ZipBuilder builder;
    for (const auto& [path, contents] : files) {
      builder.Add(path, BytesOf(contents), {.deflate = true});
    }
    return OpenZip(builder.Finish());
  }

  PackageStatus OpenZip(const Bytes& zip) {
    directory.Close();
    entries.Close();
    storage.Put("/book.epub", zip);
    EXPECT_EQ(directory.Open(storage, "/book.epub", bn::core::OpenMode::kRead), StorageStatus::kOk);
    EXPECT_EQ(entries.Open(storage, "/book.epub", bn::core::OpenMode::kRead), StorageStatus::kOk);
    EXPECT_EQ(archive.Open(directory), bn::epub::ZipStatus::kOk);
    return package.Read(archive, entries, reader, xml);
  }

  // Reads a table of contents of the book that is open, into `collector`.
  TocStatus Read(TocKind kind = TocKind::kBest) {
    collector.lines.clear();
    const TocStatus status = toc.Read(package, entries, reader, xml, collector, kind);
    EXPECT_EQ(status, toc.Status());
    EXPECT_EQ(toc.Entries(), collector.lines.size());
    return status;
  }

  // Opens a book and reads its table of contents. Returns the entries, or
  // one line that states how the reading failed.
  Lines EntriesOf(const BookPlan& plan, TocKind kind = TocKind::kBest) {
    EXPECT_EQ(Open(BookOf(plan)), PackageStatus::kOk);
    const TocStatus status = Read(kind);
    if (status != TocStatus::kOk) {
      return {std::string("(") + bn::epub::TocStatusName(status) + ")"};
    }
    return collector.lines;
  }

  FakeStorage storage;
  std::array<std::uint8_t, 4096> directoryBuffer{};
  std::array<std::uint8_t, 4096> entriesBuffer{};
  bn::core::BlockFile directory{directoryBuffer};
  bn::core::BlockFile entries{entriesBuffer};
  bn::epub::ZipArchive archive;
  std::vector<std::uint8_t> window = std::vector<std::uint8_t>(bn::core::Inflater::kWindowBytes);
  bn::epub::ZipEntryReader reader{window};
  std::vector<std::uint8_t> xmlMemory = std::vector<std::uint8_t>(32'768);
  bn::epub::XmlParser xml{xmlMemory};
  std::vector<std::uint8_t> memory = std::vector<std::uint8_t>(16'384);
  Package package{memory};
  TocReader toc;
  Collector collector;
};

TEST(TocReader, ReadsAnNcxEntryByEntry) {
  TocFixture f;
  const std::string ncx = Ncx(Point("Beginning", "a.xhtml") +
                              Point("\n   Part  One\n", "b.xhtml",
                                    Point("Chapter 1", "b.xhtml#ch1", Point("A Section", "b.xhtml#ch1-s1")) +
                                        Point("Chapter 2", "b.xhtml#ch2")) +
                              Point("End &amp; After", "c.xhtml#end"));
  EXPECT_EQ(f.EntriesOf({.ncx = ncx}), (Lines{"0 0 - Beginning", "0 1 - Part One", "1 1 ch1 Chapter 1",
                                              "2 1 ch1-s1 A Section", "1 1 ch2 Chapter 2", "0 2 end End & After"}));
  EXPECT_EQ(f.toc.Kind(), TocKind::kNcx);
  EXPECT_FALSE(f.toc.CutShort());
}

TEST(TocReader, ReadsFromAnNcxOnlyThePointsInItsMap) {
  TocFixture f;
  // Outside the map: a title, a list of pages and a list of pictures, each
  // with its own labels and targets. Inside the map: a note about the map,
  // and points with more than one label or target, or with none.
  const std::string ncx =
      "<ncx><docTitle><text>Title</text></docTitle>"
      "<navPoint><navLabel><text>Before the map</text></navLabel><content src=\"a.xhtml\"/></navPoint>"
      "<navMap><navInfo><text>About this map</text></navInfo>" +
      Point("One", "a.xhtml") +
      "<navPoint><navLabel><text>Two</text></navLabel><navLabel><text>Deux</text></navLabel>"
      "<content src=\"b.xhtml\"/><content src=\"c.xhtml\"/></navPoint>"
      "<navPoint><content src=\"c.xhtml#x\"/></navPoint>"
      "<navPoint><navLabel><text>No target</text></navLabel></navPoint>"
      "<navPoint><navLabel><text>No src</text></navLabel><content/><content src=\"c.xhtml\"/></navPoint>"
      "</navMap>"
      "<pageList><pageTarget type=\"normal\"><navLabel><text>1</text></navLabel><content src=\"a.xhtml#p1\"/>"
      "</pageTarget></pageList>"
      "<navList><navTarget><navLabel><text>Figure</text></navLabel><content src=\"b.xhtml#f\"/></navTarget></navList>"
      "<navMap>" +
      Point("A second map", "a.xhtml") + "</navMap></ncx>";
  EXPECT_EQ(f.EntriesOf({.ncx = ncx}), (Lines{"0 0 - One", "0 1 - Two", "0 2 x ", "0 - - No target", "0 2 - No src"}));
}

TEST(TocReader, ReadsATableOfContentsTheSameAfterAnyEarlierReading) {
  TocFixture f;
  // A point inside text that comes before the map's first point: whether
  // TocReader reads that text as a label decides the point's label, and
  // nothing left from the previous reading may decide it.
  const std::string ncx =
      Ncx("<navInfo><text><navPoint>Loose<navLabel><text>Inner</text></navLabel>"
          "<content src=\"a.xhtml\"/></navPoint></text></navInfo>" +
          Point("One", "a.xhtml"));
  const Lines first = f.EntriesOf({.ncx = ncx});
  EXPECT_EQ(first, (Lines{"0 0 - LooseInner", "0 0 - One"}));
  EXPECT_EQ(f.Read(), TocStatus::kOk);
  EXPECT_EQ(f.collector.lines, first);
}

TEST(TocReader, ResolvesWhatEachEntryPointsAt) {
  TocFixture f;
  BookPlan plan;
  plan.spine = {"text/a.xhtml", "text/b c.xhtml", "text/a.xhtml", "top.xhtml"};
  plan.ncxPath = "nav/toc.ncx";
  const std::string longId(TocReader::kMaxFragment, 'i');
  plan.ncx = Ncx(Point("Up and over", "../text/a.xhtml") +                      //
                 Point("With a space, escaped", "../text/b%20c.xhtml#s%201") +  //
                 Point("With a dot", "./../top.xhtml?x=1#t") +                  //
                 Point("From the top", "/OEBPS/top.xhtml") +                    //
                 Point("In the manifest, not the spine", "../style.css#x") +    //
                 Point("Not in the book", "../text/gone.xhtml#x") +             //
                 Point("Somewhere else", "https://example.com/a.xhtml#x") +     //
                 Point("Nowhere", "") +                                         //
                 Point("In the list itself", "#here") +                         //
                 Point("An id as long as is kept", "../top.xhtml#" + longId) +  //
                 Point("An id longer than that", "../top.xhtml#" + longId + "i"));
  EXPECT_EQ(f.EntriesOf(plan),
            (Lines{"0 0 - Up and over", "0 1 s 1 With a space, escaped", "0 3 t With a dot", "0 3 - From the top",
                   "0 - - In the manifest, not the spine", "0 - - Not in the book", "0 - - Somewhere else",
                   "0 - - Nowhere", "0 - - In the list itself", "0 3 " + longId + " An id as long as is kept",
                   "0 3 - An id longer than that"}))
      << "a document that is in the spine twice resolves to its first place there";
}

TEST(TocReader, ReadsANavEntryByEntry) {
  TocFixture f;
  // The nav that is the table of contents, between two that are not.
  const std::string nav = NavDocument(
      "<nav epub:type=\"landmarks\"><ol><li><a epub:type=\"cover\" href=\"a.xhtml\">Cover</a></li></ol></nav>\n" +
      TocNav("<ol>\n"
             "<li><a href=\"a.xhtml\">Beginning</a></li>\n"
             "<li><a href=\"b.xhtml\">\n  Part <i>One</i>:<br/>The  <b><small>Start</small></b>\n</a>\n"
             "  <ol><li><a href=\"b.xhtml#ch1\">Chapter 1</a>\n"
             "        <ol hidden=\"\"><li><a href=\"b.xhtml#ch1-s1\">A Section</a></li></ol></li>\n"
             "      <li><a href=\"b.xhtml#ch2\">Chapter 2</a></li></ol>\n"
             "</li>\n"
             "<li><a href=\"c.xhtml#end\">End &amp; After</a></li>\n"
             "</ol>\n") +
      "<nav epub:type=\"page-list\"><ol><li><a href=\"a.xhtml#p1\">1</a></li></ol></nav>\n");
  EXPECT_EQ(f.EntriesOf({.nav = nav}), (Lines{"0 0 - Beginning", "0 1 - Part One:The Start", "1 1 ch1 Chapter 1",
                                              "2 1 ch1-s1 A Section", "1 1 ch2 Chapter 2", "0 2 end End & After"}));
  EXPECT_EQ(f.toc.Kind(), TocKind::kNav);
}

TEST(TocReader, ReadsFromANavOnlyTheLinksAndHeadingsOfItsLists) {
  TocFixture f;
  const std::string nav =
      NavDocument(TocNav("<p>See also <a href=\"a.xhtml\">the start</a>, which is in no list.</p>\n"
                         "<ol>\n"
                         "<li>Text of the item's own <a href=\"a.xhtml\">One</a> and after it</li>\n"
                         // A heading with no link, and the entries under it. A list of the other kind.
                         "<li><span>Part</span>\n<ul><li><a href=\"b.xhtml\">Two</a></li></ul></li>\n"
                         // A span after the link is not another entry, and nor is one inside it.
                         "<li><a href=\"b.xhtml#x\"><span class=\"n\">3.</span> Three</a> <span>(new)</span></li>\n"
                         // A heading that turns out to hold a link points where the link does.
                         "<li><span><a href=\"c.xhtml#y\">Four</a> or <a href=\"a.xhtml\">so</a></span></li>\n"
                         // A link with nowhere to go, and one inside something else.
                         "<li><a>Five</a></li>\n"
                         "<li><div><a href=\"c.xhtml\">Six</a></div></li>\n"
                         "</ol>\n"));
  EXPECT_EQ(f.EntriesOf({.nav = nav}), (Lines{"0 0 - One", "0 - - Part", "1 1 - Two", "0 1 x 3. Three",
                                              "0 2 y Four or so", "0 - - Five", "0 2 - Six"}));
}

TEST(TocReader, FindsTheNavWhoseTypeHasTheWordToc) {
  TocFixture f;
  const std::string list = "<ol><li><a href=\"a.xhtml\">One</a></li></ol>";
  const std::string other = "<ol><li><a href=\"b.xhtml\">Other</a></li></ol>";
  // "toc" among other words, and EPUB's names under another prefix.
  EXPECT_EQ(f.EntriesOf({.nav = NavDocument("<nav epub:type=\"landmarks\">" + other +
                                            "</nav><nav epub:type=\"x toc\ny\">" + list + "</nav>")}),
            Lines{"0 0 - One"});
  EXPECT_EQ(f.EntriesOf({.nav = "<html xmlns:ops=\"http://www.idpf.org/2007/ops\"><body><nav ops:type=\"toc\">" + list +
                                "</nav></body></html>"}),
            Lines{"0 0 - One"});
  // Of two navs whose type marks them as the table of contents, TocReader
  // reads the first.
  EXPECT_EQ(f.EntriesOf({.nav = NavDocument(TocNav(list) + TocNav(other))}), Lines{"0 0 - One"});
  // The type has to mark it, not the nav's id or its class.
  EXPECT_EQ(f.EntriesOf({.nav = NavDocument("<nav epub:type=\"landmarks\" id=\"toc\" class=\"toc\">" + other +
                                            "</nav>" + TocNav(list))}),
            Lines{"0 0 - One"});
  // "toc" must be a word of the type, and the element must be a nav.
  EXPECT_EQ(f.EntriesOf({.nav = NavDocument("<nav epub:type=\"tocs\">" + list + "</nav>")}),
            Lines{"(not a table of contents)"});
  EXPECT_EQ(f.EntriesOf({.nav = NavDocument("<div epub:type=\"toc\">" + list + "</div>")}),
            Lines{"(not a table of contents)"});
  EXPECT_EQ(f.EntriesOf({.nav = NavDocument("<nav>" + list + "</nav>")}), Lines{"(not a table of contents)"});
  // A nav that is the table of contents and holds nothing is a table of
  // contents with no entries.
  EXPECT_EQ(f.EntriesOf({.nav = NavDocument(TocNav(""))}), Lines{});
}

TEST(TocReader, FollowsALinkToAPlaceInTheNavItself) {
  TocFixture f;
  BookPlan plan;
  plan.nav =
      NavDocument(TocNav("<ol><li><a href=\"#toc\">Contents</a></li><li><a href=\"a.xhtml\">One</a></li>"
                         "<li><a href=\"\">Nowhere</a></li><li><a href=\"https://example.com/#x\">Elsewhere</a></li>"
                         "<li><a href=\"?q#x\">A question</a></li></ol>"));
  // A link into a nav that is not a document of the spine leads nowhere.
  EXPECT_EQ(f.EntriesOf(plan),
            (Lines{"0 - - Contents", "0 0 - One", "0 - - Nowhere", "0 - - Elsewhere", "0 - - A question"}));
  // A link that names only a place leads into a nav that is in the spine.
  // A link that names no file for any other reason still leads nowhere.
  plan.navInSpine = true;
  EXPECT_EQ(f.EntriesOf(plan),
            (Lines{"0 3 toc Contents", "0 0 - One", "0 - - Nowhere", "0 - - Elsewhere", "0 - - A question"}));
}

TEST(TocReader, ReadsTheNbspEntityAsASpace) {
  TocFixture f;
  // Written the way HTML writes it, as a document that names a DTD may
  // write it. The doctype goes after the document's first line.
  const auto withDoctype = [](const std::string& document, const std::string& doctype) {
    const std::size_t firstLineEnds = document.find('\n') + 1;
    return document.substr(0, firstLineEnds) + doctype + "\n" + document.substr(firstLineEnds);
  };
  const std::string nav = withDoctype(
      NavDocument(TocNav("<ol><li><a href=\"a.xhtml\">Chapter&nbsp;1&mdash;The&nbsp;&nbsp;Start</a></li></ol>")),
      "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.1//EN\" \"http://www.w3.org/TR/xhtml11/DTD/xhtml11.dtd\">");
  EXPECT_EQ(f.EntriesOf({.nav = nav}), Lines{"0 0 - Chapter 1The Start"});
  const std::string ncx = withDoctype(
      Ncx(Point("Chapter&nbsp;1", "a.xhtml")),
      "<!DOCTYPE ncx PUBLIC \"-//NISO//DTD ncx 2005-1//EN\" \"http://www.daisy.org/z3986/2005/ncx-2005-1.dtd\">");
  EXPECT_EQ(f.EntriesOf({.ncx = ncx}), Lines{"0 0 - Chapter 1"});
  // The character itself, written by its number, stays that character.
  EXPECT_EQ(f.EntriesOf({.ncx = Ncx(Point("Chapter&#160;1", "a.xhtml"))}), Lines{"0 0 - Chapter\xC2\xA0"
                                                                                 "1"});
}

TEST(TocReader, CutsALabelThatIsTooLongAtACharacterBoundary) {
  TocFixture f;
  // 254 bytes, then a three-byte character: the cut falls inside it.
  const std::string start(254, 'l');
  const std::string label = start + "\xE2\x80\x94 and more";
  EXPECT_EQ(f.EntriesOf({.ncx = Ncx(Point(label, "a.xhtml") + Point("Next", "b.xhtml"))}),
            (Lines{"0 0 - " + start + " (cut)", "0 1 - Next"}));
  EXPECT_EQ(f.EntriesOf({.nav = NavDocument(TocNav("<ol><li><a href=\"a.xhtml\">" + label + "</a></li></ol>"))}),
            Lines{"0 0 - " + start + " (cut)"});
  // A label exactly as long as TocReader keeps is not cut.
  const std::string whole(TocReader::kMaxLabel, 'w');
  EXPECT_EQ(f.EntriesOf({.ncx = Ncx(Point(whole, "a.xhtml"))}), Lines{"0 0 - " + whole});
}

TEST(TocReader, ReadsTheNavOfABookWithBothUnlessTheCallerRequestsTheNcx) {
  TocFixture f;
  BookPlan both;
  both.ncx = Ncx(Point("From the NCX", "a.xhtml"));
  both.nav = NavDocument(TocNav("<ol><li><a href=\"b.xhtml\">From the nav</a></li></ol>"));
  EXPECT_EQ(f.EntriesOf(both), Lines{"0 1 - From the nav"});
  EXPECT_EQ(f.toc.Kind(), TocKind::kNav);
  EXPECT_EQ(f.EntriesOf(both, TocKind::kNav), Lines{"0 1 - From the nav"});
  EXPECT_EQ(f.EntriesOf(both, TocKind::kNcx), Lines{"0 0 - From the NCX"});
  EXPECT_EQ(f.toc.Kind(), TocKind::kNcx);

  // A book with one kind has that kind, and not the other.
  BookPlan old;
  old.ncx = both.ncx;
  EXPECT_EQ(f.EntriesOf(old), Lines{"0 0 - From the NCX"});
  EXPECT_EQ(f.toc.Kind(), TocKind::kNcx);
  EXPECT_EQ(f.EntriesOf(old, TocKind::kNav), Lines{"(no table of contents)"});
  EXPECT_EQ(f.toc.Kind(), TocKind::kBest);
  BookPlan modern;
  modern.nav = both.nav;
  EXPECT_EQ(f.EntriesOf(modern), Lines{"0 1 - From the nav"});
  EXPECT_EQ(f.EntriesOf(modern, TocKind::kNcx), Lines{"(no table of contents)"});

  // And one with neither has none.
  EXPECT_EQ(f.EntriesOf({}), Lines{"(no table of contents)"});
  EXPECT_EQ(f.toc.Entries(), 0u);
}

TEST(TocReader, ReadsTheNcxOfABookWhoseNavGivesNoEntry) {
  TocFixture f;
  const std::string ncx = Ncx(Point("From the NCX", "a.xhtml"));
  // A nav with no table of contents in it, one whose table has no entry, and
  // one that stops being XML before its first entry.
  for (const std::string& nav :
       {NavDocument("<p>A page with no nav in it.</p>"), NavDocument(TocNav("<div><p>No list.</p></div>")),
        std::string("<html><body><nav epub:type=\"toc\"><ol><li>&unknown;")}) {
    BookPlan both;
    both.ncx = ncx;
    both.nav = nav;
    EXPECT_EQ(f.EntriesOf(both), Lines{"0 0 - From the NCX"}) << nav;
    EXPECT_EQ(f.toc.Kind(), TocKind::kNcx) << nav;
    EXPECT_EQ(f.toc.Status(), TocStatus::kOk) << nav;
    // A caller that requests the nav gets what the nav has.
    f.EntriesOf(both, TocKind::kNav);
    EXPECT_EQ(f.toc.Kind(), TocKind::kNav) << nav;
    EXPECT_EQ(f.toc.Entries(), 0u) << nav;
  }

  // A nav that gave one entry before it stopped being XML keeps it.
  BookPlan cut;
  cut.ncx = ncx;
  cut.nav =
      "<html xmlns:epub=\"http://www.idpf.org/2007/ops\"><body><nav epub:type=\"toc\"><ol>"
      "<li><a href=\"b.xhtml\">From the nav</a></li><li>&unknown;";
  EXPECT_EQ(f.EntriesOf(cut), Lines{"0 1 - From the nav"});
  EXPECT_EQ(f.toc.Kind(), TocKind::kNav);
  EXPECT_TRUE(f.toc.CutShort());

  // With no NCX to read, the nav's result stands; and where the NCX is no
  // table of contents either, the reading ends as the NCX's does.
  EXPECT_EQ(f.EntriesOf({.nav = NavDocument("<p>A page with no nav in it.</p>")}), Lines{"(not a table of contents)"});
  EXPECT_EQ(f.toc.Kind(), TocKind::kNav);
  BookPlan neither;
  neither.ncx = "this is not XML";
  neither.nav = NavDocument("<p>A page with no nav in it.</p>");
  EXPECT_EQ(f.EntriesOf(neither), Lines{"(not a table of contents)"});
  EXPECT_EQ(f.toc.Kind(), TocKind::kNcx);
}

TEST(TocReader, ReportsAFileThatIsNotATableOfContents) {
  TocFixture f;
  EXPECT_EQ(f.EntriesOf({.ncx = "this is not XML"}), Lines{"(not a table of contents)"});
  EXPECT_EQ(f.EntriesOf({.ncx = "<ncx><head/><docTitle><text>No map</text></docTitle></ncx>"}),
            Lines{"(not a table of contents)"});
  EXPECT_EQ(f.EntriesOf({.nav = NavDocument("<p>A page with no nav in it.</p>")}), Lines{"(not a table of contents)"});
  // A map with no points is a table of contents with no entries.
  EXPECT_EQ(f.EntriesOf({.ncx = Ncx("")}), Lines{});
  // A file that stops being XML before its first entry leaves nothing to keep.
  EXPECT_EQ(f.EntriesOf({.ncx = "<ncx><navMap><navPoint><navLabel><text>Never ended"}),
            Lines{"(not a table of contents)"});
  EXPECT_FALSE(f.toc.CutShort());
}

TEST(TocReader, KeepsTheEntriesThatPrecedeAnErrorInTheFile) {
  TocFixture f;
  const std::string whole = Ncx(Point("One", "a.xhtml") + Point("Two", "b.xhtml", Point("Under two", "b.xhtml#u")) +
                                Point("Three", "c.xhtml"));
  // Cut off inside the third entry: the first two entries, and the entry
  // under the second, were complete.
  EXPECT_EQ(f.EntriesOf({.ncx = whole.substr(0, whole.find("Three"))}),
            (Lines{"0 0 - One", "0 1 - Two", "1 1 u Under two"}));
  EXPECT_TRUE(f.toc.CutShort());
  // That file ended inside a label. TocReader reads the next table from its
  // start, whichever kind it is.
  EXPECT_EQ(f.EntriesOf({.nav = NavDocument(TocNav("<ol><li><a href=\"a.xhtml\">First</a></li><li><span>Head</span>"
                                                   "<ol><li><a href=\"b.xhtml\">Under</a></li></ol></li></ol>"))}),
            (Lines{"0 0 - First", "0 - - Head", "1 1 - Under"}));
  EXPECT_FALSE(f.toc.CutShort());
  // Rubbish after the end loses nothing.
  EXPECT_EQ(f.EntriesOf({.ncx = whole + "<oops>"}).size(), 4u);
  EXPECT_TRUE(f.toc.CutShort());
  // And the next reading starts afresh.
  EXPECT_EQ(f.EntriesOf({.ncx = whole}).size(), 4u);
  EXPECT_FALSE(f.toc.CutShort());

  const std::string nav =
      NavDocument(TocNav("<ol><li><a href=\"a.xhtml\">One</a></li><li><a href=\"b.xhtml\">Two</a></li></ol>"));
  EXPECT_EQ(f.EntriesOf({.nav = nav.substr(0, nav.find("Two"))}), Lines{"0 0 - One"});
  EXPECT_TRUE(f.toc.CutShort());
}

TEST(TocReader, ReadsATableOfContentsInSteps) {
  TocFixture f;
  // Long enough to take the parser several steps.
  std::string points;
  Lines expected;
  for (int i = 0; i < 200; ++i) {
    points += Point("Chapter " + std::to_string(i), "b.xhtml#c" + std::to_string(i));
    expected.push_back("0 1 c" + std::to_string(i) + " Chapter " + std::to_string(i));
  }
  ASSERT_EQ(f.Open(BookOf({.ncx = Ncx(points)})), PackageStatus::kOk);
  EXPECT_EQ(f.toc.Status(), TocStatus::kNotStarted);
  EXPECT_FALSE(f.toc.Step()) << "nothing to do before Begin()";

  ASSERT_EQ(f.toc.Begin(f.package, f.entries, f.reader, f.xml, f.collector), TocStatus::kOk);
  EXPECT_TRUE(f.collector.lines.empty()) << "Begin() passes no entries to the handler";
  EXPECT_EQ(f.toc.Kind(), TocKind::kNcx);
  int steps = 0;
  std::size_t mostInOneStep = 0;
  while (true) {
    const std::size_t before = f.collector.lines.size();
    const bool more = f.toc.Step();
    ++steps;
    mostInOneStep = std::max(mostInOneStep, f.collector.lines.size() - before);
    if (!more) {
      break;
    }
    EXPECT_EQ(f.toc.Status(), TocStatus::kOk);
    EXPECT_EQ(f.toc.Entries(), f.collector.lines.size());
  }
  EXPECT_EQ(f.toc.Status(), TocStatus::kOk);
  EXPECT_EQ(f.collector.lines, expected);
  EXPECT_GT(steps, 10);
  EXPECT_LT(mostInOneStep, 20u) << "a step parses 1 KB of the file";
  EXPECT_FALSE(f.toc.Step());
  EXPECT_EQ(f.collector.lines.size(), 200u);

  // Reading it all at once yields the same entries.
  EXPECT_EQ(f.Read(), TocStatus::kOk);
  EXPECT_EQ(f.collector.lines, expected);
}

TEST(TocReader, LooksUpAFewLinksInAStepWhereTheManifestListsManyFiles) {
  // A manifest of 3,000 files, and a nav that is dense with links, which are
  // not in the manifest's order. The package compares each link with every file
  // of the manifest, so a step that looked up every link of the kilobyte it
  // parses would make over a hundred thousand comparisons.
  constexpr std::size_t kFiles = 3'000;
  constexpr std::size_t kLinks = 1'000;
  BookPlan plan;
  for (std::size_t i = 0; i < kFiles - plan.spine.size() - 1; ++i) {
    plan.others.push_back("o" + std::to_string(i));
  }
  std::string list;
  Lines expected;
  for (std::size_t i = 0; i < kLinks; ++i) {
    const std::size_t document = (i * 7) % 4;  // The last of the four is no document of the spine.
    list += std::string("<li><a href=\"") + "abcd"[document] + ".xhtml\"/></li>";
    expected.push_back("0 " + (document == 3 ? "-" : std::to_string(document)) + " - ");
  }
  plan.nav = NavDocument(TocNav("<ol>" + list + "</ol>"));
  TocFixture f;
  f.memory.assign(65'536, 0xEE);
  f.package.UseMemory(f.memory);
  ASSERT_EQ(f.Open(BookOf(plan)), PackageStatus::kOk);
  const std::size_t files = f.package.ManifestItems();
  ASSERT_GT(files, kFiles);

  ASSERT_EQ(f.toc.Begin(f.package, f.entries, f.reader, f.xml, f.collector), TocStatus::kOk);
  std::size_t mostInOneStep = 0;
  for (bool more = true; more;) {
    const std::size_t before = f.collector.lines.size();
    more = f.toc.Step();
    mostInOneStep = std::max(mostInOneStep, f.collector.lines.size() - before);
  }
  EXPECT_EQ(f.toc.Status(), TocStatus::kOk);
  EXPECT_EQ(f.collector.lines, expected);
  EXPECT_LE(mostInOneStep * files, Package::kComparesPerStep);
}

TEST(TocReader, StopsWhenTheHandlerRequestsNoMoreEntries) {
  TocFixture f;
  std::string points;
  for (int i = 0; i < 300; ++i) {
    points += Point("Chapter " + std::to_string(i), "a.xhtml", Point("Under it", "a.xhtml#u"));
  }
  ASSERT_EQ(f.Open(BookOf({.ncx = Ncx(points)})), PackageStatus::kOk);
  f.collector.stopAfter = 5;
  EXPECT_EQ(f.Read(), TocStatus::kStopped);
  EXPECT_EQ(f.collector.lines.size(), 5u) << "and the handler receives no more";
  EXPECT_EQ(f.toc.Entries(), 5u);
  EXPECT_EQ(f.collector.lines.back(), "0 0 - Chapter 2");
  EXPECT_FALSE(f.toc.Step());

  // TocReader passes on an entry when the first entry under it begins, and
  // here that one is empty. The parser still reports the empty entry's end,
  // and TocReader does not pass the empty entry on.
  ASSERT_EQ(f.Open(BookOf({.ncx = "<ncx><navMap><navPoint><navLabel><text>Over</text></navLabel>"
                                  "<content src=\"a.xhtml\"/><navPoint/></navPoint>" +
                                  Point("After", "b.xhtml") + "</navMap></ncx>"})),
            PackageStatus::kOk);
  f.collector.stopAfter = 1;
  EXPECT_EQ(f.Read(), TocStatus::kStopped);
  EXPECT_EQ(f.collector.lines, Lines{"0 0 - Over"});

  // The same in a nav, where an entry ends at the end of its link.
  std::string items;
  for (int i = 0; i < 300; ++i) {
    items += "<li><a href=\"a.xhtml\">Chapter " + std::to_string(i) + "</a></li>";
  }
  ASSERT_EQ(f.Open(BookOf({.nav = NavDocument(TocNav("<ol>" + items + "</ol>"))})), PackageStatus::kOk);
  f.collector.stopAfter = 3;
  EXPECT_EQ(f.Read(), TocStatus::kStopped);
  EXPECT_EQ(f.collector.lines, (Lines{"0 0 - Chapter 0", "0 0 - Chapter 1", "0 0 - Chapter 2"}));
}

TEST(TocReader, ReportsATableOfContentsItCannotRead) {
  // Changes a letter of a label: the file is still XML, and ZipEntryReader
  // finds the entry's checksum wrong at the entry's end, after TocReader
  // has passed on every entry.
  ZipBuilder builder;
  const std::string ncx = Ncx(Point("One", "a.xhtml"));
  const Files book = BookOf({.ncx = ncx});
  std::size_t ncxAt = 0;
  for (std::size_t i = 0; i < book.size(); ++i) {
    builder.Add(book[i].first, BytesOf(book[i].second));
    ncxAt = book[i].first == "OEBPS/toc.ncx" ? i : ncxAt;
  }
  Bytes zip = builder.Finish();
  zip.at(builder.At(ncxAt).data + ncx.find("One")) ^= 0x01U;
  TocFixture f;
  ASSERT_EQ(f.OpenZip(zip), PackageStatus::kOk);
  EXPECT_EQ(f.Read(), TocStatus::kUnreadable);
  EXPECT_EQ(f.collector.lines, Lines{"0 0 - Nne"});

  // Storage that fails once the package is read: Begin() detects it.
  TocFixture failing;
  ASSERT_EQ(failing.Open(book), PackageStatus::kOk);
  failing.storage.failReads = true;
  // (Not from what the file has in its buffer already.)
  ASSERT_EQ(failing.entries.Open(failing.storage, "/book.epub", bn::core::OpenMode::kRead), StorageStatus::kOk);
  EXPECT_EQ(failing.toc.Begin(failing.package, failing.entries, failing.reader, failing.xml, failing.collector),
            TocStatus::kUnreadable);
  EXPECT_EQ(failing.toc.Status(), TocStatus::kUnreadable);
  EXPECT_FALSE(failing.toc.Step());
  EXPECT_TRUE(failing.collector.lines.empty());

  // A tag longer than the parser has memory for, after two entries:
  // TocReader has passed those on, and the reading ends at the tag.
  TocFixture longTag;
  ASSERT_EQ(longTag.Open(BookOf({.ncx = Ncx(Point("One", "a.xhtml") + Point("Two", "b.xhtml") + "<" +
                                            std::string(60'000, 'n') + "/>" + Point("Three", "c.xhtml"))})),
            PackageStatus::kOk);
  EXPECT_EQ(longTag.Read(), TocStatus::kNoMemory);
  EXPECT_EQ(longTag.collector.lines, (Lines{"0 0 - One", "0 1 - Two"}));
  EXPECT_FALSE(longTag.toc.CutShort());

  // An attribute's value longer than that memory: the parser shortens it, and
  // TocReader reads on.
  TocFixture longValue;
  ASSERT_EQ(longValue.Open(BookOf({.ncx = Ncx(Point("One", "a.xhtml") + "<note text=\"" + std::string(60'000, 'i') +
                                              "\"/>" + Point("Two", "b.xhtml"))})),
            PackageStatus::kOk);
  EXPECT_EQ(longValue.Read(), TocStatus::kOk);
  EXPECT_EQ(longValue.collector.lines, (Lines{"0 0 - One", "0 1 - Two"}));

  // A parser with too little memory to parse anything.
  TocFixture small;
  ASSERT_EQ(small.Open(book), PackageStatus::kOk);
  std::vector<std::uint8_t> little(512);
  bn::epub::XmlParser tiny(little);
  EXPECT_EQ(small.toc.Read(small.package, small.entries, small.reader, tiny, small.collector), TocStatus::kNoMemory);
  EXPECT_TRUE(small.collector.lines.empty());
}

TEST(TocReader, ReadsItsFileOnceAndKeepsNothingOfIt) {
  // 2,000 entries with long labels: about 300 KB of NCX, stored uncompressed.
  std::string points;
  for (int i = 0; i < 2'000; ++i) {
    points += Point("Chapter " + std::to_string(i) + " " + std::string(60, 'x'), "c.xhtml#c" + std::to_string(i));
  }
  const std::string ncx = Ncx(points);
  ASSERT_GT(ncx.size(), 300'000u);
  ZipBuilder builder;
  for (const auto& [path, contents] : BookOf({.ncx = ncx})) {
    builder.Add(path, BytesOf(contents));
  }
  TocFixture f;
  ASSERT_EQ(f.OpenZip(builder.Finish()), PackageStatus::kOk);
  const std::size_t before = f.storage.reads.size();
  EXPECT_EQ(f.Read(), TocStatus::kOk);
  EXPECT_EQ(f.toc.Entries(), 2'000u);
  EXPECT_EQ(f.collector.lines.back(), "0 2 c1999 Chapter 1999 " + std::string(60, 'x'));
  // Each of the file's blocks once, and no more than two reads besides.
  EXPECT_LE(f.storage.reads.size() - before, (ncx.size() / 4096) + 3);
  EXPECT_LT(sizeof(TocReader), 1100u) << "about 1 KB, for any table of contents";
}

TEST(TocDigest, ChecksumsALineForEachEntry) {
  TocFixture f;
  ASSERT_EQ(f.Open(BookOf({.ncx = Ncx(Point("Beginning", "a.xhtml") +
                                      Point("Part  One", "b.xhtml", Point("Chapter 1", "b.xhtml#ch%201")) +
                                      "<navPoint><navLabel><text>No target</text></navLabel></navPoint>" +
                                      Point("", "c.xhtml#end"))})),
            PackageStatus::kOk);
  bn::epub::TocDigest digest;
  ASSERT_EQ(f.toc.Read(f.package, f.entries, f.reader, f.xml, digest), TocStatus::kOk);
  // The depth, the document, the place within it and the label, with a tab
  // between each, and "-" for a document or a place that the entry lacks.
  const std::string lines =
      "0\t0\t-\tBeginning\n0\t1\t-\tPart One\n1\t1\tch 1\tChapter 1\n0\t-\t-\tNo target\n"
      "0\t2\tend\t\n";
  EXPECT_EQ(digest.Checksum(), bn::core::Crc32(BytesOf(lines))) << lines;
  EXPECT_EQ(digest.Entries(), 5u);
  EXPECT_EQ(digest.Levels(), 2u);
  EXPECT_EQ(digest.WithoutDocument(), 1u);

  // The digest continues over whatever it receives, until Reset() restarts it.
  ASSERT_EQ(f.toc.Read(f.package, f.entries, f.reader, f.xml, digest), TocStatus::kOk);
  EXPECT_EQ(digest.Checksum(), bn::core::Crc32(BytesOf(lines + lines)));
  EXPECT_EQ(digest.Entries(), 10u);
  EXPECT_EQ(digest.WithoutDocument(), 2u);
  digest.Reset();
  EXPECT_EQ(digest.Checksum(), 0u);
  EXPECT_EQ(digest.Entries(), 0u);
  EXPECT_EQ(digest.Levels(), 0u);
  EXPECT_EQ(digest.WithoutDocument(), 0u);
  ASSERT_EQ(f.toc.Read(f.package, f.entries, f.reader, f.xml, digest), TocStatus::kOk);
  EXPECT_EQ(digest.Checksum(), bn::core::Crc32(BytesOf(lines)));
}

TEST(TocDigest, WritesNumbersOfAnyLengthAndAlwaysAcceptsMoreEntries) {
  bn::epub::TocDigest digest;
  // Numbers with all their digits, and one with zeros inside it.
  EXPECT_TRUE(
      digest.OnEntry({.label = "Deep", .labelCut = true, .depth = 65'535, .document = 1'234'567'890, .fragment = "x"}));
  EXPECT_TRUE(digest.OnEntry({.label = "", .labelCut = false, .depth = 10, .document = 100, .fragment = ""}));
  EXPECT_EQ(digest.Checksum(), bn::core::Crc32(BytesOf("65535\t1234567890\tx\tDeep\n10\t100\t-\t\n")));
  EXPECT_EQ(digest.Entries(), 2u);
  EXPECT_EQ(digest.Levels(), 65'536u);
  EXPECT_EQ(digest.WithoutDocument(), 0u);
  // Anything in a label changes the checksum, a different label most of all.
  bn::epub::TocDigest other;
  EXPECT_TRUE(
      other.OnEntry({.label = "Deeq", .labelCut = true, .depth = 65'535, .document = 1'234'567'890, .fragment = "x"}));
  EXPECT_TRUE(other.OnEntry({.label = "", .labelCut = false, .depth = 10, .document = 100, .fragment = ""}));
  EXPECT_NE(other.Checksum(), digest.Checksum());
}

TEST(TocReader, NamesEveryStatusAndKind) {
  EXPECT_STREQ(bn::epub::TocStatusName(TocStatus::kOk), "ok");
  EXPECT_STREQ(bn::epub::TocStatusName(TocStatus::kNotStarted), "not started");
  EXPECT_STREQ(bn::epub::TocStatusName(TocStatus::kNoToc), "no table of contents");
  EXPECT_STREQ(bn::epub::TocStatusName(TocStatus::kNotToc), "not a table of contents");
  EXPECT_STREQ(bn::epub::TocStatusName(TocStatus::kNoMemory), "no memory");
  EXPECT_STREQ(bn::epub::TocStatusName(TocStatus::kUnreadable), "unreadable");
  EXPECT_STREQ(bn::epub::TocStatusName(TocStatus::kStopped), "stopped");
  EXPECT_STREQ(bn::epub::TocKindName(TocKind::kBest), "best");
  EXPECT_STREQ(bn::epub::TocKindName(TocKind::kNav), "nav");
  EXPECT_STREQ(bn::epub::TocKindName(TocKind::kNcx), "ncx");
}

// Whatever is done to a table of contents, reading it ends with a status,
// and passes on no more entries than an undamaged one has room for.
TEST(TocReader, SurvivesDamageAnywhereInATableOfContents) {
  const std::string ncx =
      Ncx(Point("One", "a.xhtml") + Point("Two &amp; a half", "b.xhtml#x", Point("Under", "../OEBPS/c.xhtml#y%20z")));
  const std::string nav = NavDocument(
      TocNav("<ol><li><a href=\"a.xhtml\">One</a></li><li><span>Two</span><ol><li><a href=\"b.xhtml#x\">Under "
             "<i>it</i></a></li></ol></li></ol>") +
      "<nav epub:type=\"landmarks\"><ol><li><a href=\"c.xhtml\">Start</a></li></ol></nav>");
  for (const bool isNav : {false, true}) {
    const std::string& whole = isNav ? nav : ncx;
    TocFixture f;
    const auto read = [&](const std::string& damaged) {
      BookPlan plan;
      (isNav ? plan.nav : plan.ncx) = damaged.empty() ? std::string(" ") : damaged;
      ZipBuilder builder;
      for (const auto& [path, contents] : BookOf(plan)) {
        builder.Add(path, BytesOf(contents));
      }
      ASSERT_EQ(f.OpenZip(builder.Finish()), PackageStatus::kOk);
      const TocStatus status = f.Read();
      EXPECT_TRUE(status == TocStatus::kOk || status == TocStatus::kNotToc) << bn::epub::TocStatusName(status);
      EXPECT_LE(f.collector.lines.size(), 64u);
    };
    // Flips every bit, one at a time.
    for (std::size_t at = 0; at < whole.size(); ++at) {
      for (unsigned bit = 0; bit < 8; ++bit) {
        std::string damaged = whole;
        damaged[at] = static_cast<char>(static_cast<unsigned char>(damaged[at]) ^ (1U << bit));
        read(damaged);
      }
    }
    // Cuts the file to every length.
    for (std::size_t length = 0; length < whole.size(); ++length) {
      read(whole.substr(0, length));
    }
  }
}

TEST(TocReader, ReadsListsNestedVeryDeeply) {
  TocFixture f;
  // Deeper than any book, and deeper than the levels that TocReader tracks
  // for a nav's spans. If anything runs out, it is the parser's memory.
  std::string open;
  std::string close;
  for (int i = 0; i < 60; ++i) {
    open += "<li><span>Level " + std::to_string(i) + "</span><ol>";
    close += "</ol></li>";
  }
  const Lines entries = f.EntriesOf({.nav = NavDocument(TocNav("<ol>" + open + close + "</ol>"))});
  ASSERT_EQ(entries.size(), 60u);
  EXPECT_EQ(entries[0], "0 - - Level 0");
  EXPECT_EQ(entries[59], "59 - - Level 59");

  std::string points;
  for (int i = 0; i < 60; ++i) {
    points = Point("Level " + std::to_string(59 - i), "a.xhtml", points);
  }
  const Lines nested = f.EntriesOf({.ncx = Ncx(points)});
  ASSERT_EQ(nested.size(), 60u);
  EXPECT_EQ(nested[59], "59 0 - Level 59");
}

}  // namespace
