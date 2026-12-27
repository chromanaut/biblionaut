#pragma once

#include <cstddef>
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

#include "zip_builder.h"

// Books that a test describes: EPUB files with a package, a table of contents,
// a style sheet and documents. They are for tests of code that reads a whole
// book and does not depend on how any one part of it is read.

namespace bn::test {

// A file of a book: its name in the ZIP file, and what it holds.
struct BookFile {
  std::string name;
  std::string contents;
};

// The EPUB that holds these files, in this order, each compressed.
inline std::vector<std::uint8_t> Epub(const std::vector<BookFile>& files) {
  ZipBuilder builder;
  for (const BookFile& file : files) {
    builder.Add(file.name, {file.contents.begin(), file.contents.end()}, {.deflate = file.name != "mimetype"});
  }
  return builder.Finish();
}

// An EPUB with nothing in it but a package file, `opf`.
inline std::vector<std::uint8_t> EpubOfPackage(const std::string& opf) {
  return Epub({{"META-INF/container.xml",
                "<container><rootfiles><rootfile full-path=\"content.opf\" "
                "media-type=\"application/oebps-package+xml\"/></rootfiles></container>"},
               {"content.opf", opf}});
}

// An EPUB that names its title and its author, and has nothing to read.
inline std::vector<std::uint8_t> EpubNamed(const std::string& title, const std::string& author) {
  return EpubOfPackage("<package><metadata><title>" + title + "</title><creator>" + author +
                       "</creator></metadata></package>");
}

// The same files with a file of 8,000 bytes after each. The filler barely
// compresses, so no two of the book's files lie in the same 4 KB block of the
// EPUB, and code that reads the book through a core::BlockFile reads storage
// for each file that it opens.
inline std::vector<BookFile> SpreadOut(const std::vector<BookFile>& book) {
  std::vector<BookFile> files;
  std::uint32_t state = 1;
  for (const BookFile& file : book) {
    files.push_back(file);
    std::string filler;
    for (int i = 0; i < 8000; ++i) {
      state = (state * 1664525U) + 1013904223U;
      filler += static_cast<char>('!' + ((state >> 24U) % 90U));
    }
    files.push_back({.name = "filler/" + std::to_string(files.size()), .contents = filler});
  }
  return files;
}

// A document with `body` in its body, which links the book's style sheet.
inline std::string BookDocument(const std::string& body) {
  return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
         "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>t</title>"
         "<link rel=\"stylesheet\" type=\"text/css\" href=\"../style.css\"/></head>\n<body>\n" +
         body + "</body></html>\n";
}

// A book whose five documents end in each of the ways a document can. The first
// is imported whole, with a heading, a drop cap, a picture within a line, a
// picture standing by itself, a picture that the book lacks, and text marked as
// in the book's own language and in another. The second is a document that the
// book lacks. The third stops being XML partway through, with a mistake that
// the parser does not repair. The fourth is a
// drawing, not a document. The fifth is set aside, with `paragraphs`
// paragraphs. The book has a style sheet, two pictures and a table of contents
// of three entries. The first of the notes has an id too long to be kept. The
// function adds `moreRules` to the style sheet.
inline std::vector<BookFile> BookOfEveryKind(int paragraphs = 3, const std::string& title = "The Book",
                                             const std::string& moreRules = {}) {
  const std::string container =
      "<?xml version=\"1.0\"?>\n<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">\n"
      "<rootfiles><rootfile full-path=\"OPS/content.opf\" media-type=\"application/oebps-package+xml\"/></rootfiles>\n"
      "</container>\n";
  const std::string opf =
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
      "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"2.0\" unique-identifier=\"id\">\n"
      "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n"
      "<dc:title>" +
      title +
      "</dc:title><dc:creator>A. Writer</dc:creator><dc:language>en-GB</dc:language>\n"
      "<dc:identifier id=\"id\">urn:uuid:0123</dc:identifier><meta name=\"cover\" content=\"cover-image\"/>\n"
      "</metadata>\n<manifest>\n"
      "<item id=\"ncx\" href=\"toc.ncx\" media-type=\"application/x-dtbncx+xml\"/>\n"
      "<item id=\"css\" href=\"style.css\" media-type=\"text/css\"/>\n"
      "<item id=\"one\" href=\"text/one.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"gone\" href=\"text/gone.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"broken\" href=\"text/broken.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "<item id=\"plate\" href=\"images/plate.svg\" media-type=\"image/svg+xml\"/>\n"
      "<item id=\"cover-image\" href=\"images/cover.png\" media-type=\"image/png\"/>\n"
      "<item id=\"notes\" href=\"text/notes.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
      "</manifest>\n<spine toc=\"ncx\">\n"
      "<itemref idref=\"one\"/><itemref idref=\"gone\"/><itemref idref=\"broken\"/><itemref idref=\"plate\"/>"
      "<itemref idref=\"notes\" linear=\"no\"/>\n"
      "</spine>\n</package>\n";
  const std::string ncx =
      "<?xml version=\"1.0\"?>\n<ncx xmlns=\"http://www.daisy.org/z3986/2005/ncx/\"><navMap>\n"
      "<navPoint><navLabel><text>One</text></navLabel><content src=\"text/one.xhtml\"/>"
      "<navPoint><navLabel><text>Its second part</text></navLabel><content src=\"text/one.xhtml#second\"/>"
      "</navPoint></navPoint>\n"
      "<navPoint><navLabel><text>Notes</text></navLabel><content src=\"text/notes.xhtml\"/></navPoint>\n"
      "</navMap></ncx>\n";
  const std::string sheet =
      "p { margin: 0; text-indent: 1em }\nh1 { font-weight: normal; text-align: center }\n"
      ".first::first-letter { float: left; font-size: 3em }\n.small { font-size: 0.8em; font-style: italic }\n";
  const std::string one = BookDocument(
      "<h1 id=\"top\">The harbour</h1>\n"
      "<p class=\"first\">Once the lamp was lit, <i>nobody</i> on the quay had anything more to say about it.</p>\n"
      "<p id=\"second\" xml:lang=\"en-GB\">The evening went on as evenings there do, <span xml:lang=\"fr\">comme "
      "toujours</span>. <img src=\"../images/cover.png\" alt=\"a lamp\"/></p>\n"
      "<p class=\"small\">A note in small letters,<br/>on two lines.</p>\n"
      "<div><img src=\"../images/plate.svg\" alt=\"a plate\"/></div>\n"
      "<p>A lamp the book has not got: <img src=\"lamp.png\"/></p>\n");
  const std::string broken = BookDocument(
      "<p>Kept, since it came before.</p>\n<p>And this is lost <b>where an attribute</b> <i a=\"1\" a=\"2\">comes "
      "twice</i>.</p>\n");
  std::string notes;
  for (int paragraph = 0; paragraph < paragraphs; ++paragraph) {
    notes += (paragraph == 0 ? "<p id=\"" + std::string(300, 'i') + "\">Note " : "<p>Note ") +
             std::to_string(paragraph + 1) +
             ": the harbour lamp was lit before anyone had asked for it, and the evening went on.</p>\n";
  }
  return {
      {"mimetype", "application/epub+zip"},
      {"META-INF/container.xml", container},
      {"OPS/content.opf", opf},
      {"OPS/toc.ncx", ncx},
      {"OPS/style.css", sheet + moreRules},
      {"OPS/text/one.xhtml", one},
      {"OPS/text/broken.xhtml", broken},
      {"OPS/images/plate.svg", "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 1 1\"/>"},
      {"OPS/images/cover.png", "the cover's bytes"},
      {"OPS/text/notes.xhtml", BookDocument(notes)},
  };
}

// A book of `chapters` chapters, each of which links to the last and shows
// the last of `pictures` pictures.
inline std::vector<BookFile> BookOfManyFiles(std::size_t chapters, std::size_t pictures) {
  std::ostringstream manifest;
  std::ostringstream spine;
  for (std::size_t i = 0; i < chapters; ++i) {
    manifest << "<item id=\"c" << i << "\" href=\"c" << i << ".xhtml\" media-type=\"application/xhtml+xml\"/>";
    spine << "<itemref idref=\"c" << i << "\"/>";
  }
  for (std::size_t i = 0; i < pictures; ++i) {
    manifest << "<item id=\"p" << i << "\" href=\"p" << i << ".png\" media-type=\"image/png\"/>";
  }
  std::ostringstream body;
  body << "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>t</title></head><body><p><a href=\"c"
       << chapters - 1 << ".xhtml\">last</a></p><p><img src=\"p" << pictures - 1
       << ".png\" alt=\"\"/></p></body></html>";
  std::vector<BookFile> files;
  files.push_back({.name = "META-INF/container.xml",
                   .contents = "<container xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\" version=\"1.0\">"
                               "<rootfiles><rootfile full-path=\"p.opf\" "
                               "media-type=\"application/oebps-package+xml\"/></rootfiles></container>"});
  files.push_back({.name = "p.opf",
                   .contents = "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\"><metadata "
                               "xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:title>t</dc:title></metadata>"
                               "<manifest>" +
                               manifest.str() + "</manifest><spine>" + spine.str() + "</spine></package>"});
  for (std::size_t i = 0; i < chapters; ++i) {
    files.push_back({.name = "c" + std::to_string(i) + ".xhtml", .contents = body.str()});
  }
  return files;
}

// The same with 1,600 pictures, whose spine lists the last chapter 3,000 times
// in all. The package's memory holds that, but the reader's workspace has no
// room for the table of the book's paths, of more than 27,000 bytes.
inline std::vector<BookFile> BookOfTooManyPaths(std::size_t chapters) {
  std::vector<BookFile> files = BookOfManyFiles(chapters, 1600);
  std::string& package = files.at(1).contents;
  const std::string last = "<itemref idref=\"c" + std::to_string(chapters - 1) + "\"/>";
  std::string more;
  for (int i = 1; i < 3000; ++i) {
    more += last;
  }
  package.insert(package.find(last), more);
  return files;
}

// A book of `chapters` documents, each of `paragraphs` paragraphs that hold
// `text`, with no style sheet, picture or table of contents. With `backwards`,
// the ZIP file holds its documents in reverse order: the same files, in a ZIP
// file of the same length, with a different directory.
inline std::vector<BookFile> BookOfChapters(std::size_t chapters, std::size_t paragraphs,
                                            const std::string& text = "xx", bool backwards = false) {
  const std::string container =
      "<?xml version=\"1.0\"?>\n<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">\n"
      "<rootfiles><rootfile full-path=\"OPS/content.opf\" media-type=\"application/oebps-package+xml\"/></rootfiles>\n"
      "</container>\n";
  std::string manifest;
  std::string spine;
  std::vector<BookFile> documents;
  for (std::size_t chapter = 0; chapter < chapters; ++chapter) {
    std::string id = "c";
    id.append(std::to_string(chapter));
    manifest.append("<item id=\"")
        .append(id)
        .append("\" href=\"text/")
        .append(id)
        .append(".xhtml\" media-type=\"application/xhtml+xml\"/>\n");
    spine.append("<itemref idref=\"").append(id).append("\"/>");
    std::string document =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<html xmlns=\"http://www.w3.org/1999/xhtml\">"
        "<head><title>t</title></head>\n<body>\n";
    for (std::size_t paragraph = 0; paragraph < paragraphs; ++paragraph) {
      document.append("<p>").append(text).append("</p>\n");
    }
    document.append("</body></html>\n");
    std::string name = "OPS/text/";
    name.append(id).append(".xhtml");
    documents.push_back({name, document});
  }
  const std::string opf =
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
      "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"2.0\" unique-identifier=\"id\">\n"
      "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n"
      "<dc:title>Chapters</dc:title><dc:language>en</dc:language>\n"
      "<dc:identifier id=\"id\">urn:uuid:4567</dc:identifier>\n"
      "</metadata>\n<manifest>\n" +
      manifest + "</manifest>\n<spine>\n" + spine + "\n</spine>\n</package>\n";
  std::vector<BookFile> files = {
      {"mimetype", "application/epub+zip"},
      {"META-INF/container.xml", container},
      {"OPS/content.opf", opf},
  };
  if (backwards) {
    files.insert(files.end(), documents.rbegin(), documents.rend());
  } else {
    files.insert(files.end(), documents.begin(), documents.end());
  }
  return files;
}

// Empties a chapter of a book that BookOfChapters() made, the first of them 0,
// so that it has nothing to show.
inline void EmptyChapter(std::vector<BookFile>& files, std::size_t chapter) {
  const std::string name = "OPS/text/c" + std::to_string(chapter) + ".xhtml";
  for (BookFile& file : files) {
    if (file.name == name) {
      const std::size_t from = file.contents.find("<p>");
      file.contents.erase(from, file.contents.find("</body>") - from);
    }
  }
}

// An entry of a table of contents: its label, and where it points to from the
// package's folder, such as "text/c1.xhtml#part".
struct ContentsPoint {
  std::string label;
  std::string target;
};

// Gives a book that BookOfChapters() made a table of contents, an NCX with
// `entries` in one list.
inline void AddContents(std::vector<BookFile>& files, const std::vector<ContentsPoint>& entries) {
  for (BookFile& file : files) {
    if (file.name == "OPS/content.opf") {
      const std::string manifest = "<manifest>";
      file.contents.insert(file.contents.find(manifest) + manifest.size(),
                           "<item id=\"ncx\" href=\"toc.ncx\" media-type=\"application/x-dtbncx+xml\"/>");
      const std::string spine = "<spine";
      file.contents.insert(file.contents.find(spine) + spine.size(), " toc=\"ncx\"");
    }
  }
  std::string ncx = "<ncx xmlns=\"http://www.daisy.org/z3986/2005/ncx/\" version=\"2005-1\"><navMap>";
  for (std::size_t i = 0; i < entries.size(); ++i) {
    ncx.append("<navPoint id=\"p")
        .append(std::to_string(i))
        .append("\"><navLabel><text>")
        .append(entries[i].label)
        .append("</text></navLabel><content src=\"")
        .append(entries[i].target)
        .append("\"/></navPoint>");
  }
  ncx.append("</navMap></ncx>");
  files.push_back({"OPS/toc.ncx", ncx});
}

}  // namespace bn::test
