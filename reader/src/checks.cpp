#include "reader/checks.h"

#include <new>
#include <string_view>

#include "built_in_tables.h"
#include "epub/memory_budget.h"
#include "hyphenation/built_in.h"
#include "reader/app.h"
#include "reader/book_check.h"
#include "reader/import_check.h"
#include "reader/layout_check.h"
#include "reader/pages_check.h"
#include "reader/power_check.h"
#include "reader/storage_check.h"

namespace bn::reader {

namespace {

// Gives the application a check, and returns the check if the application
// took it. The application destroys a check that it does not take.
template <typename Check>
const Check* Added(App& app, Check* check) noexcept {
  return app.Add(check) ? check : nullptr;
}

}  // namespace

const StorageCheck* CheckStorage(App& app) noexcept {
  return Added(app, new (std::nothrow) StorageCheck(app.Device().storage));
}

const BookCheck* CheckBooks(App& app, bool brief) noexcept {
  const Services& device = app.Device();
  return Added(app, new (std::nothrow) BookCheck(device.storage, device.clock, app.Stream(), brief));
}

const LayoutCheck* CheckLayout(App& app) noexcept {
  const Services& device = app.Device();
  return Added(app, new (std::nothrow)
                        LayoutCheck(device.storage, device.clock, app.Stream(), BuiltInTableOf(kDefaultLanguage)));
}

const PagesCheck* CheckPages(App& app) noexcept {
  const Services& device = app.Device();
  return Added(app, new (std::nothrow) PagesCheck(device.storage, device.clock, app.Stream(), hyphenation::BuiltIn(),
                                                  kDefaultLanguage));
}

const ImportCheck* CheckImport(App& app, std::string_view folder) noexcept {
  const Services& device = app.Device();
  auto* check = new (std::nothrow) ImportCheck(device.storage, device.clock, app.Stream(), folder,
                                               epub::BudgetForPsram(device.heapPsramBytes), &device.fonts);
  // The check does not run without the memory it allocates beside itself.
  if (check != nullptr && !check->HasMemory()) {
    delete check;
    return nullptr;
  }
  return Added(app, check);
}

const PowerCheck* CheckPower(App& app, const PowerCheck::Settings& settings) noexcept {
  const Services& device = app.Device();
  return Added(app, new (std::nothrow) PowerCheck(device.storage, device.clock, device.power, device.input,
                                                  app.Viewer(), app.Stream(), device.startCause, settings,
                                                  device.startDetail != nullptr ? device.startDetail : ""));
}

}  // namespace bn::reader
