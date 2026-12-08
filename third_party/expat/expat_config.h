// The settings with which Biblionaut builds expat. expat's sources include
// this file in place of the one that expat's own build would write.
//
// The settings are for reading EPUBs on a device with little memory: they
// leave out everything that an EPUB's XML does not need.
#ifndef EXPAT_CONFIG_H
#define EXPAT_CONFIG_H 1

// Both the desktops that build this and the device store the low byte first.
#define BYTEORDER 1234

// expat does not expand general entities: an entity that a document
// declares for itself comes out as the reference that the document wrote,
// and expat reports HTML's entities, such as &nbsp;, by name. The five
// entities that every XML document has (&amp; and the rest) still work.
// With no expansion, no document can make the parser expand entities
// without end.
#define XML_GE 0

// expat keeps no bytes of the document for showing where an error was. It
// still reports the line and offset of an error.
#define XML_CONTEXT_BYTES 0

// XML_DTD (parameter entities and external subsets) and XML_NS (namespace
// processing) are left undefined: neither is used.

// expat needs a source of random numbers for the salt of its hash tables,
// and refuses to compile without either one or this setting. This build
// gives it this setting, which expat never uses, because whoever creates
// the parser always sets the salt (epub/xml.h).
#define XML_POOR_ENTROPY 1

#define HAVE_STDINT_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRING_H 1
#ifndef _WIN32
#define HAVE_UNISTD_H 1
#endif

#endif  // EXPAT_CONFIG_H
