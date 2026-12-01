#include "t5/first_light.h"

#include <driver/gpio.h>
#include <esp_heap_caps.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "hw/drive_codes.h"
#include "hw/frame_clock.h"
#include "t5/board.h"
#include "t5/panel_bus.h"
#include "t5/panel_power.h"

#ifndef BN_T5_VCOM_MV
#define BN_T5_VCOM_MV 1600
#endif

namespace bn::hw {

namespace {

constexpr std::uint16_t kColumns = 960;
constexpr std::uint16_t kRows = T5PanelBus::kRows;
constexpr std::size_t kRowBytes = T5PanelBus::kRowBytes;
constexpr std::size_t kSentBytes = T5PanelBus::kSentBytes;
constexpr std::size_t kPictureRowBytes = kColumns / 8;
// The source driver's clock, as the T5S3-Reader runs it on this board.
constexpr std::uint32_t kClockHz = 16'000'000;

// Each row driven 50 us a frame. epdiy's two-level mode for this panel is
// five frames of 100 us a row (THIRD_PARTY.md); the pictures below are
// tried at five frames and three. The gate driver passes four outputs
// before the panel's first row, as M5GFX starts a frame on this panel
// (THIRD_PARTY.md).
constexpr FrameTiming kTiming{.rowUs = 50, .gapUs = 2, .rowsBeforeFirst = 4};
constexpr int kClearFrames = 10;
// A row driven longer than its time by more than this is counted as over.
constexpr std::uint32_t kDriveSlackUs = 2;

// VCOM let float for 25 seconds of frames that drive nothing, measured at
// a tenth of a second and every second after: VCOM has 4.7 uF on it, so
// the floating line moves slowly, on the T5 along an exponential with a
// time constant of about 3.7 s, of which 25 s is nearly seven. Taken only
// if the last three readings are within 10 mV of each other and between
// 0.5 and 3 V, which a panel's VCOM is (the chip can set 0 to 5.11 V).
constexpr std::uint64_t kFloatUs = 25'000'000;
constexpr std::uint64_t kFirstReadingUs = 100'000;
constexpr std::uint64_t kReadingEveryUs = 1'000'000;
constexpr std::size_t kVcomReadings = 26;
constexpr std::size_t kSettledReadings = 3;
constexpr std::uint16_t kVcomSettledMv = 10;
constexpr std::uint16_t kVcomLeastMv = 500;
constexpr std::uint16_t kVcomMostMv = 3000;

// A fast refresh's frames: every changed pixel driven toward what it is to
// show, then those turning white driven on alone, which they need more of.
constexpr int kChangeFrames = 4;
constexpr int kWhiteFrames = 4;
constexpr DriveTable kDriveToWhiteOnly{Drive::kNone, Drive::kWhite, Drive::kNone, Drive::kNone};

// The test picture's frames: three came close to solid black, five gave it.
constexpr int kPictureFrames = 4;

constexpr gpio_num_t kPinBoot = GPIO_NUM_0;
constexpr std::uint8_t kKeyBit = 0x04;

std::uint64_t Now() noexcept { return static_cast<std::uint64_t>(esp_timer_get_time()); }

// What a press was.
enum class Press : std::uint8_t { kKey, kBoot };

bool KeyDown() noexcept {
  std::uint8_t port = 0xFF;
  return ReadT5Keys(port) && (port & kKeyBit) == 0;
}

bool BootDown() noexcept { return gpio_get_level(kPinBoot) == 0; }

// Waits for the user key or BOOT to be pressed and let go.
Press WaitForPress() noexcept {
  while (!KeyDown() && !BootDown()) {
    vTaskDelay(pdMS_TO_TICKS(20));
  }
  const Press press = BootDown() ? Press::kBoot : Press::kKey;
  while (KeyDown() || BootDown()) {
    vTaskDelay(pdMS_TO_TICKS(20));
  }
  return press;
}

// Lines two pixels wide, 8, 16, 24 and 32 pixels in from the panel's
// edges, each all the way round: how many show on a side says how much of
// it the bezel hides.
constexpr std::array<std::uint16_t, 4> kMarkersIn = {8, 16, 24, 32};
constexpr std::uint16_t kMarkerWidth = 2;

bool OnMarker(std::uint16_t row, std::uint16_t column) noexcept {
  for (const std::uint16_t in : kMarkersIn) {
    const bool inside = row >= in && row < kRows - in && column >= in && column < kColumns - in;
    const bool atEdge = row < in + kMarkerWidth || row >= kRows - in - kMarkerWidth || column < in + kMarkerWidth ||
                        column >= kColumns - in - kMarkerWidth;
    if (inside && atEdge) {
      return true;
    }
  }
  return false;
}

// The test pictures, a bit a pixel, a set bit white. `moved` puts the
// square a square's width to the right, for a fast refresh to move it.
bool Black(std::uint16_t row, std::uint16_t column, bool moved) noexcept {
  if (OnMarker(row, column)) {
    return true;
  }
  // A square near the panel's first row and column.
  const std::uint16_t left = moved ? 160 : 40;
  if (row >= 40 && row < 140 && column >= left && column < left + 100) {
    return true;
  }
  // An F, which is not the same mirrored either way.
  if (row >= 180 && row < 420 && column >= 300 && column < 320) {
    return true;
  }
  if (row >= 180 && row < 200 && column >= 300 && column < 440) {
    return true;
  }
  if (row >= 290 && row < 310 && column >= 300 && column < 400) {
    return true;
  }
  // Lines down and to the right, a pixel wide, two and three: straight if
  // the four pixels of each byte are in the order they are meant to be, and
  // dotted if not.
  if (row >= 100 && row < 300) {
    const int along = static_cast<int>(column) - static_cast<int>(row);
    if (along == 500 || (along >= 540 && along < 542) || (along >= 580 && along < 583)) {
      return true;
    }
  }
  return false;
}

void PictureRow(std::uint16_t row, bool moved, std::span<std::uint8_t> out) noexcept {
  std::fill(out.begin(), out.end(), 0xFF);
  for (std::uint16_t column = 0; column < kColumns; ++column) {
    if (Black(row, column, moved)) {
      out[column / 8] = static_cast<std::uint8_t>(static_cast<unsigned>(out[column / 8]) & ~(0x80U >> (column % 8U)));
    }
  }
}

// A frame in which every pixel has the same drive.
class FlatRows final : public FrameRows {
 public:
  explicit FlatRows(Drive drive) noexcept : byte_(DriveByte(drive)) {}
  // The codes alone: the bytes after them, sent as nothing, are left so.
  void Row(std::uint16_t /*row*/, std::span<std::uint8_t> codes) noexcept override {
    std::fill(codes.begin(), codes.begin() + kRowBytes, byte_);
  }

