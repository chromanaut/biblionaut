#pragma once

namespace bn::firmware {

// On a USB reset, allow a host to prepare a cold run before the tour
// opens anything. A maintenance boot ends here, even on a clearing error.
[[nodiscard]] bool RunTourCommand() noexcept;

}  // namespace bn::firmware
