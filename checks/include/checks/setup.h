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

// Each function below allocates one device check and gives it to the
// application, which then owns it. docs/building.md (Firmwares that check one
// thing) lists the build switches that request the checks.
//
// A function returns the check, or null if it cannot allocate the check or the
// application accepts no more checks. In that case, the check does not run.
//
// Call each function at most once, before App::Start(). The application runs
// the check at start, and again at each press of the Power button.
//
// The source file of each check defines its function, so a firmware contains
// only the checks that its entry point requests.

// Tests storage (checks/storage_check.h).
const StorageCheck* CheckStorage(reader::App& app) noexcept;

// Reads every book on the card (checks/book_check.h). With `brief`, the check
// opens each book but does not read all of it. Do not combine it with the
// storage check, because both use the card.
const BookCheck* CheckBooks(reader::App& app, bool brief = false) noexcept;

// Times the layout code, and lays out the text on the card
// (checks/layout_check.h). Combine it only with the power check, because
// another check would use the card during the measurement.
const LayoutCheck* CheckLayout(reader::App& app) noexcept;

// Lays out the bundles on the card in pages, and times the work
// (checks/pages_check.h). Combine it only with the power check.
const PagesCheck* CheckPages(reader::App& app) noexcept;

// Makes a bundle of every book on the card, and times the work
// (checks/import_check.h). The bundles go in `folder`, or in the check's
// default folder if `folder` is empty. Also returns null if the check cannot
// allocate its other memory. Combine it only with the power check.
const ImportCheck* CheckImport(reader::App& app, std::string_view folder = {}) noexcept;

// Records the battery from the start onward (checks/power_check.h). It can run
// beside any other check, but a check that keeps the device busy leaves little
// to record. Do not combine it with a viewer, because it records the refreshes
// of the test pattern.
const PowerCheck* CheckPower(reader::App& app, const PowerCheck::Settings& settings) noexcept;

}  // namespace bn::checks
