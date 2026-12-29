#pragma once

#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <freertos/FreeRTOS.h>  // IWYU pragma: keep (FreeRTOS requires it before its other headers.)
#include <freertos/semphr.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/display.h"
#include "core/trace.h"
#include "hw/busy_watch.h"
#include "hw/plane_controller.h"

// UltraChip's UC82xx controllers of e-ink panels, on SPI: the UC8253 of the
// X3's panel (x3/display.cpp) and the UC8279C of the Eegoread A4's
// (eegoreada4/display.cpp).
//
// The controller keeps two images of the screen in its own memory, the old
// and the new. This driver writes rows of pixels into either, commands the
// controller to refresh the panel from them, and watches its BUSY line,
// which is low while the controller works, to know when it has finished. The
// driver holds no copy of the screen itself.
//
// What the two controllers have in common, and this driver does for both:
//
//  - The controller has no waveform of its own. The driver sends one, a bank
//    of tables, just before each refresh.
//  - After every refresh it copies the new image into the old, so both then
//    hold what the panel shows. Switching the voltages off changes neither.
//    Testing on an X3 and on an A4 Lite showed this, from what their
//    refreshes drew.
//  - Switching the drive voltages on and off are separate commands, each a
//    spell of BUSY. So a refresh is a chain of spells: the voltages on if
//    they are off, the refresh, and the voltages off if requested. The driver
//    sends the first at once, and each following one when Busy() finds that
//    the previous one is over.
//  - Its rows run the opposite way across the panel from the X4's. The driver
//    sends rows in reverse order (row y to the controller's row
//    height - 1 - y), so that the panel turns for reading as the X4's does.
//  - The driver does not read its memory back: whether it can be read is not
//    known.
//  - A write through the partial window ends without "data stop" (11h). When
//    the driver sent that command to an X3 after a window into the old-image
//    plane (the plane written after the new one), the controller held BUSY
//    low for over a second, with the voltages off: it had begun some work of
//    its own. The windows tried on the X3 never sent the command. Each write
//    still waits, for a bounded time, for BUSY to be high before it returns,
//    so that no work a write began causes the controller to reject the next
//    write.
//
// The controllers and their boards differ in the rest, which each board's
// own class supplies: its wiring and its panel's size (Uc82xxPanel), the bus,
// the values sent while setting up the panel, the waveforms, how to tell that
// a spell of BUSY has begun, and what must happen before a reset.
//
// The command numbers and their meanings are the controller's own.

namespace bn::hw {

// Everything a board states about its panel's wiring.
struct Uc82xxPanel {
  // The driver adds itself to the SPI bus `host`, which StartBus() sets up.
  spi_host_device_t host = SPI2_HOST;
  gpio_num_t select = GPIO_NUM_NC;
  gpio_num_t dataNotCommand = GPIO_NUM_NC;
  gpio_num_t reset = GPIO_NUM_NC;
  gpio_num_t busy = GPIO_NUM_NC;  // Low while the controller is working.
  int clockHz = 0;
  // The pins that stay driven while the chip sleeps lightly.
  std::span<const gpio_num_t> keptThroughSleep;

  // Called at the beginning of every refresh, before the driver sends any of
  // it, for a board that has something to settle before the panel changes.
  // It may wait. Null where the board has nothing.
  void (*beforeRefresh)() noexcept = nullptr;

  core::DisplaySize size{};

  // How long the reset line stays low, and how long the driver then waits
  // before it looks whether the controller is ready.
  std::uint32_t resetUs = 0;
  std::uint32_t afterResetMs = 0;
};

// A refresh's waveform: the "VCOM and data interval" sent with it, a table
// for the common electrode, and one for each combination of a pixel's bits in
// the old and the new image. The tables are in the order of the commands that
// load them.
struct Uc82xxBank {
  std::span<const std::uint8_t> interval;
  std::span<const std::uint8_t> common;
  std::span<const std::uint8_t> whiteToWhite;
  std::span<const std::uint8_t> blackToWhite;
  std::span<const std::uint8_t> whiteToBlack;
  std::span<const std::uint8_t> blackToBlack;
};

// One panel on such a controller. A board derives its driver from this class,
// and returns it as the firmware's plane controller. Not for use from two
// tasks at once; the interrupt handler of BUSY shares only the watch and the
// semaphore with the task (hw/busy_watch.h).
class Uc82xx : public PlaneController {
 public:
  core::DisplaySize Size() const noexcept override { return panel_.size; }
  // With its rows sent in reverse, the panel turns as the X4's does (see the
  // top of this file).
  core::PanelTurn ReadingTurn() const noexcept override { return core::PanelTurn::kClockwise; }
  std::uint32_t Levels() const noexcept override { return 4; }
  PlaneKeeping PlanesKept() const noexcept override { return PlaneKeeping::kCopying; }

