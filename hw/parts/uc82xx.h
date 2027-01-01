#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/display.h"
#include "core/trace.h"
#include "hw/busy_watch.h"
#include "hw/plane_controller.h"
#include "parts/spi_panel_link.h"

// UltraChip's UC82xx controllers of e-ink panels, on SPI: the UC8253 of the X3
// and the UC8279C of the Eegoread A4. docs/panel-and-buttons.md (The X3's
// panel) explains how the firmware uses them.
//
// The controller keeps an old and a new image of the screen in its own memory.
// This driver writes rows of pixels into either image, commands the controller
// to refresh the panel from them, and watches BUSY, which is low while the
// controller works (parts/spi_panel_link.h). After every refresh, the
// controller copies the new image over the old image.
//
// A refresh is a chain of steps: the drive voltages on if they are off, the
// refresh, and the voltages off if requested. The driver sends the first step
// immediately, and each later step when Busy() finds that the previous step is
// over. Just before each refresh, it sends a waveform, because the controller
// has none.
//
// The driver sends the rows in reverse, because the controller's rows run the
// opposite way across the panel from the X4's. It does not read the
// controller's memory. No test has shown whether the controller can return it.
//
// Do not end a write through the partial window with "data stop" (11h). On an
// X3, the driver wrote the new plane, then a window into the old plane, and
// then sent "data stop". The controller held BUSY low for over a second, and
// then rejected the next write.
//
// Each board's class (x3/display.cpp, eegoreada4/display.cpp) supplies what
// differs: Uc82xxPanel, the waveforms, and the functions under "What each
// board's class supplies" below.

namespace bn::hw {

// What a board states about its panel.
struct Uc82xxPanel {
  // StartBus() sets up the bus.
  SpiPanelWiring wiring;

  // The driver calls this at the beginning of every refresh, before it sends
  // any command. A board uses it to confirm that the press that started the
  // device was long enough (hw/power_on_hold.h). It may wait. Null if the board
  // does not need it.
  void (*beforeRefresh)() noexcept = nullptr;

  core::DisplaySize size{};

  // The time for which the reset line stays low, and the time that the driver
  // then waits before it checks whether the controller is ready.
  std::uint32_t resetUs = 0;
  std::uint32_t afterResetMs = 0;
};

// The waveform of a refresh: the "VCOM and data interval" setting, a table for
// the common electrode, and a table for each combination of a pixel's bits in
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

// One panel on a UC82xx. A board derives its driver from this class, and
// returns it as the firmware's plane controller. Not for use from two tasks at
// once.
class Uc82xx : public PlaneController {
 public:
  // The size of the buffer in which the driver generates the data that it
  // sends, and the most bytes of one transfer. It is a multiple of four, and
  // holds eight whole rows of the X3's panel, the wider of the two.
  static constexpr std::size_t kBufferBytes = 792;

  core::DisplaySize Size() const noexcept override { return panel_.size; }
  // The panel turns as the X4's does, because the driver sends its rows in
  // reverse.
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
  explicit constexpr Uc82xx(const Uc82xxPanel& panel) noexcept
      : panel_(panel), link_(panel.wiring, SpiPanelLink::Busy::kLow, buffer_) {}
  ~Uc82xx() = default;  // Never destroyed through this class.

  // The commands that a board's class sends.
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

  // The longest that the driver waits for the interrupt handler to report that
  // the voltages have finished switching on or off. After that, only the level
  // of BUSY counts (Busy()).
  static constexpr std::int64_t kMaxPowerUs = 2'000'000;
  // The longest that the driver waits for BUSY to be high after a reset or a
  // write into a plane.
  static constexpr std::int64_t kMaxSettleUs = 1'000'000;

  // Starts the panel. The board's Start() calls this after it has confirmed
  // that the device is its board.
  [[nodiscard]] bool StartPanel() noexcept;

  // A refresh, as one step of a chain.
  struct Refresh {
    const Uc82xxBank* bank;
    core::SpanId span;  // The trace's name for it.
  };
  // Starts a chain of `refreshes`, at most two. The chain first switches the
  // voltages on if they are off, and switches them off at the end if `after`
  // requests it.
  [[nodiscard]] bool StartChain(std::span<const Refresh> refreshes, AfterRefresh after) noexcept;

