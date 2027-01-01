#pragma once

#include "app/app.h"

// Each setup function (checks/setup.h) ends with a call to Added().

namespace bn::checks {

// Gives a check to the application. Returns the check, or null if the
// application did not accept it, in which case the application has destroyed
// it.
template <typename Check>
const Check* Added(reader::App& app, Check* check) noexcept {
  return app.Add(check) ? check : nullptr;
}

}  // namespace bn::checks