  [[nodiscard]] bool WriteRows(DisplayPlane plane, std::uint16_t firstRow,
                               std::span<const std::uint8_t> rows) noexcept override;
  [[nodiscard]] bool WriteWindow(DisplayPlane plane, DisplayWindow window,
                                 std::span<const std::uint8_t> data) noexcept override;
  // This driver does not read back the controller's memory.
  [[nodiscard]] bool ReadRows(DisplayPlane /*plane*/, std::uint16_t /*firstRow*/,
                              std::span<std::uint8_t> /*rows*/) noexcept override {
    return false;
  }
  bool Busy() noexcept override;
  bool Failed() const noexcept override { return failed_; }
  [[nodiscard]] bool PowerOff() noexcept override;
  [[nodiscard]] bool Sleep() noexcept override;
  void Stop() noexcept override;

 protected:
  // `panel` must outlive the driver.
  explicit constexpr Uc82xx(const Uc82xxPanel& panel) noexcept : panel_(panel) {}
  ~Uc82xx() = default;  // Never destroyed through this class.

  // The controller's commands that a board's class sends.
  static constexpr std::uint8_t kPanelSetting = 0x00;
  static constexpr std::uint8_t kPowerSetting = 0x01;
  static constexpr std::uint8_t kPowerOff = 0x02;
  static constexpr std::uint8_t kPowerOffSequence = 0x03;
  static constexpr std::uint8_t kPowerOn = 0x04;
  static constexpr std::uint8_t kBoosterSoftStart = 0x06;
  static constexpr std::uint8_t kDataStop = 0x11;
  static constexpr std::uint8_t kPll = 0x30;
  static constexpr std::uint8_t kResolution = 0x61;
  static constexpr std::uint8_t kGateSourceStart = 0x65;
  static constexpr std::uint8_t kVcomDc = 0x82;
  static constexpr std::uint8_t kLevelSelection = 0xE1;

  // If the panel has not reported back this long after a command that switches
  // the voltages on or off, it never will.
  static constexpr std::int64_t kMaxPowerUs = 2'000'000;
  // The longest the driver waits for BUSY to be high after a reset, or after
  // it has written into a plane.
  static constexpr std::int64_t kMaxSettleUs = 1'000'000;
  // The buffer for data sent by DMA, which is also the most that one transfer
  // carries: eight whole rows of the wider panel, the X3's. A multiple of four
  // bytes.
  static constexpr std::size_t kBufferBytes = 792;

  // Start(), once the board's class has established that this is its board.
  [[nodiscard]] bool StartPanel() noexcept;

  // A refresh as one step of a chain.
  struct Refresh {
    const Uc82xxBank* bank;
    core::SpanId span;  // The trace's name for it.
  };
  // Starts `refreshes`, two at most, one after the other: the voltages on
  // first if they are off, and off at the end if requested.
  [[nodiscard]] bool StartChain(std::span<const Refresh> refreshes, AfterRefresh after) noexcept;

  // Sends a command that makes the controller busy (SendAndWatch()), and has
  // the interrupt record `span`, from now until BUSY rises at the end. The
  // watch gives up on the spell after `maxUs`.
  [[nodiscard]] bool BeginSpell(std::uint8_t command, core::SpanId span, std::uint32_t argument,
                                std::int64_t maxUs) noexcept;
  // Stops waiting for the end of a spell, if the handler has not already
  // taken it. Returns true if the end was still pending.
  bool StopExpecting() noexcept { return watch_.StopExpecting(); }
  BusyWatch& Watch() noexcept { return watch_; }
  // Waits for the interrupt to signal the end of a spell, for at most
  // `mostUs`. Returns false if it did not.
  bool AwaitSignal(std::int64_t mostUs) noexcept;

  bool BusyLow() const noexcept { return gpio_get_level(panel_.busy) == 0; }
  // Waits for BUSY to be high, for at most `maxUs`: for the first millisecond
  // by spinning, and then by yielding. Returns false if BUSY stays low.
  bool AwaitBusyHigh(std::int64_t maxUs) const noexcept;

  // Whether the panel's drive voltages may be up: from the command that
  // switches them on until the controller has finished switching them off, or
  // has been reset.
  bool VoltagesOn() const noexcept { return voltagesOn_; }
  void SetVoltagesOn(bool on) noexcept { voltagesOn_ = on; }
  // Records that the controller has finished its last command. Only then are
  // voltages off that it was told to switch off.
  void NoteSpellOver() noexcept;

