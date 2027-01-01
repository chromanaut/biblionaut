#include "parts/ssd1677.h"

#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <esp_err.h>
#include <esp_memory_utils.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <ostream>
#include <span>
#include <vector>

#include "core/clock.h"
#include "core/display.h"
#include "esp32/loop.h"
#include "hw/plane_controller.h"
#include "hw/plane_panel.h"

// Tests the SSD1677's driver, as the X4 and the Metalio E-Ink 4 use it, with a
// simulated controller on its pins and its SPI bus. The headers in
// tests/support/esp_idf/ declare the functions of ESP-IDF that the driver
// calls, and this file defines them.

namespace bn::hw {
namespace {

constexpr gpio_num_t kSelect = GPIO_NUM_1;
constexpr gpio_num_t kDataNotCommand = GPIO_NUM_2;
constexpr gpio_num_t kReset = GPIO_NUM_3;
constexpr gpio_num_t kBusy = GPIO_NUM_4;

constexpr core::DisplaySize kSize{.width = 64, .height = 40};

// A model of the controller, and the clock that it shares with the driver. The
// time advances only while the driver or a test waits. The model has no image
// planes, which SimDisplay simulates.
class Controller {
 public:
  std::int64_t now = 0;

  // Whether the controller ignores every command, as it does while it sleeps or
  // has no power. A reset ends this if `wakesOnReset` is set.
  bool deaf = false;
  bool wakesOnReset = true;
  // The time from a command until BUSY rises, and the time that a refresh
  // takes.
  std::int64_t riseUs = 3;
  std::int64_t refreshUs = 400'000;
  // How long another task delays the driver after the driver has sent the
  // command that starts an activation.
  std::int64_t heldAfterActivationUs = 0;
  // A command whose transfer fails, or -1.
  int lostCommand = -1;

  int refreshes = 0;  // How many refreshes the controller has begun.
  int resets = 0;
  bool voltagesOn = false;

  gpio_isr_t handler = nullptr;  // The driver's interrupt handler for the end of BUSY.
  void* handlerContext = nullptr;

  bool Busy() const { return now >= busyFrom_ && now < busyUntil_; }

  void Advance(std::int64_t us) {
    const std::int64_t to = now + us;
    if (busyUntil_ > now && busyUntil_ <= to) {
      now = busyUntil_;
      EndBusy();
    }
    now = to;
  }

  void SetPin(gpio_num_t pin, bool high) {
    if (pin == kDataNotCommand) {
      data_ = high;
    } else if (pin == kReset && !high) {
      ++resets;
      voltagesOn = false;
      deaf = deaf && !wakesOnReset;
      if (Busy()) {
        EndBusy();
      }
    }
  }

  bool Loses(std::span<const std::uint8_t> bytes) const { return !data_ && int{bytes.front()} == lostCommand; }

