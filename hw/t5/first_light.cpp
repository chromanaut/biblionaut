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
#include <utility>

#include "hw/drive_codes.h"
#include "hw/frame_clock.h"
#include "s3panel/drive_panel.h"
#include "t5/board.h"
#include "t5/panel_bus.h"
#include "t5/panel_power.h"

namespace bn::hw {

namespace {

constexpr std::uint16_t kColumns = 960;
constexpr std::uint16_t kRows = kEd047tc1.rows;
constexpr std::size_t kRowBytes = kEd047tc1.RowBytes();
constexpr std::size_t kSentBytes = kEd047tc1.SentBytes();
constexpr std::size_t kPictureRowBytes = kColumns / 8;
constexpr std::uint32_t kClockHz = kEd047tc1.clockHz;
constexpr FrameTiming kTiming = kEd047tc1.timing;
constexpr int kClearFrames = 10;
// The bus counts a row as driven too long once it exceeds the row's time by
// more than this.
constexpr std::uint32_t kDriveSlackUs = 2;

// The measurement of VCOM (docs/t5.md, Measuring VCOM). The floating line has a
// capacitor of 4.7 uF, so it settles slowly: on the T5, with a time constant of
// about 3.7 s. kFloatUs is nearly seven of these.
//
// First light accepts the result only if the last kSettledReadings readings are
// within kVcomSettledMv of each other, and in the range of a panel's VCOM,
// kVcomLeastMv to kVcomMostMv.
constexpr std::uint64_t kFloatUs = 25'000'000;
constexpr std::uint64_t kFirstReadingUs = 100'000;
constexpr std::uint64_t kReadingEveryUs = 1'000'000;
constexpr std::size_t kVcomReadings = 26;
constexpr std::size_t kSettledReadings = 3;
constexpr std::uint16_t kVcomSettledMv = 10;
constexpr std::uint16_t kVcomLeastMv = 500;
constexpr std::uint16_t kVcomMostMv = 3000;

// The frames of a fast refresh. The first kChangeFrames frames drive every
// changed pixel toward its new value. The other frames drive only the pixels
// that turn white, because those need more frames.
constexpr int kChangeFrames = 4;
constexpr int kWhiteFrames = 4;
constexpr DriveTable kDriveToWhiteOnly{Drive::kNone, Drive::kWhite, Drive::kNone, Drive::kNone};

// On the T5, three frames nearly reached solid black, and five reached it.
constexpr int kPictureFrames = 4;

constexpr gpio_num_t kPinBoot = GPIO_NUM_0;
constexpr std::uint8_t kKeyBit = 0x04;

std::uint64_t Now() noexcept { return static_cast<std::uint64_t>(esp_timer_get_time()); }

// The button that someone pressed.
enum class Press : std::uint8_t { kKey, kBoot };

bool KeyDown() noexcept {
  std::uint8_t port = 0xFF;
  return ReadT5Keys(port) && (port & kKeyBit) == 0;
}

bool BootDown() noexcept { return gpio_get_level(kPinBoot) == 0; }

// Waits until someone presses and releases the user key or BOOT.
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

// The distances, in pixels, from the panel's edges to the test picture's marker
// lines. Each line runs all the way around, so the number of lines that are
// visible on a side shows how much of that side the bezel hides.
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

// Returns whether the test picture is black at a pixel. `moved` shifts the
// picture's square to the right, so that a fast refresh can move it.
bool Black(std::uint16_t row, std::uint16_t column, bool moved) noexcept {
  if (OnMarker(row, column)) {
    return true;
  }
  // A square near the panel's first row and column.
  const std::uint16_t left = moved ? 160 : 40;
  if (row >= 40 && row < 140 && column >= left && column < left + 100) {
    return true;
  }
  // An F, which looks different if the panel mirrors it in either direction.
  if (row >= 180 && row < 420 && column >= 300 && column < 320) {
    return true;
  }
  if (row >= 180 && row < 200 && column >= 300 && column < 440) {
    return true;
  }
  if (row >= 290 && row < 310 && column >= 300 && column < 400) {
    return true;
  }
  // Diagonal lines, one, two, and three pixels wide. They are dotted if the
  // four pixels of each byte are in the wrong order.
  if (row >= 100 && row < 300) {
    const int along = static_cast<int>(column) - static_cast<int>(row);
    if (along == 500 || (along >= 540 && along < 542) || (along >= 580 && along < 583)) {
      return true;
    }
  }
  return false;
}

void PictureRow(std::uint16_t row, bool moved, std::span<std::uint8_t> out) noexcept {
  std::ranges::fill(out, std::uint8_t{0xFF});
  for (std::uint16_t column = 0; column < kColumns; ++column) {
    if (Black(row, column, moved)) {
      out[column / 8] = static_cast<std::uint8_t>(static_cast<unsigned>(out[column / 8]) & ~(0x80U >> (column % 8U)));
    }
  }
}

// The rows of a frame that drives every pixel alike.
class FlatRows final : public FrameRows {
 public:
  explicit FlatRows(Drive drive) noexcept : byte_(DriveByte(drive)) {}
  // Leaves the padding after the codes unchanged. It drives nothing.
  void Row(std::uint16_t /*row*/, std::span<std::uint8_t> codes) noexcept override {
    std::fill(codes.begin(), codes.begin() + kRowBytes, byte_);
  }