  // A command and its parameter bytes. A sequence of commands that belongs
  // together needs the bus held (HoldBus()): the driver holds it while it
  // calls SendSetUp(), SendAndWatch() and SwitchOffForSleep(), but not while
  // it calls BeforeReset().
  template <typename... Parameters>
  [[nodiscard]] bool Command(std::uint8_t command, Parameters... parameters) noexcept {
    if (!SendCommand(command)) {
      return false;
    }
    if constexpr (sizeof...(Parameters) > 0) {
      const std::array<std::uint8_t, sizeof...(Parameters)> bytes{parameters...};
      return SendData(bytes);
    }
    return true;
  }
  // Fills the first `rows` rows of a plane with white. The controller has no
  // command that does that by itself.
  [[nodiscard]] bool FillWhite(DisplayPlane plane, std::uint16_t rows) noexcept;

  static constexpr std::uint8_t LowByte(std::uint16_t value) noexcept { return static_cast<std::uint8_t>(value); }
  static constexpr std::uint8_t HighByte(std::uint16_t value) noexcept {
    return static_cast<std::uint8_t>(value >> 8U);
  }

 private:
  // ---- What each board's class supplies ----

  // Sets up the SPI bus that the panel is on. The driver calls it until the
  // panel's pins are set up.
  [[nodiscard]] virtual bool StartBus() noexcept = 0;
  // Configures the controller, which has just been reset, and fills both
  // planes with white.
  [[nodiscard]] virtual bool SendSetUp() noexcept = 0;
  // Sends `command`, which makes the controller busy, and has the interrupt
  // watch for the end of `spell`. Returns false if the command failed, or if
  // the board's class can tell that the controller did not begin.
  [[nodiscard]] virtual bool SendAndWatch(std::uint8_t command, const BusySpell& spell) noexcept = 0;
  // Switches the voltages off and waits for that to end, before deep sleep.
  // Returns false if the controller must not go to sleep.
  [[nodiscard]] virtual bool SwitchOffForSleep() noexcept = 0;
  // Called just before the driver resets the controller.
  virtual void BeforeReset() noexcept {}

  // ---- The rest is this driver's own ----

  // A step of a refresh's chain: each is one spell of BUSY.
  struct Step {
    std::uint8_t command;
    const Uc82xxBank* bank;  // Sent before a refresh.
    core::SpanId span;       // The trace's name for the spell.
    std::uint32_t argument;
  };

  bool Attach() noexcept;
  bool SetUp(std::uint32_t& busyCycles) noexcept;
  void PulseReset() const noexcept;
  void Forget() noexcept;

  void ClearChain() noexcept;
  void Add(const Step& step) noexcept;
  bool SendNextStep() noexcept;
  bool SendBank(const Uc82xxBank& bank) noexcept;

  bool HoldBus() noexcept;
  void ReleaseBus() noexcept;
  bool Write(DisplayPlane plane, DisplayWindow window, std::span<const std::uint8_t> data) noexcept;
  bool SendWindow(DisplayPlane plane, DisplayWindow window, std::span<const std::uint8_t> data) noexcept;
  bool SendCommand(std::uint8_t command) noexcept;
  bool SendData(std::span<const std::uint8_t> data) noexcept;
  bool SendRowsReversed(std::span<const std::uint8_t> data, std::size_t rowBytes) noexcept;
  template <typename Fill>
  bool SendRun(std::size_t count, std::size_t most, Fill fill) noexcept;
  bool Transmit(std::size_t count) noexcept;

  static void OnBusyRose(void* context) noexcept;

  const Uc82xxPanel& panel_;
  spi_device_handle_t device_ = nullptr;
  SemaphoreHandle_t idle_ = nullptr;  // Given by the interrupt when BUSY rises.
  StaticSemaphore_t idleStorage_ = {};
  bool attached_ = false;
  bool started_ = false;
  bool failed_ = false;
  bool voltagesOn_ = false;    // VoltagesOn().
  bool switchingOff_ = false;  // The controller is switching them off (NoteSpellOver()).

  // The steps of the refresh in progress, with the next one to send at
  // `next_`: at most the voltages on, two refreshes and the voltages off.
  std::array<Step, 4> chain_{};
  std::size_t length_ = 0;
  std::size_t next_ = 0;

  // Shared with the interrupt handler, which may run on a different core from
  // the task: which side owns a spell of BUSY, and what the spell is
  // (hw/busy_watch.h).
  BusyWatch watch_;

  alignas(4) std::array<std::uint8_t, kBufferBytes> buffer_{};
};

}  // namespace bn::hw
