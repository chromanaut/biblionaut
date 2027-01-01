#pragma once

namespace bn::hw {

// The longest time that ESP-IDF's driver waits for the card at one point of a
// command: for each block that it reads, and for the end of the busy signal
// after each block that it writes. A command that would wait longer fails.
//
// The SD Physical Layer Simplified Specification (version 6.00, 4.6.2.2)
// strongly recommends more than 500 ms. A turn of the loop in which a write
// fails can wait this long twice: for the write, and for the card to finish
// before the firmware starts the card again. Both waits must end before the
// watchdog's five seconds (CONFIG_ESP_TASK_WDT_TIMEOUT_S).
inline constexpr int kCardWaitMs = 1000;

// Stops every command to the card after the card rejects a write, until the
// firmware has started the card again. Without the gate, ESP-IDF's driver and
// FatFS would continue, and could report the write as successful, or no longer
// be able to read the card (docs/storage.md, Writes that the card rejects).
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

  // Call it after each read command.
  void ReadEnded() noexcept { wrote_ = false; }
  // Call it after each write command. `accepted` is whether the card accepted
  // every block.
  void WriteEnded(bool accepted) noexcept {
    wrote_ = true;
    closed_ = closed_ || !accepted;
  }
  // Call it after each status command. `clean` is whether the card answered and
  // reported no error. After a write, an error belongs to that write.
  void StatusRead(bool clean) noexcept { closed_ = closed_ || (wrote_ && !clean); }

 private:
  bool closed_ = false;
  bool wrote_ = false;  // Whether the last command that transferred data was a write.
};

}  // namespace bn::hw
