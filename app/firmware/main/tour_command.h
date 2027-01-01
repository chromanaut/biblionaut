#pragma once

namespace bn::firmware {

// After a reset over USB, waits a second for a command from the computer, such as
// one that clears the files of a book for a cold tour (reader::ClearTourCache()).
// Call it before anything opens a file on the card. Returns true if the command
// ends this run, even if the command failed: do not start the application then.
// Returns false for a command that only selects a glyph trial.
[[nodiscard]] bool RunTourCommand() noexcept;

}  // namespace bn::firmware