 private:
  std::uint8_t byte_;
};

// The rows of a frame in which `table` drives each pixel from its color in one
// picture to its color in another. Pictures::Draw() draws both pictures in
// advance, because Row() has only the time for which the panel drives a row.
class PictureRows final : public FrameRows {
 public:
  PictureRows(const DriveTable& table, const std::uint8_t* from, const std::uint8_t* to) noexcept
      : rows_(table, kEd047tc1.order), from_(from), to_(to) {}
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

// The test picture, and the same picture with its square moved, at one bit per
// pixel in PSRAM. A set bit is white.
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

// Allocates a row with its padding, in memory that the bus can send from, and
// fills it with codes that drive nothing. The padding keeps them.
std::uint8_t* TakeRow() noexcept {
  auto* row = static_cast<std::uint8_t*>(heap_caps_malloc(kSentBytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
  if (row != nullptr) {
    std::fill(row, row + kSentBytes, DriveByte(Drive::kNone));
  }
  return row;
}

// The three rows of codes that ClockFrame() needs. Nothing frees them.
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

// The time to make a row's codes, measured over every row of a frame.
struct RowCost {
  std::uint32_t mostUs = 0;
  std::uint32_t averageTenthsUs = 0;
};

class FirstLight {
 public:
  bool Run() noexcept {
    if (!kT5Board.Found() || !buffers_.Take() || !pictures_.Draw()) {
      esp_rom_printf("first light: this is not a T5, or there is not enough memory for the rows or the pictures\n");
      return false;
    }
    gpio_config_t boot = {};
    boot.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinBoot)};
    boot.mode = GPIO_MODE_INPUT;
    boot.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&boot);
    esp_rom_printf(
        "first light: VCOM -%u mV, each row driven for %u us in a frame, each byte's first pixel in its highest "
        "bits. Each step waits for a press of the user key; BOOT stops the sequence.\n",
        static_cast<unsigned>(power_.Vcom()), static_cast<unsigned>(kTiming.rowUs));
    SayTimings();

    if (!Step(1, "the voltages alone: up for two seconds, then down, with the panel's drivers not enabled")) {
      return true;
    }
    const bool up = SayUp(power_.Up());
    if (up) {
      vTaskDelay(pdMS_TO_TICKS(2000));
    }
    if (!DownAfter(up)) {
      return false;
    }

    if (!Step(2,
              "the power chip measures VCOM: the rails come up with VCOM floating, frames that drive no pixel scan "
              "the panel for 25 seconds, and the chip measures VCOM at 0.1 s and every second")) {
      return true;
    }
    if (!ChooseVcom()) {
      return false;
    }

    if (!Step(3, "the panel cleared: every pixel driven to black, then to white, for ten frames each")) {
      return true;
    }
    if (!Refresh([this] { return Clear(); }, InterruptCore::kOther)) {
      return false;
    }

    if (!Step(4,
              "the test picture, from a cleared panel, in four frames, with the bus's interrupt on the core that "
              "times the rows, as before")) {
      return true;
    }
    if (!Picture(InterruptCore::kThis)) {
      return false;
    }
    if (!Step(5, "the same, with the bus's interrupt on the other core")) {
      return true;
    }
    if (!Picture(InterruptCore::kOther)) {
      return false;
    }
    if (!Step(6,
              "the square moved a square's width to the right: four frames of the changed pixels, then four more of "
              "the pixels turning white")) {
      return true;
    }
    if (!Refresh([this] { return Change(pictures_.still, pictures_.moved); }, InterruptCore::kOther)) {
      return false;
    }
    if (!Step(7, "the square moved back, in the same way")) {
      return true;
    }
    if (!Refresh([this] { return Change(pictures_.moved, pictures_.still); }, InterruptCore::kOther)) {
      return false;
    }

    if (!Step(8, "the panel cleared to white, the last step")) {
      return true;
    }
    (void)Refresh([this] { return Clear(); }, InterruptCore::kOther);
    return true;
  }

 private:
  using InterruptCore = S3PanelBus::InterruptCore;

  bool Clear() noexcept {
    return Frames(FlatRows(Drive::kBlack), kClearFrames) && Frames(FlatRows(Drive::kWhite), kClearFrames);
  }

