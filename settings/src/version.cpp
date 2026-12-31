#include "settings/version.h"

#include "build_version.h"

namespace bn::reader {

const char* Version() noexcept { return kBuildVersion; }

const char* Release() noexcept { return kBuildRelease; }

const char* Commit() noexcept { return kBuildCommit; }

}  // namespace bn::reader