 private:
  std::uint8_t byte_;
};

// A frame of a picture: each pixel driven by `table`, from the first
// picture to the second, each drawn whole beforehand (Pictures), so that a
// row is made in a few microseconds while the row before is driven.
class PictureRows final : public FrameRows {
 public:
  PictureRows(const DriveTable& table, const std::uint8_t* from, const std::uint8_t* to) noexcept
      : rows_(table, T5PanelBus::kPixelOrder), from_(from), to_(to) {}
  void Row(std::uint16_t row, std::span<std::uint8_t> codes) noexcept override {
    const std::size_t at = static_cast<std::size_t>(row) * kPictureRowBytes;
    (void)rows_.Make(std::span<const std::uint8_t>(from_ + at, kPictureRowBytes),
                     std::span<const std::uint8_t>(to_ + at, kPictureRowBytes), kColumns, codes.first(kRowBytes));
  }

 private:
  DriveRows rows_;
  const std::uint8_t* from_;
  const std::uint8_t* to_;
};

// The test picture and the one with its square moved, a bit a pixel, in
// PSRAM, drawn once.
struct Pictures {
  std::uint8_t* still = nullptr;
  std::uint8_t* moved = nullptr;

  bool Draw() noexcept {
    constexpr std::size_t kBytes = static_cast<std::size_t>(kRows) * kPictureRowBytes;
    still = still != nullptr ? still : static_cast<std::uint8_t*>(heap_caps_malloc(kBytes, MALLOC_CAP_SPIRAM));
    moved = moved != nullptr ? moved : static_cast<std::uint8_t*>(heap_caps_malloc(kBytes, MALLOC_CAP_SPIRAM));
    if (still == nullptr || moved == nullptr) {
      return false;
    }
    for (std::uint16_t row = 0; row < kRows; ++row) {
      const std::size_t at = static_cast<std::size_t>(row) * kPictureRowBytes;
      PictureRow(row, false, std::span<std::uint8_t>(still + at, kPictureRowBytes));
      PictureRow(row, true, std::span<std::uint8_t>(moved + at, kPictureRowBytes));
    }
    return true;
  }
};

// A row as it is sent, in memory the bus can send from: all of it nothing
// to begin with, which the bytes after the codes stay.
std::uint8_t* TakeRow() noexcept {
  auto* row = static_cast<std::uint8_t*>(heap_caps_malloc(kSentBytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
  if (row != nullptr) {
    std::fill(row, row + kSentBytes, DriveByte(Drive::kNone));
  }
  return row;
}

// Three rows of codes, kept for as long as the firmware runs.
struct RowBuffers {
  std::uint8_t* first = nullptr;
  std::uint8_t* second = nullptr;
  std::uint8_t* idle = nullptr;

  bool Take() noexcept {
    first = first != nullptr ? first : TakeRow();
    second = second != nullptr ? second : TakeRow();
    idle = idle != nullptr ? idle : TakeRow();
    return first != nullptr && second != nullptr && idle != nullptr;
  }
};

// How long making a row took, over every row of a frame.
struct RowCost {
  std::uint32_t mostUs = 0;
  std::uint32_t averageTenthsUs = 0;
};

class FirstLight {
 public:
  bool Run() noexcept {
    gpio_config_t boot = {};
    boot.pin_bit_mask = 1ULL << static_cast<unsigned>(kPinBoot);
    boot.mode = GPIO_MODE_INPUT;
    boot.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&boot);
    if (!IsT5() || !buffers_.Take() || !pictures_.Draw()) {
      esp_rom_printf("first light: not a T5, or no memory for the rows or the pictures\n");
      return false;
    }
    esp_rom_printf(
        "first light: VCOM -%u mV, rows driven %u us a frame, each byte's first pixel in its highest bits. Each "
        "step waits for the user key; BOOT stops.\n",
        static_cast<unsigned>(power_.Vcom()), static_cast<unsigned>(kTiming.rowUs));
    SayTimings();

    if (!Step(1, "the voltages alone: up for two seconds, and down, the panel's drivers not enabled")) {
      return true;
    }
    if (!Up()) {
      return false;
    }
    vTaskDelay(pdMS_TO_TICKS(2000));
    Down();

    if (!Step(2,
              "VCOM measured by the power chip: the rails up with VCOM let float, the panel scanned for 25 "
              "seconds with frames that drive no pixel, and measured at 0.1 s and every second")) {
      return true;
    }
    if (!ChooseVcom()) {
      return false;
    }

    if (!Step(3, "the panel cleared: every pixel to black, then to white, ten frames each")) {
      return true;
    }
    if (!Refresh([this] { return Clear(); }, InterruptCore::kOther)) {
      return false;
    }

    if (!Step(4,
              "the test picture, from a cleared panel, four frames, the bus's interrupt on the core that times the "
              "rows, as before")) {
      return true;
    }
    if (!Picture(InterruptCore::kThis)) {
      return false;
    }
    if (!Step(5, "the same, the bus's interrupt on the other core")) {
      return true;
    }
    if (!Picture(InterruptCore::kOther)) {
      return false;
    }
    if (!Step(6,
              "the square moved a square's width to the right: the changed pixels four frames, then those turning "
              "white four more")) {
      return true;
    }
    if (!Refresh([this] { return Change(pictures_.still, pictures_.moved); }, InterruptCore::kOther)) {
      return false;
    }
    if (!Step(7, "the square moved back, the same way")) {
      return true;
    }
    if (!Refresh([this] { return Change(pictures_.moved, pictures_.still); }, InterruptCore::kOther)) {
      return false;
    }

    if (!Step(8, "the panel cleared to white, and the end")) {
      return true;
    }
    (void)Refresh([this] { return Clear(); }, InterruptCore::kOther);
    return true;
  }

 private:
  using InterruptCore = T5PanelBus::InterruptCore;

  bool Clear() noexcept {
    return Frames(FlatRows(Drive::kBlack), kClearFrames) && Frames(FlatRows(Drive::kWhite), kClearFrames);
  }

  // The test picture from a cleared panel, the bus's interrupt on `core`.
  // False if it could not be sent, which Refresh() has said.
  bool Picture(InterruptCore core) noexcept {
    return Refresh(
        [this] {
          return Clear() && Frames(PictureRows(kDriveToPicture, pictures_.still, pictures_.still), kPictureFrames);
        },
        core);
  }

  // A fast refresh from one picture to the other: the changed pixels, then
  // those turning white on their own.
  bool Change(const std::uint8_t* from, const std::uint8_t* to) noexcept {
    return Frames(PictureRows(kDriveChanges, from, to), kChangeFrames) &&
           Frames(PictureRows(kDriveToWhiteOnly, from, to), kWhiteFrames);
  }

  // Says what the step is and waits: true for the key, false for BOOT.
  bool Step(int number, const char* what) noexcept {
    esp_rom_printf("first light: step %d, %s. The key goes on; BOOT stops.\n", number, what);
    if (WaitForPress() == Press::kBoot) {
      esp_rom_printf("first light: stopped by BOOT\n");
      return false;
    }
    return true;
  }

  // What a row's parts cost, with nothing powered: a read of the clock, a
  // delay counted in the processor's cycles set against the clock, and a
  // row of codes made from the pictures in PSRAM, from one picture and from
  // two, as the steps make them.
  void SayTimings() noexcept {
    constexpr int kReads = 1000;
    std::uint64_t began = Now();
    for (int read = 0; read < kReads; ++read) {
      (void)esp_timer_get_time();
    }
    const std::uint64_t readsUs = Now() - began;
    began = Now();
    esp_rom_delay_us(kTiming.rowUs);
    const std::uint64_t delayUs = Now() - began;
    const RowCost one = TimeRows(PictureRows(kDriveToPicture, pictures_.still, pictures_.still));
    const RowCost two = TimeRows(PictureRows(kDriveChanges, pictures_.still, pictures_.moved));
    esp_rom_printf(
        "first light: with nothing powered, the clock read in %u ns; a delay of %u us took %u us; a row made "
        "from one picture in %u us at most (%u.%u on average), from two in %u (%u.%u)\n",
        static_cast<unsigned>(readsUs * 1000 / kReads), static_cast<unsigned>(kTiming.rowUs),
        static_cast<unsigned>(delayUs), static_cast<unsigned>(one.mostUs),
        static_cast<unsigned>(one.averageTenthsUs / 10), static_cast<unsigned>(one.averageTenthsUs % 10),
        static_cast<unsigned>(two.mostUs), static_cast<unsigned>(two.averageTenthsUs / 10),
        static_cast<unsigned>(two.averageTenthsUs % 10));
  }

  template <typename Rows>
  RowCost TimeRows(Rows rows) noexcept {
    RowCost cost;
    std::uint64_t totalUs = 0;
    const std::span<std::uint8_t> codes(buffers_.first, kSentBytes);
    for (std::uint16_t row = 0; row < kRows; ++row) {
      const std::uint64_t began = Now();
      rows.Row(row, codes);
      const auto tookUs = static_cast<std::uint32_t>(Now() - began);
      cost.mostUs = std::max(cost.mostUs, tookUs);
      totalUs += tookUs;
    }
    cost.averageTenthsUs = static_cast<std::uint32_t>(totalUs * 10 / kRows);
    return cost;
  }

  // Step 2: VCOM let float while frames that drive nothing go on, measured
  // by the power chip again and again, each reading said; offered for the
  // steps after if the last readings agree and are of a size a panel's
  // VCOM is. False only if the voltages could not be brought up.
  bool ChooseVcom() noexcept {
    PanelPowerReport report;
    const bool up = power_.UpToMeasureVcom(report);
    if (!SayUp(up, report)) {
      return false;
    }
    bool sent = bus_.Start(kClockHz, InterruptCore::kOther) && power_.SetOutputEnable(true) && power_.SetMode(true);
    std::array<std::uint16_t, kVcomReadings> readings{};
    std::size_t got = 0;
    bool measuring = false;
    const std::uint64_t began = Now();
    while (sent && Now() - began < kFloatUs) {
      sent = Frames(FlatRows(Drive::kNone), 1);
      const std::uint64_t floated = Now() - began;
      const std::uint64_t nextUs = got == 0 ? kFirstReadingUs : got * kReadingEveryUs;
      if (sent && !measuring && got < kVcomReadings && floated >= nextUs) {
        sent = power_.StartVcomMeasurement();
        measuring = true;
      } else if (sent && measuring) {
        bool done = false;
        std::uint16_t mv = 0;
        sent = power_.VcomMeasured(done, mv);
        if (done) {
          esp_rom_printf("first light: VCOM after %u ms floating: -%u mV\n", static_cast<unsigned>(floated / 1000),
                         static_cast<unsigned>(mv));
          readings[got] = mv;
          ++got;
          measuring = false;
        }
      }
    }
    (void)power_.SetMode(false);
    (void)power_.SetOutputEnable(false);
    bus_.Stop();
    Down();
    if (!sent || got < kSettledReadings) {
      esp_rom_printf("first light: VCOM %s, %u readings; the steps after keep -%u mV, with nothing to choose\n",
                     sent ? "not measured enough" : "measurement FAILED", static_cast<unsigned>(got),
                     static_cast<unsigned>(power_.Vcom()));
      return true;
    }
    std::array<std::uint16_t, kSettledReadings> last{};
    std::copy(readings.begin() + static_cast<std::ptrdiff_t>(got - kSettledReadings),
              readings.begin() + static_cast<std::ptrdiff_t>(got), last.begin());
    std::sort(last.begin(), last.end());
    const std::uint16_t middle = last[kSettledReadings / 2];
    if (last.back() - last.front() > kVcomSettledMv || middle < kVcomLeastMv || middle > kVcomMostMv) {
      esp_rom_printf(
          "first light: VCOM did not settle, or not at a panel's VCOM; the steps after keep -%u mV, with nothing to "
          "choose\n",
          static_cast<unsigned>(power_.Vcom()));
      return true;
    }
    esp_rom_printf("first light: VCOM settled at -%u mV. The key takes it for the steps after; BOOT keeps -%u mV.\n",
                   static_cast<unsigned>(middle), static_cast<unsigned>(power_.Vcom()));
    if (WaitForPress() == Press::kKey) {
      power_.SetVcom(middle);
    }
    esp_rom_printf("first light: VCOM -%u mV from here on\n", static_cast<unsigned>(power_.Vcom()));
    return true;
  }

  bool SayUp(bool up, const PanelPowerReport& report) noexcept {
    esp_rom_printf(
        "first light: voltages %s: chip 0x%02X, VCOM -%u mV read back, %d C%s, rails good 0x%02X after "
        "%u us%s%s\n",
        up ? "up" : "NOT up", report.revision, static_cast<unsigned>(report.vcomMv), report.temperatureC,
        report.temperatureRead ? "" : " (not read)", report.powerGood, static_cast<unsigned>(report.railsUpUs),
        report.failed != nullptr ? "; failed at " : "", report.failed != nullptr ? report.failed : "");
    if (!up) {
      esp_rom_printf("first light: faults INT1 0x%02X, INT2 0x%02X; stopped\n", report.faults1, report.faults2);
    }
    return up;
  }

  bool Up() noexcept {
    PanelPowerReport report;
    const bool up = power_.Up(report);
    return SayUp(up, report);
  }

  void Down() noexcept {
    PanelPowerReport report;
    const bool down = power_.Down(report);
    esp_rom_printf("first light: voltages %s after %u us (rails 0x%02X); the chip asleep\n",
                   down ? "down" : "NOT seen down", static_cast<unsigned>(report.railsDownUs), report.powerGood);
  }

  // The voltages up, the lines driven, then the panel's drivers enabled and
  // MODE high around `frames`; and all of it taken down after in the
  // opposite order, whatever `frames` came to.
  template <typename Frames>
  bool Refresh(Frames frames, InterruptCore core) noexcept {
    if (!Up()) {
      return false;
    }
    bool sent = bus_.Start(kClockHz, core) && power_.SetOutputEnable(true) && power_.SetMode(true);
    bus_.Measure(kTiming.rowUs, kDriveSlackUs);
    framesSent_ = 0;
    lateRows_ = 0;
    clockedUs_ = 0;
    sent = sent && frames();
    (void)power_.SetMode(false);
    (void)power_.SetOutputEnable(false);
    bus_.Stop();
    Down();
    SayFrames(sent, core);
    return sent;
  }

  // What the frames came to: their own time, without the pause after each
  // (a tick, up to 10 ms, for the idle task); and what the lines' timing
  // was, measured on the bus.
  void SayFrames(bool sent, InterruptCore core) noexcept {
    const std::uint64_t perFrameUs = framesSent_ == 0 ? 0 : clockedUs_ / framesSent_;
    const std::uint64_t perRowTenthsUs = perFrameUs * 10 / kRows;
    esp_rom_printf(
        "first light: %s %u frames, %u us a frame (%u.%u us for each of its %u rows); %u rows driven too long "
        "while the next was made or begun\n",
        sent ? "sent" : "FAILED after", static_cast<unsigned>(framesSent_), static_cast<unsigned>(perFrameUs),
        static_cast<unsigned>(perRowTenthsUs / 10), static_cast<unsigned>(perRowTenthsUs % 10),
        static_cast<unsigned>(kRows), static_cast<unsigned>(lateRows_));
    const T5PanelBus::Times& times = bus_.Measured();
    esp_rom_printf(
        "first light: the bus's interrupt on %s core; the gate clock high %u times, %u us at most, %u times over "
        "%u us, %u of them with the interrupt in the last 10 us of a row's time or after it (%u such in all)\n",
        core == InterruptCore::kThis ? "the same" : "the other", static_cast<unsigned>(times.gateHighs),
        static_cast<unsigned>(times.longestHighUs), static_cast<unsigned>(times.highsOverLimit),
        static_cast<unsigned>(kTiming.rowUs + kDriveSlackUs), static_cast<unsigned>(times.highsOverWithInterrupt),
        static_cast<unsigned>(times.interruptsNearFall));
    const std::uint64_t shiftTenthsUs = times.shifts == 0 ? 0 : times.shiftsUs * 10 / times.shifts;
    esp_rom_printf(
        "first light: a row begun in %u us at most, and in after %u.%u us on average, %u at most; %u late to "
        "shift\n",
        static_cast<unsigned>(times.longestShiftCallUs), static_cast<unsigned>(shiftTenthsUs / 10),
        static_cast<unsigned>(shiftTenthsUs % 10), static_cast<unsigned>(times.longestShiftUs),
        static_cast<unsigned>(bus_.LateShifts()));
  }

  // Sends `count` frames of `rows`, timing each frame's clocking alone.
  template <typename Rows>
  bool Frames(Rows rows, int count) noexcept {
    for (int frame = 0; frame < count; ++frame) {
      const std::uint64_t began = Now();
      lateRows_ += ClockFrame(bus_, rows, kRows, std::span<std::uint8_t>(buffers_.first, kSentBytes),
                              std::span<std::uint8_t>(buffers_.second, kSentBytes),
                              std::span<const std::uint8_t>(buffers_.idle, kSentBytes), kTiming);
      clockedUs_ += Now() - began;
      ++framesSent_;
      // The idle task has its turn, so that the watchdog is content.
      vTaskDelay(1);
    }
    return true;
  }

  T5PanelPower power_{BN_T5_VCOM_MV};
  T5PanelBus bus_;
  RowBuffers buffers_;
  Pictures pictures_;
  std::uint32_t framesSent_ = 0;
  std::uint32_t lateRows_ = 0;
  std::uint64_t clockedUs_ = 0;
};

}  // namespace

void RunT5FirstLight() noexcept {
  static FirstLight light;
  const bool done = light.Run();
  esp_rom_printf("first light: %s; the application starts\n", done ? "done" : "FAILED");
}

}  // namespace bn::hw
