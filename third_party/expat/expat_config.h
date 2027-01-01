// Biblionaut's settings for expat. expat's sources include this file instead
// of the one that expat's own build generates.
//
// To save memory and flash, the settings leave out everything that the XML
// parser (epub/xml.h) does not use.
#ifndef EXPAT_CONFIG_H
#define EXPAT_CONFIG_H 1

// Little-endian, as every desktop and device that Biblionaut supports is.
#define BYTEORDER 1234

// Turns off the expansion of general entities, so that no document can make
// the parser expand entities without end. expat reports an entity that the
// document declares as the reference itself, as written, and an undeclared
// entity, such as &nbsp;, by name (epub/xml.h states when). XML's five
// predefined entities (&amp; and the rest) still work.
#define XML_GE 0

// Keeps no bytes of the document as context for an error message. expat still
// reports an error's line and offset.
#define XML_CONTEXT_BYTES 0

// XML_DTD (parameter entities and external subsets) and XML_NS (namespace
// processing) stay undefined, because the parser uses neither.

// expat salts its hash tables with random numbers. To compile, it needs either
// the name of a source of random numbers or XML_POOR_ENTROPY, which allows a
// weak salt.
// Biblionaut's parser always sets the salt itself (epub/src/xml.cpp), so expat
// never uses the weak one.
#define XML_POOR_ENTROPY 1

#define HAVE_STDINT_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRING_H 1
#ifndef _WIN32
#define HAVE_UNISTD_H 1
#endif

#endif  // EXPAT_CONFIG_H