  // Clears the panel and shows the test picture, with the bus's interrupt on
  // `core`. Returns false if that fails.
  bool Picture(InterruptCore core) noexcept {
    return Refresh(
        [this] {
          return Clear() && Frames(PictureRows(kDriveToPicture, pictures_.still, pictures_.still), kPictureFrames);
        },
        core);
  }

  // Sends the frames of a fast refresh from one picture to the other.
  bool Change(const std::uint8_t* from, const std::uint8_t* to) noexcept {
    return Frames(PictureRows(kDriveChanges, from, to), kChangeFrames) &&
           Frames(PictureRows(kDriveToWhiteOnly, from, to), kWhiteFrames);
  }

  // Logs what the step does, and waits for a press. Returns true for the user
  // key, and false for BOOT.
  bool Step(int number, const char* what) noexcept {
    esp_rom_printf("first light: step %d, %s. The key continues; BOOT stops.\n", number, what);
    if (WaitForPress() == Press::kBoot) {
      esp_rom_printf("first light: stopped by BOOT\n");
      return false;
    }
    return true;
  }

  // Logs how long the parts of a row's work take, while the panel has no power.
  // The parts are a read of the clock, a delay of a row's time, and the making
  // of a row's codes from one picture and from two. ESP-IDF counts the delay in
  // processor cycles.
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
        "first light: with nothing powered, a read of the clock took %u ns; a delay of %u us took %u us; making "
        "a row from one picture took %u us at most (%u.%u on average), and from two, %u (%u.%u)\n",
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

  // The readings of the floating VCOM.
  struct Readings {
    std::array<std::uint16_t, kVcomReadings> mv{};
    std::size_t got = 0;
  };

