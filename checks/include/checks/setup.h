#pragma once

#include <string_view>

#include "checks/power_check.h"

namespace bn::reader {
class App;
}  // namespace bn::reader

namespace bn::checks {

class BookCheck;
class ImportCheck;
class LayoutCheck;
class PagesCheck;
class StorageCheck;

// Sets up each device check in an application: allocates the check, with
// what it needs of the application's services (App::Device()) and its stream
// (App::Stream()), and gives it to the application (App::Add()), which owns
// it from then on. An entry point calls the function of each check that its
// build switch or its environment requests. Each check's source file defines
// its function, so a firmware built without a check's switch contains none
// of the check's code, nor its metrics.
//
// Each check is one block of the heap, allocated only when requested: the
// storage check is 9 KB, the book check 109 KB, the layout check 93 KB, the
// pages check 60 KB, the import check 177 KB (plus 20 KB that it allocates
// beside itself) and the power check 1.6 KB.
//
// Each function returns the check, or null if there is no memory for it or
// the application takes no more checks; the check then does not run. Call
// each at most once, before App::Start(). The application runs a check once
// at start, and again whenever the Power button is pressed.

// Tests storage (checks/storage_check.h).
const StorageCheck* CheckStorage(reader::App& app) noexcept;

// Reads every book on the card from end to end (checks/book_check.h). Do
// not combine it with CheckStorage(): the two checks would interfere with
// each other on the card. With `brief`, the check opens each book and reads
// none of them through.
const BookCheck* CheckBooks(reader::App& app, bool brief = false) noexcept;

// Times the layout code (checks/layout_check.h) and lays out the text on the
// card. Without a hyphenation table on the card, the check uses the built-in
// table of the application's default language, since its text names no
// language of its own. Do not combine it with CheckStorage() or
// CheckBooks(), which would use the card while this check is being timed.
const LayoutCheck* CheckLayout(reader::App& app) noexcept;

// Lays out the chapters of the bundles on the card in pages, in each way
// that someone reading can reach a page, and times the work
// (checks/pages_check.h). The built-in tables hyphenate words. Do not
// combine it with the other checks, which would use the card while this
// check is being timed.
const PagesCheck* CheckPages(reader::App& app) noexcept;

// Makes a bundle of every book on the card, imports every chapter of it,
// and times the work (checks/import_check.h). The check makes the bundles
// in `folder`, or in its default folder if `folder` is empty. It also
// returns null if the check cannot allocate the memory it needs beside
// itself. Do not combine it with the other checks, which would use the card
// while this check is being timed.
const ImportCheck* CheckImport(reader::App& app, std::string_view folder = {}) noexcept;

// Records what the device does with its battery (checks/power_check.h), from
// the start onward. It combines with any of the other checks, though a
// check that keeps the device working leaves little to record. It does not
// combine with the viewers, since the refreshes it records are the test
// pattern's.
const PowerCheck* CheckPower(reader::App& app, const PowerCheck::Settings& settings) noexcept;

}  // namespace bn::checks
