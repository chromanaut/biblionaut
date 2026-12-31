#pragma once

// The version of this build. cmake/write_version.cmake reads the commit at every
// build, so the version stays correct after a commit, a pull or an edit.

namespace bn::reader {

// The release and the commit, for example "0.1.0-dev+5e068ca". It ends with
// ".changed" if a tracked file had uncommitted changes.
const char* Version() noexcept;

// The two parts as the About list shows them: "0.1.0-dev", and "5e068ca" or
// "5e068ca, with changes". Commit() returns "unknown" for a build outside a Git
// checkout.
const char* Release() noexcept;
const char* Commit() noexcept;

}  // namespace bn::reader