  // Sends frames that drive nothing for kFloatUs, while VCOM floats and the
  // power chip measures it. Logs each reading. Returns false if a frame fails
  // or the chip does not answer.
  bool FloatAndRead(Readings& readings) noexcept {
    bool sent = true;
    std::size_t& got = readings.got;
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
          readings.mv[got] = mv;
          ++got;
          measuring = false;
        }
      }
    }
    return sent;
  }

  // Measures VCOM (step 2). If the result is valid, a press decides whether the
  // later steps use it. Returns false only if the voltages did not come up.
  bool ChooseVcom() noexcept {
    Readings readings;
    const PanelDrive drive = DrivePanel(
        power_, bus_, kClockHz, InterruptCore::kOther, [this] { return SayUp(power_.UpToMeasureVcom()); },
        [this, &readings] { return FloatAndRead(readings); });
    if (!DownAfter(CameUp(drive))) {
      return false;
    }
    const bool sent = drive == PanelDrive::kSent;
    const std::size_t got = readings.got;
    if (!sent || got < kSettledReadings) {
      esp_rom_printf("first light: VCOM %s, %u readings; the later steps keep -%u mV, with no choice to make\n",
                     sent ? "measured too few times" : "measurement FAILED", static_cast<unsigned>(got),
                     static_cast<unsigned>(power_.Vcom()));
      return true;
    }
    std::array<std::uint16_t, kSettledReadings> last{};
    std::copy_n(readings.mv.begin() + static_cast<std::ptrdiff_t>(got - kSettledReadings), kSettledReadings,
                last.begin());
    std::ranges::sort(last);
    const std::uint16_t middle = last[kSettledReadings / 2];
    if (last.back() - last.front() > kVcomSettledMv || middle < kVcomLeastMv || middle > kVcomMostMv) {
      esp_rom_printf(
          "first light: VCOM did not settle, or settled outside the range of a panel's VCOM; the later steps keep "
          "-%u mV, with no choice to make\n",
          static_cast<unsigned>(power_.Vcom()));
      return true;
    }
    esp_rom_printf("first light: VCOM settled at -%u mV. The key uses it for the later steps; BOOT keeps -%u mV.\n",
                   static_cast<unsigned>(middle), static_cast<unsigned>(power_.Vcom()));
    if (WaitForPress() == Press::kKey) {
      power_.SetVcom(middle);
    }
    esp_rom_printf("first light: VCOM -%u mV from here on\n", static_cast<unsigned>(power_.Vcom()));
    return true;
  }

  // Logs the results of a power-up, and returns `up`, whether it succeeded.
  bool SayUp(bool up) noexcept {
    const PanelPowerReport& report = power_.Report();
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

  // Returns whether the voltages came up. If the bus is not free, logs that,
  // because the voltages then stay down.
  static bool CameUp(PanelDrive drive) noexcept {
    if (drive == PanelDrive::kBusHeld) {
      esp_rom_printf("first light: the bus still holds a row that never went out, so no voltage came up\n");
    }
    return drive == PanelDrive::kFailed || drive == PanelDrive::kSent;
  }

  // Switches the voltages off, also after a power-up that failed, and returns
  // `cameUp`. Tries until it succeeds, because the next step waits for a press,
  // and the voltages must not stay up meanwhile.
  bool DownAfter(bool cameUp) noexcept {
    TakePanelDown(power_, bus_, [] {
      esp_rom_printf("first light: the panel's voltages may still be UP: cut the power if this line repeats\n");
    });
    if (!cameUp) {
      return false;
    }
    const PanelPowerReport& report = power_.Report();
    esp_rom_printf("first light: voltages %s after %u us (rails 0x%02X); the chip is asleep\n",
                   report.railsSeenDown ? "down" : "NOT seen down", static_cast<unsigned>(report.railsDownUs),
                   report.powerGood);
    return true;
  }

  // Brings the voltages up, calls `frames`, which sends the frames, and
  // switches the voltages off (s3panel/drive_panel.h). Logs the results.
  // Returns whether `frames` succeeded.
  template <typename Frames>
  bool Refresh(Frames frames, InterruptCore core) noexcept {
    bus_.Measure(kTiming.rowUs, kDriveSlackUs);
    framesSent_ = 0;
    lateRows_ = 0;
    clockedUs_ = 0;
    const PanelDrive drive = DrivePanel(power_, bus_, kClockHz, core, [this] { return SayUp(power_.Up()); }, frames);
    if (!DownAfter(CameUp(drive))) {
      return false;
    }
    const bool sent = drive == PanelDrive::kSent;
    SayFrames(sent, core);
    return sent;
  }

  // Logs how long the frames took, without the pause after each, and the timing
  // that the bus measured.
  void SayFrames(bool sent, InterruptCore core) noexcept {
    const std::uint64_t perFrameUs = framesSent_ == 0 ? 0 : clockedUs_ / framesSent_;
    const std::uint64_t perRowTenthsUs = perFrameUs * 10 / kRows;
    esp_rom_printf(
        "first light: %s %u frames, %u us per frame (%u.%u us for each of its %u rows); %u rows driven too long "
        "while the firmware made the next row or began to send it\n",
        sent ? "sent" : "FAILED after", static_cast<unsigned>(framesSent_), static_cast<unsigned>(perFrameUs),
        static_cast<unsigned>(perRowTenthsUs / 10), static_cast<unsigned>(perRowTenthsUs % 10),
        static_cast<unsigned>(kRows), static_cast<unsigned>(lateRows_));
    const S3PanelBus::Times& times = bus_.Measured();
    esp_rom_printf(
        "first light: the bus's interrupt on %s core; the gate clock went high %u times, for %u us at most, and %u "
        "times for longer than %u us, %u of them with the interrupt in the last 10 us of a row's time or after it "
        "(%u such interrupts in all)\n",
        core == InterruptCore::kThis ? "the same" : "the other", static_cast<unsigned>(times.gateHighs),
        static_cast<unsigned>(times.longestHighUs), static_cast<unsigned>(times.highsOverLimit),
        static_cast<unsigned>(kTiming.rowUs + kDriveSlackUs), static_cast<unsigned>(times.highsOverWithInterrupt),
        static_cast<unsigned>(times.interruptsNearFall));
    const std::uint64_t shiftTenthsUs = times.shifts == 0 ? 0 : times.shiftsUs * 10 / times.shifts;
    esp_rom_printf(
        "first light: starting to send a row took %u us at most; shifting a row in took %u.%u us on average, "
        "%u at most; %u rows were late to shift in\n",
        static_cast<unsigned>(times.longestShiftCallUs), static_cast<unsigned>(shiftTenthsUs / 10),
        static_cast<unsigned>(shiftTenthsUs % 10), static_cast<unsigned>(times.longestShiftUs),
        static_cast<unsigned>(bus_.LateShifts()));
  }

  // Sends `count` frames of `rows`, and adds their time to clockedUs_. Returns
  // false as soon as the bus fails.
  template <typename Rows>
  bool Frames(Rows rows, int count) noexcept {
    for (int frame = 0; frame < count; ++frame) {
      const std::uint64_t began = Now();
      lateRows_ += ClockFrame(bus_, rows, kRows, std::span<std::uint8_t>(buffers_.first, kSentBytes),
                              std::span<std::uint8_t>(buffers_.second, kSentBytes),
                              std::span<const std::uint8_t>(buffers_.idle, kSentBytes), kTiming);
      clockedUs_ += Now() - began;
      if (bus_.Failed()) {
        return false;
      }
      ++framesSent_;
      // The watchdog watches the idle task, so let that task run.
      vTaskDelay(1);
    }
    return true;
  }

  T5PanelPower power_{kT5VcomMv};
  S3PanelBus bus_{kT5PanelPins, kEd047tc1};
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
