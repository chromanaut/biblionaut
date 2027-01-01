#pragma once

#include "s3panel/panel_controller.h"

namespace bn::hw {

// Returns the controller of the PaperS3's panel, with the PaperS3's pins and
// power. Its Start() fails on any other board. Every refresh switches on the
// panel's high voltages (docs/papers3.md, The panel).
S3PanelController& PaperS3Panel() noexcept;

}  // namespace bn::hw