  // Sends a command that makes the controller busy (SendAndWatch()). The
  // interrupt handler records `span` from now until BUSY rises at the end.
  // After `maxUs`, the watch stops waiting for the end.
  [[nodiscard]] bool BeginSpell(std::uint8_t command, core::SpanId span, std::uint32_t argument,
                                std::int64_t maxUs) noexcept;
  // Stops waiting for the end of a BUSY period, unless the handler has already
  // taken the end (BusyWatch::TakeEnd()). Returns whether the end was still
  // pending.
  bool StopExpecting() noexcept { return link_.Watch().StopExpecting(); }
  BusyWatch& Watch() noexcept { return link_.Watch(); }
  // Waits for `mostUs`, to within a tick, until the interrupt signals the end of
  // a BUSY period. Returns false if it did not.
  bool AwaitSignal(std::int64_t mostUs) noexcept { return link_.AwaitSignal(mostUs); }

  bool BusyLow() const noexcept { return link_.Working(); }
  // Waits for at most `maxUs` until BUSY is high. Spins for the first
  // millisecond, and then yields to other tasks. Returns false if BUSY stays
  // low.
  bool AwaitBusyHigh(std::int64_t maxUs) const noexcept;

  // Returns whether the panel's drive voltages may be up: from the command that
  // switches them on until the controller has finished switching them off, or
  // has been reset.
  bool VoltagesOn() const noexcept { return voltagesOn_; }
  void SetVoltagesOn(bool on) noexcept { voltagesOn_ = on; }
  // Records that the controller has finished its last command. If that command
  // switched the voltages off, they count as off only from this call.
  void NoteSpellOver() noexcept;

  // Sends a command and its parameter bytes. The caller must hold the bus
  // (SpiPanelLink::Hold()). The driver holds it while it calls SendSetUp(),
  // SendAndWatch(), and SwitchOffForSleep(), but not while it calls
  // BeforeReset().
  template <typename... Parameters>
  [[nodiscard]] bool Command(std::uint8_t command, Parameters... parameters) noexcept {
    return link_.Command(command, parameters...);
  }
  // Fills the first `rows` rows of a plane with white, by sending them. The
  // controller has no command for this.
  [[nodiscard]] bool FillWhite(DisplayPlane plane, std::uint16_t rows) noexcept;

  static constexpr std::uint8_t LowByte(std::uint16_t value) noexcept { return static_cast<std::uint8_t>(value); }
  static constexpr std::uint8_t HighByte(std::uint16_t value) noexcept {
    return static_cast<std::uint8_t>(value >> 8U);
  }

 private:
  // ---- What each board's class supplies ----

  // Sets up the panel's SPI bus, unless it has already done so. The driver
  // calls this at every start.
  [[nodiscard]] virtual bool StartBus() noexcept = 0;
  // Configures the controller after a reset, and fills both planes with white.
  [[nodiscard]] virtual bool SendSetUp() noexcept = 0;
  // Sends `command`, which makes the controller busy, and makes the interrupt
  // handler watch for the end of `spell`. Returns false if the command failed,
  // or if the board's class can tell that the controller did not begin.
  [[nodiscard]] virtual bool SendAndWatch(std::uint8_t command, const BusySpell& spell) noexcept = 0;
  // Switches the voltages off before deep sleep, and waits until they are off.
  // Returns false if the controller must not go to sleep.
  [[nodiscard]] virtual bool SwitchOffForSleep() noexcept = 0;
  // Called just before the driver resets the controller.
  virtual void BeforeReset() noexcept {}

  // ---- The rest is this driver's own ----

  // A step of a chain, which is one BUSY period.
  struct Step {
    std::uint8_t command;
    const Uc82xxBank* bank;  // The waveform to send before a refresh.
    core::SpanId span;       // The trace's name for the step.
    std::uint32_t argument;
  };

  bool SetUp(std::uint32_t& busyCycles) noexcept;
  void Forget() noexcept;

  void ClearChain() noexcept;
  void Add(const Step& step) noexcept;
  bool SendNextStep() noexcept;
  bool SendBank(const Uc82xxBank& bank) noexcept;

  bool Write(DisplayPlane plane, DisplayWindow window, std::span<const std::uint8_t> data) noexcept;
  bool SendWindow(DisplayPlane plane, DisplayWindow window, std::span<const std::uint8_t> data) noexcept;
  bool SendRowsReversed(std::span<const std::uint8_t> data, std::size_t rowBytes) noexcept;

  const Uc82xxPanel& panel_;
  alignas(4) std::array<std::uint8_t, kBufferBytes> buffer_{};
  SpiPanelLink link_;
  bool started_ = false;
  bool failed_ = false;
  bool voltagesOn_ = false;    // VoltagesOn().
  bool switchingOff_ = false;  // Whether the controller is switching them off (NoteSpellOver()).

  // The steps of the refresh in progress, and the index of the next step to
  // send. The longest chain switches the voltages on, makes two refreshes, and
  // switches the voltages off.
  std::array<Step, 4> chain_{};
  std::size_t length_ = 0;
  std::size_t next_ = 0;
};

}  // namespace bn::hw