  void Receive(std::span<const std::uint8_t> bytes) {
    if (data_) {
      // The parameter of "update control 2" selects the steps of an activation.
      if (command_ == 0x22 && !bytes.empty()) {
        steps_ = bytes.front();
      }
      return;
    }
    command_ = bytes.front();
    if (deaf) {
      return;
    }
    switch (command_) {
      case 0x12:  // A soft reset.
        BeginBusy(1'000);
        break;
      case 0x46:  // Filling a plane.
      case 0x47:
        BeginBusy(6'000);
        break;
      case 0x20:
        Activate();
        break;
      default:
        break;
    }
  }

 private:
  void Activate() {
    constexpr unsigned kVoltagesOn = 0x40;
    constexpr unsigned kRefresh = 0x04;
    constexpr unsigned kVoltagesOff = 0x02;
    std::int64_t takes = 0;
    if ((steps_ & kVoltagesOn) != 0) {
      voltagesOn = true;
      takes += 80'000;
    }
    if ((steps_ & kRefresh) != 0) {
      ++refreshes;
      takes += refreshUs;
    }
    if ((steps_ & kVoltagesOff) != 0) {
      voltagesOn = false;
      takes += 139'000;
    }
    BeginBusy(takes);
    Advance(heldAfterActivationUs);
  }

  void BeginBusy(std::int64_t us) {
    busyFrom_ = now + riseUs;
    busyUntil_ = busyFrom_ + us;
  }

  void EndBusy() {
    busyUntil_ = 0;
    if (handler != nullptr) {
      handler(handlerContext);
    }
  }

  bool data_ = false;
  std::uint8_t command_ = 0;
  unsigned steps_ = 0;
  std::int64_t busyFrom_ = 0;
  std::int64_t busyUntil_ = 0;
};

// The running test's controller, which the functions of ESP-IDF below use.
Controller* wired = nullptr;

// The controller's time, for the code above the driver.
class ControllerClock final : public core::Clock {
 public:
  std::uint64_t NowUs() noexcept override { return static_cast<std::uint64_t>(wired->now); }
};

// An image in one strip, in which every pixel has the same level.
class PlainPicture final : public core::PanelPicture {
 public:
  PlainPicture(std::uint32_t levels, std::uint8_t pixels)
      : levels_(levels), pixels_(core::PixelRowBytes(kSize.width, levels) * kSize.height, pixels) {}

  std::uint32_t Levels() const noexcept override { return levels_; }
  std::size_t StripCount() const noexcept override { return 1; }
  core::PanelRect StripRect(std::size_t index) const noexcept override {
    static_cast<void>(index);
    return {.firstRow = 0, .rows = kSize.height, .firstColumn = 0, .columns = kSize.width};
  }
  std::span<const std::uint8_t> Strip(std::size_t index) noexcept override {
    static_cast<void>(index);
    return pixels_;
  }
  void OnThePanel() noexcept override { ++shown; }

  int shown = 0;

 private:
  std::uint32_t levels_;
  std::vector<std::uint8_t> pixels_;
};

bool AlwaysReady() noexcept { return true; }

constexpr std::array<std::uint8_t, 105> kTable{};
constexpr Ssd1677Waveform kWaveform = {
    .table = kTable, .gateVoltage = 0x17, .sourceVoltages = {0x41, 0xA8, 0x32}, .vcom = 0x30, .border = 0x01};

constexpr Ssd1677Panel PanelWith(const Ssd1677Waveform* full, const Ssd1677Waveform* fast) {
  Ssd1677Panel panel;
  panel.wiring = {.host = SPI2_HOST,
                  .select = kSelect,
                  .dataNotCommand = kDataNotCommand,
                  .reset = kReset,
                  .busy = kBusy,
                  .clockHz = 20'000'000,
                  .mostTransferBytes = 1000};
  panel.ready = &AlwaysReady;
  panel.size = kSize;
  panel.full = full;
  panel.fast = fast;
  panel.gray = kWaveform;
  return panel;
}

// The X4's maker stored the panel's waveforms in the controller. The driver
// sends every waveform to the Metalio E-Ink 4's controller.
constexpr Ssd1677Panel kStoredWaveforms = PanelWith(nullptr, nullptr);
constexpr Ssd1677Panel kSentWaveforms = PanelWith(&kWaveform, &kWaveform);

// How long the driver may take to report that a refresh did not begin.
constexpr std::int64_t kSoonUs = 50'000;

// The source of the waveforms for a panel's full, half, and fast refreshes.
enum class Waveforms : std::uint8_t { kStored, kSent };

void PrintTo(Waveforms waveforms, std::ostream* out) {
  *out << (waveforms == Waveforms::kStored ? "StoredWaveforms" : "SentWaveforms");
}

class Ssd1677Test : public ::testing::TestWithParam<Waveforms> {
 protected:
  void SetUp() override { wired = &controller; }
  void TearDown() override { wired = nullptr; }

 public:
  // Runs the panel until it is idle and holds no image, or until it has failed.
  void RunOut() {
    for (int round = 0; round < 10'000 && !panel.Failed() && (panel.Busy() || panel.Holding()); ++round) {
      panel.Tick(clock.NowUs());
      controller.Advance(10'000);
    }
  }

  Controller controller;
  ControllerClock clock;
  Ssd1677 driver{GetParam() == Waveforms::kStored ? kStoredWaveforms : kSentWaveforms};
  PlanePanel panel{driver, clock};
};

TEST_P(Ssd1677Test, WakesAControllerThatIsAsleepWhenItStarts) {
  controller.deaf = true;
  EXPECT_TRUE(driver.Start());
  EXPECT_EQ(controller.resets, 1);
  EXPECT_TRUE(driver.StartRefresh(core::RefreshMode::kFull, AfterRefresh::kPowerOff));
  EXPECT_EQ(controller.refreshes, 1);
}

TEST_P(Ssd1677Test, RejectsARefreshThatTheControllerNeverBegins) {
  controller.wakesOnReset = false;
  for (const core::RefreshMode mode : {core::RefreshMode::kFull, core::RefreshMode::kHalf, core::RefreshMode::kFast}) {
    for (const AfterRefresh after : {AfterRefresh::kPowerOff, AfterRefresh::kStayPowered}) {
      controller.deaf = false;
      ASSERT_TRUE(driver.Start());
      controller.deaf = true;
      const std::int64_t from = controller.now;
      EXPECT_FALSE(driver.StartRefresh(mode, after));
      EXPECT_FALSE(driver.StartGrayRefresh(after));
      EXPECT_FALSE(driver.Busy());
      EXPECT_LT(controller.now - from, 2 * kSoonUs);
    }
  }
}

TEST_P(Ssd1677Test, FailsThePanelWhenTheControllerNeverBeginsARefreshAndShowsAPictureAfterTheNextStart) {
  PlainPicture picture(2, 0x00);
  ASSERT_TRUE(panel.Start());
  controller.deaf = true;
  const int resets = controller.resets;
  const std::int64_t from = controller.now;
  ASSERT_TRUE(panel.Show(picture, core::RefreshMode::kFull, 0));
  RunOut();
  EXPECT_TRUE(panel.Failed());
  EXPECT_EQ(picture.shown, 0);
  EXPECT_LT(controller.now - from, kSoonUs);
  EXPECT_EQ(controller.resets, resets + 1);

  ASSERT_TRUE(panel.Start());
  ASSERT_TRUE(panel.Show(picture, core::RefreshMode::kFull, 0));
  RunOut();
  EXPECT_FALSE(panel.Failed());
  EXPECT_EQ(picture.shown, 1);
  EXPECT_EQ(controller.refreshes, 1);
}

TEST_P(Ssd1677Test, FailsThePanelWhenTheControllerNeverBeginsTheGrayPass) {
  PlainPicture grays(4, 0x55);
  ASSERT_TRUE(panel.Start());
  ASSERT_TRUE(panel.Show(grays, core::RefreshMode::kFull, 0));
  for (int round = 0; round < 1'000 && grays.shown == 0; ++round) {
    panel.Tick(clock.NowUs());
    controller.Advance(10'000);
  }
  ASSERT_EQ(grays.shown, 1);
  controller.deaf = true;
  const std::int64_t from = controller.now;
  RunOut();
  EXPECT_TRUE(panel.Failed());
  EXPECT_FALSE(panel.LastShow().grays);
  EXPECT_FALSE(controller.voltagesOn);
  EXPECT_LT(controller.now - from, kSoonUs);
}

TEST_P(Ssd1677Test, FailsThePanelWhenTheControllerNeverBeginsToSwitchTheVoltagesOff) {
  PlainPicture picture(2, 0x00);
  ASSERT_TRUE(panel.Start());
  ASSERT_TRUE(panel.Show(picture, core::RefreshMode::kFull, 1'000'000));
  for (int round = 0; round < 1'000 && panel.Busy(); ++round) {
    panel.Tick(clock.NowUs());
    controller.Advance(10'000);
  }
  ASSERT_EQ(picture.shown, 1);
  ASSERT_TRUE(controller.voltagesOn);
  controller.deaf = true;
  panel.Hurry();
  const std::int64_t from = controller.now;
  RunOut();
  EXPECT_TRUE(panel.Failed());
  EXPECT_FALSE(controller.voltagesOn);
  EXPECT_LT(controller.now - from, kSoonUs);
}

TEST_P(Ssd1677Test, WaitsForARefreshThatBeginsLateAndTakesAlmostAsLongAsAControllerMay) {
  controller.riseUs = 10'000;
  controller.refreshUs = std::int64_t{kLongestBusyUs} - 1'000'000;
  PlainPicture picture(2, 0x00);
  ASSERT_TRUE(panel.Start());
  for (const core::RefreshMode mode : {core::RefreshMode::kFull, core::RefreshMode::kHalf, core::RefreshMode::kFast}) {
    const int shown = picture.shown;
    ASSERT_TRUE(panel.Show(picture, mode, 0));
    const std::int64_t from = controller.now;
    RunOut();
    EXPECT_FALSE(panel.Failed());
    EXPECT_EQ(picture.shown, shown + 1);
    EXPECT_GT(controller.now - from, controller.refreshUs);
  }
}

TEST_P(Ssd1677Test, AcceptsARefreshThatEndedBeforeTheDriverCouldLook) {
  controller.heldAfterActivationUs = 2'000'000;
  PlainPicture picture(2, 0x00);
  ASSERT_TRUE(panel.Start());
  ASSERT_TRUE(panel.Show(picture, core::RefreshMode::kFast, 0));
  RunOut();
  EXPECT_FALSE(panel.Failed());
  EXPECT_EQ(picture.shown, 1);
}

// The board's function before each refresh. Like the X4's, it waits for some
// time. It records how many refreshes the controller had begun by then.
constexpr std::int64_t kBoardWaitsUs = 150'000;
int boardAsked = 0;
int refreshesWhenAsked = 0;
void HoldRefreshUp() noexcept {
  ++boardAsked;
  refreshesWhenAsked = wired->refreshes;
  EXPECT_FALSE(wired->Busy());
  wired->Advance(kBoardWaitsUs);
}

TEST_P(Ssd1677Test, AsksTheBoardBeforeEachRefreshBegins) {
  Ssd1677Panel described = GetParam() == Waveforms::kStored ? kStoredWaveforms : kSentWaveforms;
  described.beforeRefresh = &HoldRefreshUp;
  Ssd1677 asking(described);
  boardAsked = 0;
  EXPECT_FALSE(asking.StartRefresh(core::RefreshMode::kFull, AfterRefresh::kPowerOff));
  EXPECT_EQ(boardAsked, 0) << "the panel is not started, so no refresh begins";
  ASSERT_TRUE(asking.Start());
  EXPECT_EQ(boardAsked, 0);
  int refreshes = 0;
  const auto began = [&](bool started) {
    EXPECT_TRUE(started);
    EXPECT_EQ(refreshesWhenAsked, refreshes);
    ++refreshes;
    EXPECT_EQ(boardAsked, refreshes);
    EXPECT_EQ(controller.refreshes, refreshes);
    while (asking.Busy()) {
      controller.Advance(10'000);
    }
  };
  for (const core::RefreshMode mode : {core::RefreshMode::kFull, core::RefreshMode::kHalf, core::RefreshMode::kFast}) {
    began(asking.StartRefresh(mode, AfterRefresh::kStayPowered));
  }
  began(asking.StartGrayRefresh(AfterRefresh::kPowerOff));
}

TEST_P(Ssd1677Test, FailsThePanelAndResetsTheControllerWhenTheSleepCommandCannotBeSent) {
  constexpr int kDeepSleep = 0x10;
  ASSERT_TRUE(panel.Start());
  controller.lostCommand = kDeepSleep;
  const int resets = controller.resets;
  EXPECT_FALSE(panel.Sleep());
  EXPECT_TRUE(panel.Failed());
  EXPECT_EQ(controller.resets, resets + 1);

  controller.lostCommand = -1;
  ASSERT_TRUE(panel.Start());
  EXPECT_TRUE(panel.Sleep());
  EXPECT_FALSE(panel.Failed());
}

INSTANTIATE_TEST_SUITE_P(Panels, Ssd1677Test, ::testing::Values(Waveforms::kStored, Waveforms::kSent),
                         [](const auto& waveforms) { return ::testing::PrintToString(waveforms.param); });

}  // namespace

// The hardware layer's functions that the driver calls (esp32/loop.h).
void KeepPinThroughSleep(gpio_num_t pin) noexcept { static_cast<void>(pin); }
void WakeLoopFromIsr() noexcept {}

}  // namespace bn::hw

// The functions of ESP-IDF that the driver calls.
// NOLINTBEGIN(readability-identifier-naming): ESP-IDF names them.

using bn::hw::wired;

bool esp_ptr_dma_capable(const void* pointer) { return pointer != nullptr; }
void esp_rom_delay_us(std::uint32_t us) { wired->Advance(us); }
std::int64_t esp_timer_get_time() { return wired->now; }
void vTaskDelay(TickType_t ticks) { wired->Advance(std::int64_t{ticks} * portTICK_PERIOD_MS * 1'000); }

SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t* storage) {
  storage->given = false;
  return storage;
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t semaphore, TickType_t ticks) {
  const std::int64_t mostMs = std::int64_t{ticks} * portTICK_PERIOD_MS;
  for (std::int64_t waitedMs = 0; !semaphore->given && waitedMs < mostMs; ++waitedMs) {
    wired->Advance(1'000);
  }
  const bool taken = semaphore->given;
  semaphore->given = false;
  return taken ? pdTRUE : pdFALSE;
}

BaseType_t xSemaphoreGiveFromISR(SemaphoreHandle_t semaphore, BaseType_t* higherPriorityTaskWoken) {
  semaphore->given = true;
  *higherPriorityTaskWoken = pdFALSE;
  return pdTRUE;
}

esp_err_t gpio_config(const gpio_config_t* config) { return config != nullptr ? ESP_OK : ESP_ERR_INVALID_STATE; }

esp_err_t gpio_set_level(gpio_num_t pin, std::uint32_t level) {
  wired->SetPin(pin, level != 0);
  return ESP_OK;
}

int gpio_get_level(gpio_num_t pin) { return pin == bn::hw::kBusy && wired->Busy() ? 1 : 0; }

esp_err_t gpio_install_isr_service(int flags) {
  static_cast<void>(flags);
  return ESP_OK;
}

esp_err_t gpio_isr_handler_add(gpio_num_t pin, gpio_isr_t handler, void* context) {
  static_cast<void>(pin);
  wired->handler = handler;
  wired->handlerContext = context;
  return ESP_OK;
}

esp_err_t spi_bus_add_device(spi_host_device_t host, const spi_device_interface_config_t* config,
                             spi_device_handle_t* device) {
  static_cast<void>(host);
  static_cast<void>(config);
  *device = nullptr;
  return ESP_OK;
}

esp_err_t spi_device_acquire_bus(spi_device_handle_t device, TickType_t wait) {
  static_cast<void>(device);
  static_cast<void>(wait);
  return ESP_OK;
}

void spi_device_release_bus(spi_device_handle_t device) { static_cast<void>(device); }

esp_err_t spi_device_polling_transmit(spi_device_handle_t device, spi_transaction_t* transaction) {
  static_cast<void>(device);
  const bool inside = (transaction->flags & SPI_TRANS_USE_TXDATA) != 0;
  const auto* bytes = inside ? &transaction->tx_data[0] : static_cast<const std::uint8_t*>(transaction->tx_buffer);
  wired->Advance(1);
  const std::span<const std::uint8_t> sent(bytes, transaction->length / 8);
  if (wired->Loses(sent)) {
    return ESP_ERR_INVALID_STATE;
  }
  wired->Receive(sent);
  return ESP_OK;
}

// NOLINTEND(readability-identifier-naming)
