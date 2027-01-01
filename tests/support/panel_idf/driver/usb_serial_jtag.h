#pragma once

// A stand-in for ESP-IDF's header (idf_model.h).

// Returns the value that a test sets (ComputerConnected()).
bool usb_serial_jtag_is_connected();
