#pragma once

namespace bn::hw {

// The longest that ESP-IDF's driver waits for the card at one point in a
// command: for each block of data that it reads, and for the end of the busy
// signal after each block that it writes. A command that would wait longer
// fails.
//
// The SD Physical Layer Simplified Specification (version 6.00, 4.6.2.2)
// lets a card stay busy for 250 ms, and an SDXC card for 500 ms, and strongly
// recommends that a host allow more than 500 ms for either. The watchdog
// allows a turn of the loop five seconds (CONFIG_ESP_TASK_WDT_TIMEOUT_S). A
// turn in which a write fails can wait this long twice: for the write, and
// for the card to finish it before the firmware starts the card again.
inline constexpr int kCardWaitMs = 1000;

// Closes when the card rejects a write, and then stops every command to the
// card until the firmware has started the card again. Without it, ESP-IDF's
// driver and FatFS continue, and lose the error or the card:
//
//   - After a write of several blocks fails, the driver asks the card how
//     many blocks it wrote. If the card answers, the driver reports the
//     write as successful.
//   - The driver reads the card's status twice after a write, and ignores
//     the first answer. A card reports an error in one answer only.
//   - FatFS keeps a sector of its tables that it could not write in its only
//     buffer, and writes it again before it reads any other sector. A card
//     that rejects every write can then no longer be read.
//   - FatFS ignores a failed write of the second allocation table.
//
// The storage's lock serializes the calls.
class WriteGate {
 public:
  bool Closed() const noexcept { return closed_; }
  void Close() noexcept { closed_ = true; }
  void Open() noexcept {
    closed_ = false;
    wrote_ = false;
  }

  // A read command has ended.
  void ReadEnded() noexcept { wrote_ = false; }
  // A write command has ended. `accepted` is whether the card accepted every
  // block.
  void WriteEnded(bool accepted) noexcept {
    wrote_ = true;
    closed_ = closed_ || !accepted;
  }
  // A status command has ended. `clean` is whether the card answered it and
  // reported no error. After a write, an error is that write's.
  void StatusRead(bool clean) noexcept { closed_ = closed_ || (wrote_ && !clean); }

 private:
  bool closed_ = false;
  bool wrote_ = false;  // Whether the last command that moved data was a write.
};

}  // namespace bn::hw
