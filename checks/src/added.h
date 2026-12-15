#pragma once

#include "reader/app.h"

// What each check's setup function (checks/setup.h) does last. Each check's
// source file defines its own setup function, so that a firmware links only
// the checks that its entry point sets up.

namespace bn::checks {

// Gives the application a check, and returns the check if the application
// took it. The application destroys a check that it does not take.
template <typename Check>
const Check* Added(reader::App& app, Check* check) noexcept {
  return app.Add(check) ? check : nullptr;
}

}  // namespace bn::checks
