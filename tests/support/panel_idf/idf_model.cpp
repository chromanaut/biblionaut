#include "idf_model.h"

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <driver/ledc.h>
#include <driver/spi_master.h>
#include <driver/usb_serial_jtag.h>
#include <esp_adc/adc_cali.h>
#include <esp_adc/adc_cali_scheme.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_err.h>
#include <esp_heap_caps.h>
#include <esp_lcd_io_i80.h>
#include <esp_lcd_panel_io.h>
#include <esp_memory_utils.h>
#include <esp_pm.h>
#include <esp_private/esp_clk.h>
#include <esp_rom_sys.h>
#include <esp_sleep.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <soc/rtc.h>

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "core/byte_sink.h"
#include "esp32/bring_up.h"
#include "esp32/loop.h"
#include "hw/platform.h"
#include "stream_fakes.h"

struct tskTaskControlBlock {
  std::condition_variable turn;
  // While the task waits: its condition (ready) and its deadline.
  bool waiting = false;
  std::function<bool()> ready;
  std::uint64_t deadlineUs = 0;
  bool ended = false;
  std::uint32_t notified = 0;
  UBaseType_t priority = 1;
  BaseType_t core = 0;
};

struct esp_timer {
  void (*callback)(void* argument);
  void* argument;
  std::string name;
  bool started = false;
};

struct esp_lcd_i80_bus {};
struct esp_lcd_panel_io {
  esp_lcd_panel_io_color_trans_done_cb_t done;
  void* context;
  std::size_t depth;
  std::deque<int> waiting;  // The times of the rows after the one on the bus.
  bool sending = false;
  // The rows whose memory the bus may still read.
  std::deque<const void*> held;
  std::size_t finished = 0;  // How many of the held rows the bus has finished.
  int select = -1;           // The pin that is low while the bus sends a row.
};

namespace bn::test::idf {

namespace {

constexpr std::uint64_t kNever = std::numeric_limits<std::uint64_t>::max();
constexpr std::size_t kPins = 64;
constexpr std::size_t kPwmChannels = 2;

// A device's handle points into this array, at the index of its I2C address.
std::array<std::byte, 128> i2cParts{};

std::uint8_t AddressOf(i2c_master_dev_handle_t device) {
  return static_cast<std::uint8_t>(reinterpret_cast<const std::byte*>(device) - i2cParts.data());
}

struct Event {
  std::uint64_t atUs;
  std::function<void()> run;
};

struct PwmChannel {
  std::uint32_t next = 0;
  std::uint32_t duty = 0;
  bool accepts = true;
  // Whether the driver configured the channel to continue in light sleep.
  bool keptAlive = false;
};

struct PwmTimer {
  bool setUp = false;
  bool paused = false;
  bool fromCrystal = false;
  std::uint64_t periodUs = 0;
};

// The state of the model. Only the task that is running (`current`) uses it. A
// task locks the mutex only to start the next one and to wait for its own turn.
struct Model {
  std::mutex mutex;
  std::vector<std::unique_ptr<tskTaskControlBlock>> tasks;
  tskTaskControlBlock* current = nullptr;
  std::uint64_t nowUs = 1'000'000;
  std::vector<Event> events;
  std::array<bool, kPins> driven{};
  std::array<bool, kPins> outputs{};
  std::array<bool, kPins> followsBus{};
  // The outputs whose level the processor can also read.
  std::array<bool, kPins> readBack{};
  std::array<std::pair<gpio_isr_t, void*>, kPins> handlers{};
  std::array<gpio_int_type_t, kPins> interrupts{};
  // The pins that can wake the chip, and whether one ended the last light
  // sleep.
  std::array<bool, kPins> wakes{};
  bool pinsCanWake = false;
  bool wokenByPin = false;
  std::deque<esp_timer> timers;
  Hardware hardware;
  int awakeHolds = 0;
  unsigned loopWakes = 0;
  bool inT5 = false;
  bool inPaperS3 = false;
  bool inMetalio4Plus = false;
  bool inEegoreadA4 = false;
  bool inMetalio4 = false;
  bool computerConnected = false;
  bool fromPowerOff = false;
  std::uint64_t chipStartedUs = 0;
  std::uint8_t i2cAddress = 0;
  std::deque<int> spiClocks;  // Each device's clock rate. A device's handle points to its rate.
  int spiClockHz = 0;
  std::array<PwmChannel, kPwmChannels> pwm{};
  PwmTimer pwmTimer;
  // The number of requests to keep the domain of the low-power pins on.
  unsigned lowPowerPinRequests = 0;
  PowerManagement power;
  std::array<bool, kPins> kept{};
  std::vector<esp_pm_sleep_cbs_register_config_t> sleepCallbacks;
  bool markedAsleep = false;
  bool wasMarkedAsleep = false;
  bool busMade = false;
  esp_lcd_panel_io_handle_t io = nullptr;  // The bus's only device, or null.
};

// Returns the model. It is never destroyed, because the drivers' tasks still
// wait in it when the program ends.
Model& Get() {
  static Model& model = *[] {
    auto* made = new Model;
    made->tasks.push_back(std::make_unique<tskTaskControlBlock>());
    made->current = made->tasks.back().get();  // The test's own task.
    return made;
  }();
  return model;
}

std::uint64_t NextEventUs() {
  std::uint64_t next = kNever;
  for (const Event& event : Get().events) {
    next = std::min(next, event.atUs);
  }
  return next;
}

// Advances the time to `us`, and runs each event when it is due.
void CountUpTo(std::uint64_t us) {
  Model& model = Get();
  for (std::uint64_t next = NextEventUs(); next <= us; next = NextEventUs()) {
    const auto due = std::ranges::find(model.events, next, &Event::atUs);
    const std::function<void()> run = std::move(due->run);
    model.events.erase(due);
    model.nowUs = std::max(model.nowUs, next);
    run();
  }
  model.nowUs = std::max(model.nowUs, us);
}

// Returns the ready task with the highest priority. If no task is ready,
// advances the time until one is.
tskTaskControlBlock* NextTask() {
  const Model& model = Get();
  for (;;) {
    tskTaskControlBlock* next = nullptr;
    std::uint64_t soonest = NextEventUs();
    for (const auto& task : model.tasks) {
      if (task->ended || !task->waiting) {
        continue;
      }
      if (task->ready() || model.nowUs >= task->deadlineUs) {
        next = next == nullptr || task->priority > next->priority ? task.get() : next;
      } else {
        soonest = std::min(soonest, task->deadlineUs);
      }
    }
    if (next != nullptr) {
      return next;
    }
    if (soonest == kNever) {
      std::abort();  // Every task waits for an event that never comes.
    }
    CountUpTo(soonest);
  }
}

// Waits until `ready` returns true, or until `us` microseconds have passed.
void Wait(std::uint64_t us, std::function<bool()> ready) {
  Model& model = Get();
  tskTaskControlBlock* const self = model.current;
  self->ready = std::move(ready);
  self->deadlineUs = us == kNever ? kNever : model.nowUs + us;
  self->waiting = true;
  tskTaskControlBlock* const next = NextTask();
  if (next != self) {
    std::unique_lock lock(model.mutex);
    model.current = next;
    next->turn.notify_one();
    self->turn.wait(lock, [&model, self] { return model.current == self; });
  }
  self->waiting = false;
}

std::uint64_t TicksUs(TickType_t ticks) {
  return ticks == portMAX_DELAY ? kNever : std::uint64_t{ticks} * portTICK_PERIOD_MS * 1000U;
}

void SendNextRow(esp_lcd_panel_io_handle_t io) {
  if (io->sending || io->waiting.empty()) {
    return;
  }
  const int us = io->waiting.front();
  io->waiting.pop_front();
  io->sending = true;
  if (us == kRowNeverOut) {
    return;
  }
  const bool reported = us != kRowNotReported;
  After(reported ? static_cast<std::uint64_t>(us) : 15U, [io, reported] {
    io->sending = false;
    if (reported) {
      esp_lcd_panel_io_event_data_t data;
      (void)io->done(io, &data, io->context);
      ++io->finished;
    }
    SendNextRow(io);
  });
}

// Releases the oldest held row, and first waits until the bus has finished it.
void TakeRowBack(esp_lcd_panel_io_handle_t io) {
  if (io->finished == 0) {
    Wait(kNever, [io] { return io->finished > 0; });
  }
  --io->finished;
  io->held.pop_front();
}

}  // namespace

Hardware& Hw() { return Get().hardware; }
std::uint64_t NowUs() { return Get().nowUs; }
void WaitUs(std::uint64_t us) {
  Wait(us, [] { return false; });
}
void After(std::uint64_t us, std::function<void()> event) {
  Get().events.push_back({.atUs = Get().nowUs + us, .run = std::move(event)});
}
void Interrupt(int pin, bool rises) {
  const auto [handler, context] = Get().handlers.at(static_cast<std::size_t>(pin));
  const gpio_int_type_t edge = rises ? GPIO_INTR_POSEDGE : GPIO_INTR_NEGEDGE;
  if (handler != nullptr && Get().interrupts.at(static_cast<std::size_t>(pin)) == edge) {
    handler(context);
  }
}
void RunTimer(std::string_view name) {
  const auto timer = std::ranges::find(Get().timers, name, &esp_timer::name);
  if (timer != Get().timers.end() && timer->started) {
    timer->callback(timer->argument);
  }
}
void EndRows() {
  esp_lcd_panel_io* const io = Get().io;
  if (io == nullptr || io->held.size() == io->finished) {
    return;
  }
  // Rows that are only slow finish in this time.
  constexpr std::uint64_t kSlowestRowUs = 10'000'000;
  WaitUs(kSlowestRowUs);
  io->waiting.clear();
  io->sending = false;
  for (std::size_t row = io->finished; row < io->held.size(); ++row) {
    esp_lcd_panel_io_event_data_t data;
    (void)io->done(io, &data, io->context);
  }
  io->finished = io->held.size();
}
bool Driven(int pin) { return Get().driven.at(static_cast<std::size_t>(pin)); }
bool IsOutput(int pin) { return Get().outputs.at(static_cast<std::size_t>(pin)); }
bool FollowsBus(int pin) { return Get().followsBus.at(static_cast<std::size_t>(pin)); }
int& AwakeHolds() { return Get().awakeHolds; }
unsigned& LoopWakes() { return Get().loopWakes; }
bool& InT5() { return Get().inT5; }
bool& InPaperS3() { return Get().inPaperS3; }
bool& InMetalio4Plus() { return Get().inMetalio4Plus; }
bool& InEegoreadA4() { return Get().inEegoreadA4; }
bool& InMetalio4() { return Get().inMetalio4; }
void StartFromPowerOff(std::uint64_t ranUs) {
  Get().fromPowerOff = true;
  Get().chipStartedUs = Get().nowUs - ranUs;
}
void StartByRestart() { Get().fromPowerOff = false; }
bool& ComputerConnected() { return Get().computerConnected; }
std::uint8_t I2cAddress() { return Get().i2cAddress; }
std::size_t SpiDevices() { return Get().spiClocks.size(); }
int SpiClockHz() { return Get().spiClockHz; }
std::uint32_t PwmDuty(int channel) { return Get().pwm.at(static_cast<std::size_t>(channel)).duty; }
bool& PwmAccepts(int channel) { return Get().pwm.at(static_cast<std::size_t>(channel)).accepts; }
const PowerManagement& Power() { return Get().power; }
bool CrystalStaysOn() {
  const auto keptAlive = [](const PwmChannel& channel) { return channel.keptAlive; };
  return Get().pwmTimer.setUp && Get().pwmTimer.fromCrystal && std::ranges::any_of(Get().pwm, keptAlive);
}
bool LowPowerPinsStayOn() { return Get().lowPowerPinRequests > 0; }
bool PwmGoesOnInSleep() {
  return CrystalStaysOn() && !Get().pwmTimer.paused && (!Get().inMetalio4Plus || LowPowerPinsStayOn());
}
bool KeptThroughSleep(int pin) { return Get().kept.at(static_cast<std::size_t>(pin)); }
bool SleepLightly(std::int64_t us, int risingPin) {
  Model& model = Get();
  for (const auto& callbacks : model.sleepCallbacks) {
    (void)callbacks.enter_cb(us, callbacks.enter_cb_user_arg);
  }
  model.wasMarkedAsleep = model.markedAsleep;
  // Only a level can wake the chip, not an edge.
  model.wokenByPin = risingPin >= 0 && model.pinsCanWake && model.wakes.at(static_cast<std::size_t>(risingPin)) &&
                     model.interrupts.at(static_cast<std::size_t>(risingPin)) == GPIO_INTR_HIGH_LEVEL;
  for (const auto& callbacks : model.sleepCallbacks) {
    (void)callbacks.exit_cb(us, callbacks.exit_cb_user_arg);
  }
  return model.wokenByPin;
}
bool MarkedAsleep() { return Get().markedAsleep; }
bool WasMarkedAsleep() { return Get().wasMarkedAsleep; }
FakeSink& Serial() {
  static FakeSink serial;
  return serial;
}

}  // namespace bn::test::idf

using bn::test::idf::AddressOf;
using bn::test::idf::CountUpTo;
using bn::test::idf::Get;
using bn::test::idf::i2cParts;
using bn::test::idf::Model;
using bn::test::idf::NextTask;
using bn::test::idf::PwmChannel;
using bn::test::idf::SendNextRow;
using bn::test::idf::TakeRowBack;
using bn::test::idf::TicksUs;
using bn::test::idf::Wait;

// FreeRTOS.

int xPortGetCoreID() { return Get().current->core; }

BaseType_t xTaskCreatePinnedToCore(TaskFunction_t code, const char* /*name*/, std::uint32_t /*stackBytes*/,
                                   void* argument, UBaseType_t priority, TaskHandle_t* task, BaseType_t core) {
  Model& model = Get();
  model.tasks.push_back(std::make_unique<tskTaskControlBlock>());
  tskTaskControlBlock* const made = model.tasks.back().get();
  made->priority = priority;
  made->core = core;
  made->waiting = true;
  made->ready = [] { return true; };
  if (task != nullptr) {
    *task = made;
  }
  std::thread([&model, made, code, argument] {
    {
      std::unique_lock lock(model.mutex);
      made->turn.wait(lock, [&model, made] { return model.current == made; });
    }
    made->waiting = false;
    code(argument);
    made->ended = true;
    tskTaskControlBlock* const next = NextTask();
    const std::scoped_lock lock(model.mutex);
    model.current = next;
    next->turn.notify_one();
  }).detach();
  return pdPASS;
}

BaseType_t xTaskCreate(TaskFunction_t code, const char* name, std::uint32_t stackBytes, void* argument,
                       UBaseType_t priority, TaskHandle_t* task) {
  return xTaskCreatePinnedToCore(code, name, stackBytes, argument, priority, task, 0);
}

// Does nothing. The task ends when its function returns, right after this call.
void vTaskDelete(TaskHandle_t /*task*/) {}

// Ends at a tick, as FreeRTOS's function does.
void vTaskDelay(TickType_t ticks) {
  const std::uint64_t tickUs = TicksUs(1);
  Wait(TicksUs(ticks) - (Get().nowUs % tickUs), [] { return false; });
}

UBaseType_t uxTaskPriorityGet(TaskHandle_t task) { return (task == nullptr ? Get().current : task)->priority; }
TaskHandle_t xTaskGetCurrentTaskHandle() { return Get().current; }

BaseType_t xTaskNotifyGive(TaskHandle_t task) {
  ++task->notified;
  return pdPASS;
}

std::uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t wait) {
  tskTaskControlBlock* const self = Get().current;
  Wait(TicksUs(wait), [self] { return self->notified > 0; });
  const std::uint32_t count = self->notified;
  self->notified = clear == pdTRUE || count == 0 ? 0 : count - 1;
  return count;
}

SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t* memory) {
  *memory = {};
  return memory;
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t semaphore, TickType_t wait) {
  if (!semaphore->given && wait > 0) {
    Wait(TicksUs(wait), [semaphore] { return semaphore->given; });
  }
  return std::exchange(semaphore->given, false) ? pdTRUE : pdFALSE;
}

// A new mutex is free, unlike a new binary semaphore.
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t* memory) {
  *memory = {.given = true};
  return memory;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t semaphore) {
  semaphore->given = true;
  return pdTRUE;
}

BaseType_t xSemaphoreGiveFromISR(SemaphoreHandle_t semaphore, BaseType_t* /*woken*/) {
  semaphore->given = true;
  return pdTRUE;
}

QueueHandle_t xQueueCreateStatic(UBaseType_t length, UBaseType_t itemBytes, std::uint8_t* storage,
                                 StaticQueue_t* memory) {
  *memory = {.storage = storage, .length = length, .itemBytes = itemBytes};
  return memory;
}

BaseType_t xQueueSend(QueueHandle_t queue, const void* item, TickType_t /*wait*/) {
  if (queue->count == queue->length) {
    return pdFALSE;
  }
  const UBaseType_t place = (queue->first + queue->count++) % queue->length;
  std::memcpy(queue->storage + std::size_t{place} * queue->itemBytes, item, queue->itemBytes);
  return pdTRUE;
}

BaseType_t xQueueReceive(QueueHandle_t queue, void* item, TickType_t /*wait*/) {
  if (queue->count == 0) {
    return pdFALSE;
  }
  std::memcpy(item, queue->storage + std::size_t{queue->first} * queue->itemBytes, queue->itemBytes);
  queue->first = (queue->first + 1) % queue->length;
  --queue->count;
  return pdTRUE;
}

UBaseType_t uxQueueSpacesAvailable(QueueHandle_t queue) { return queue->length - queue->count; }

// The clock and memory.

std::int64_t esp_timer_get_time() {
  CountUpTo(Get().nowUs + 1);
  return static_cast<std::int64_t>(Get().nowUs);
}

esp_err_t esp_timer_create(const esp_timer_create_args_t* config, esp_timer_handle_t* timer) {
  const char* const name = config->name == nullptr ? "" : config->name;
  *timer = &Get().timers.emplace_back(esp_timer{.callback = config->callback, .argument = config->arg, .name = name});
  return ESP_OK;
}
esp_err_t esp_timer_start_periodic(esp_timer_handle_t timer, std::uint64_t /*periodUs*/) {
  timer->started = true;
  return ESP_OK;
}
esp_err_t esp_timer_stop_blocking(esp_timer_handle_t timer, std::uint32_t /*timeoutTicks*/) {
  timer->started = false;
  return ESP_OK;
}

void esp_rom_delay_us(std::uint32_t us) { CountUpTo(Get().nowUs + us); }

void* heap_caps_malloc(std::size_t bytes, std::uint32_t /*caps*/) { return ::operator new(bytes, std::nothrow); }
void heap_caps_free(void* memory) { ::operator delete(memory); }

// Pins.

esp_err_t gpio_config(const gpio_config_t* config) {
  for (std::size_t pin = 0; pin < Get().outputs.size(); ++pin) {
    if ((config->pin_bit_mask >> pin & 1U) != 0) {
      (void)gpio_set_direction(static_cast<gpio_num_t>(pin), config->mode);
      (void)gpio_set_intr_type(static_cast<gpio_num_t>(pin), config->intr_type);
    }
  }
  return ESP_OK;
}
esp_err_t gpio_set_direction(gpio_num_t pin, gpio_mode_t mode) {
  const bool was = std::exchange(Get().outputs.at(static_cast<std::size_t>(pin)), mode != GPIO_MODE_INPUT);
  // ESP-IDF takes the pin from any peripheral that drives it.
  Get().followsBus.at(static_cast<std::size_t>(pin)) = false;
  if (was && mode == GPIO_MODE_INPUT && Get().hardware.pinLetGo) {
    Get().hardware.pinLetGo(pin);
  }
  Get().readBack.at(static_cast<std::size_t>(pin)) = mode == GPIO_MODE_INPUT_OUTPUT;
  return ESP_OK;
}

esp_err_t gpio_set_level(gpio_num_t pin, std::uint32_t level) {
  bool& driven = Get().driven.at(static_cast<std::size_t>(pin));
  if (driven != (level != 0)) {
    driven = level != 0;
    if (Get().hardware.pinChanged) {
      Get().hardware.pinChanged(pin, driven);
    }
  }
  return ESP_OK;
}

int gpio_get_level(gpio_num_t pin) {
  if (Get().readBack.at(static_cast<std::size_t>(pin))) {
    return Get().driven.at(static_cast<std::size_t>(pin)) ? 1 : 0;
  }
  return !Get().hardware.pinLevel || Get().hardware.pinLevel(pin) ? 1 : 0;
}
esp_err_t gpio_hold_en(gpio_num_t /*pin*/) { return ESP_OK; }
esp_err_t gpio_hold_dis(gpio_num_t /*pin*/) { return ESP_OK; }
void gpio_deep_sleep_hold_en() {}
esp_err_t gpio_install_isr_service(int /*flags*/) { return ESP_OK; }

esp_err_t gpio_set_intr_type(gpio_num_t pin, gpio_int_type_t type) {
  Get().interrupts.at(static_cast<std::size_t>(pin)) = type;
  return ESP_OK;
}
esp_err_t gpio_wakeup_enable(gpio_num_t pin, gpio_int_type_t level) {
  if (level != GPIO_INTR_HIGH_LEVEL) {
    return ESP_FAIL;
  }
  Get().wakes.at(static_cast<std::size_t>(pin)) = true;
  return gpio_set_intr_type(pin, level);
}
esp_err_t gpio_wakeup_disable(gpio_num_t pin) {
  Get().wakes.at(static_cast<std::size_t>(pin)) = false;
  return ESP_OK;
}

esp_err_t gpio_isr_handler_add(gpio_num_t pin, gpio_isr_t handler, void* context) {
  if (Get().hardware.takesHandler && !Get().hardware.takesHandler(pin)) {
    return ESP_FAIL;
  }
  Get().handlers.at(static_cast<std::size_t>(pin)) = {handler, context};
  return ESP_OK;
}
esp_err_t gpio_isr_handler_remove(gpio_num_t pin) { return gpio_isr_handler_add(pin, nullptr, nullptr); }

// The converter.

esp_err_t adc_oneshot_new_unit(const adc_oneshot_unit_init_cfg_t* /*config*/, adc_oneshot_unit_handle_t* unit) {
  static std::byte made{};
  *unit = reinterpret_cast<adc_oneshot_unit_handle_t>(&made);
  return ESP_OK;
}
esp_err_t adc_oneshot_config_channel(adc_oneshot_unit_handle_t /*unit*/, adc_channel_t channel,
                                     const adc_oneshot_chan_cfg_t* /*config*/) {
  return Get().hardware.takesChannel && !Get().hardware.takesChannel(channel) ? ESP_FAIL : ESP_OK;
}
esp_err_t adc_oneshot_read(adc_oneshot_unit_handle_t /*unit*/, adc_channel_t channel, int* reading) {
  *reading = Get().hardware.converter ? Get().hardware.converter(channel) : 0;
  return *reading < 0 ? ESP_FAIL : ESP_OK;
}
esp_err_t adc_cali_create_scheme_curve_fitting(const adc_cali_curve_fitting_config_t* /*config*/,
                                               adc_cali_handle_t* scheme) {
  if (!Get().hardware.calibrated) {
    return ESP_FAIL;
  }
  static std::byte made{};
  *scheme = reinterpret_cast<adc_cali_handle_t>(&made);
  return ESP_OK;
}
esp_err_t adc_cali_raw_to_voltage(adc_cali_handle_t /*scheme*/, int reading, int* millivolts) {
  *millivolts = reading;
  return ESP_OK;
}

// Power management, restarts, and the chip's start.

esp_err_t esp_pm_configure(const void* config) {
  const auto& given = *static_cast<const esp_pm_config_t*>(config);
  Get().power = {
      .lightSleep = given.light_sleep_enable, .slowestMhz = given.min_freq_mhz, .fastestMhz = given.max_freq_mhz};
  return ESP_OK;
}
esp_err_t esp_pm_light_sleep_register_cbs(esp_pm_sleep_cbs_register_config_t* callbacks) {
  Get().sleepCallbacks.push_back(*callbacks);
  return ESP_OK;
}

void esp_restart() { std::abort(); }
esp_reset_reason_t esp_reset_reason() { return Get().fromPowerOff ? ESP_RST_POWERON : ESP_RST_SW; }

// A cycle of the model's RTC counter takes 8 microseconds.
std::uint32_t esp_clk_slowclk_cal_get() { return 8; }
std::uint64_t rtc_time_get() { return (Get().nowUs - Get().chipStartedUs) / esp_clk_slowclk_cal_get(); }
std::uint64_t rtc_time_slowclk_to_us(std::uint64_t cycles, std::uint32_t period) { return cycles * period; }

esp_err_t esp_task_wdt_delete(TaskHandle_t /*task*/) { return ESP_OK; }
bool usb_serial_jtag_is_connected() { return Get().computerConnected; }

std::uint32_t esp_sleep_get_wakeup_causes() {
  return 1U << std::to_underlying(Get().wokenByPin ? ESP_SLEEP_WAKEUP_GPIO : ESP_SLEEP_WAKEUP_TIMER);
}
esp_err_t esp_sleep_enable_gpio_wakeup() {
  Get().pinsCanWake = true;
  return ESP_OK;
}
esp_err_t esp_sleep_enable_ext0_wakeup(gpio_num_t /*pin*/, int /*level*/) { return ESP_OK; }
void esp_deep_sleep_start() {
  if (Get().hardware.deepSleep) {
    Get().hardware.deepSleep();
  }
  std::abort();
}

// I2C.

esp_err_t i2c_del_master_bus(i2c_master_bus_handle_t /*bus*/) { return ESP_OK; }
esp_err_t i2c_master_bus_add_device(i2c_master_bus_handle_t bus, const i2c_device_config_t* config,
                                    i2c_master_dev_handle_t* device) {
  return bn::hw::AddI2cPart(bus, static_cast<std::uint8_t>(config->device_address), *device) ? ESP_OK : ESP_FAIL;
}
esp_err_t i2c_master_bus_rm_device(i2c_master_dev_handle_t /*device*/) { return ESP_OK; }

// Each byte after the second goes to the next register.
esp_err_t i2c_master_transmit(i2c_master_dev_handle_t device, const std::uint8_t* bytes, std::size_t count,
                              int /*timeoutMs*/) {
  Get().i2cAddress = AddressOf(device);
  const auto& write = Get().hardware.i2cWrite;
  if (count < 2 || !write) {
    return ESP_FAIL;
  }
  for (std::size_t i = 1; i < count; ++i) {
    if (!write(static_cast<std::uint8_t>(bytes[0] + i - 1), bytes[i])) {
      return ESP_FAIL;
    }
  }
  return ESP_OK;
}

// Each byte after the first comes from the next register.
esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t device, const std::uint8_t* bytes, std::size_t count,
                                      std::uint8_t* out, std::size_t outCount, int /*timeoutMs*/) {
  Get().i2cAddress = AddressOf(device);
  const auto& read = Get().hardware.i2cRead;
  if (count != 1 || !read) {
    return ESP_FAIL;
  }
  for (std::size_t i = 0; i < outCount; ++i) {
    if (!read(static_cast<std::uint8_t>(bytes[0] + i), out[i])) {
      return ESP_FAIL;
    }
  }
  return ESP_OK;
}

// The PWM.

namespace {

// Gives `channel` a duty, which takes effect when the timer's next period
// begins.
void PutOut(PwmChannel& channel, std::uint32_t duty) {
  bn::test::idf::After(Get().pwmTimer.periodUs, [&channel, duty] {
    if (Get().pwmTimer.setUp && !Get().pwmTimer.paused) {
      channel.duty = duty;
    }
  });
}

}  // namespace

esp_err_t ledc_timer_config(const ledc_timer_config_t* config) {
  auto& timer = Get().pwmTimer;
  if (config->deconfigure) {
    if (!timer.setUp || !timer.paused) {
      return ESP_FAIL;
    }
    timer = {};
    return ESP_OK;
  }
  timer = {.setUp = true,
           .paused = false,
           .fromCrystal = config->clk_cfg == LEDC_USE_XTAL_CLK,
           .periodUs = 1'000'000 / config->freq_hz};
  return ESP_OK;
}

esp_err_t ledc_timer_pause(ledc_mode_t /*mode*/, ledc_timer_t /*timer*/) {
  Get().pwmTimer.paused = true;
  return ESP_OK;
}

esp_err_t ledc_channel_config(const ledc_channel_config_t* config) {
  PwmChannel& channel = Get().pwm.at(static_cast<std::size_t>(config->channel));
  channel.keptAlive = config->sleep_mode == LEDC_SLEEP_MODE_KEEP_ALIVE;
  if (channel.keptAlive) {
    Get().kept.at(static_cast<std::size_t>(config->gpio_num)) = true;
    if (Get().inMetalio4Plus) {
      // ESP-IDF's driver does this for a low-power pin of an ESP32-S31.
      return esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
    }
  }
  return ESP_OK;
}

esp_err_t esp_sleep_pd_config(esp_sleep_pd_domain_t /*domain*/, esp_sleep_pd_option_t option) {
  unsigned& requests = Get().lowPowerPinRequests;
  if (option == ESP_PD_OPTION_ON) {
    ++requests;
  } else if (option == ESP_PD_OPTION_AUTO) {
    requests = 0;
  } else if (requests > 0) {
    --requests;
  }
  return ESP_OK;
}

esp_err_t ledc_set_duty(ledc_mode_t /*mode*/, ledc_channel_t channel, std::uint32_t duty) {
  PwmChannel& set = Get().pwm.at(static_cast<std::size_t>(channel));
  if (!set.accepts) {
    return ESP_FAIL;
  }
  set.next = duty;
  return ESP_OK;
}

esp_err_t ledc_update_duty(ledc_mode_t /*mode*/, ledc_channel_t channel) {
  PwmChannel& updated = Get().pwm.at(static_cast<std::size_t>(channel));
  PutOut(updated, updated.next);
  return ESP_OK;
}

esp_err_t ledc_stop(ledc_mode_t /*mode*/, ledc_channel_t channel, std::uint32_t /*idleLevel*/) {
  PwmChannel& stopped = Get().pwm.at(static_cast<std::size_t>(channel));
  if (!stopped.accepts) {
    return ESP_FAIL;
  }
  PutOut(stopped, 0);
  return ESP_OK;
}

// SPI.

esp_err_t spi_bus_initialize(spi_host_device_t /*host*/, const spi_bus_config_t* /*config*/, int /*dma*/) {
  return ESP_OK;
}

esp_err_t spi_bus_add_device(spi_host_device_t /*host*/, const spi_device_interface_config_t* config,
                             spi_device_handle_t* device) {
  *device = reinterpret_cast<spi_device_handle_t>(&Get().spiClocks.emplace_back(config->clock_speed_hz));
  return ESP_OK;
}

esp_err_t spi_device_acquire_bus(spi_device_handle_t /*device*/, TickType_t /*wait*/) { return ESP_OK; }
void spi_device_release_bus(spi_device_handle_t /*device*/) {}

esp_err_t spi_device_polling_transmit(spi_device_handle_t device, spi_transaction_t* transaction) {
  Get().spiClockHz = *reinterpret_cast<const int*>(device);
  if (Get().hardware.spiWorks && !Get().hardware.spiWorks()) {
    return ESP_FAIL;
  }
  if (transaction->rxlength > 0) {
    const bool inside = (transaction->flags & SPI_TRANS_USE_RXDATA) != 0;
    auto* bytes = inside ? transaction->rx_data : static_cast<std::uint8_t*>(transaction->rx_buffer);
    if (Get().hardware.spiRead) {
      Get().hardware.spiRead({bytes, transaction->rxlength / 8});
    }
    return ESP_OK;
  }
  const bool carriesData = (transaction->flags & SPI_TRANS_USE_TXDATA) != 0;
  const auto* bytes = carriesData ? transaction->tx_data : static_cast<const std::uint8_t*>(transaction->tx_buffer);
  if (Get().hardware.spiSent) {
    Get().hardware.spiSent({bytes, transaction->length / 8});
  }
  return ESP_OK;
}

bool esp_ptr_dma_capable(const void* pointer) {
  return !Get().hardware.dmaReaches || Get().hardware.dmaReaches(pointer);
}

// The LCD unit's bus.

esp_err_t esp_lcd_new_i80_bus(const esp_lcd_i80_bus_config_t* config, esp_lcd_i80_bus_handle_t* bus) {
  if (std::exchange(Get().busMade, true)) {
    return ESP_FAIL;
  }
  for (std::size_t line = 0; line < config->bus_width; ++line) {
    Get().followsBus.at(static_cast<std::size_t>(config->data_gpio_nums[line])) = true;
  }
  Get().followsBus.at(static_cast<std::size_t>(config->dc_gpio_num)) = true;
  Get().followsBus.at(static_cast<std::size_t>(config->wr_gpio_num)) = true;
  *bus = new esp_lcd_i80_bus;
  return ESP_OK;
}

esp_err_t esp_lcd_del_i80_bus(esp_lcd_i80_bus_handle_t bus) {
  delete bus;
  Get().busMade = false;
  return ESP_OK;
}

esp_err_t esp_lcd_new_panel_io_i80(esp_lcd_i80_bus_handle_t /*bus*/, const esp_lcd_panel_io_i80_config_t* config,
                                   esp_lcd_panel_io_handle_t* io) {
  *io = new esp_lcd_panel_io{.done = config->on_color_trans_done,
                             .context = config->user_ctx,
                             .depth = config->trans_queue_depth,
                             .waiting = {},
                             .held = {},
                             .select = config->cs_gpio_num};
  (void)gpio_set_direction(static_cast<gpio_num_t>(config->cs_gpio_num), GPIO_MODE_OUTPUT);
  Get().followsBus.at(static_cast<std::size_t>(config->cs_gpio_num)) = true;
  Get().io = *io;
  return ESP_OK;
}

esp_err_t esp_lcd_panel_io_tx_color(esp_lcd_panel_io_handle_t io, int /*command*/, const void* color,
                                    std::size_t bytes) {
  const auto& sent = Get().hardware.rowSent;
  const int us = sent ? sent({static_cast<const std::uint8_t*>(color), bytes}) : 15;
  if (us == bn::test::idf::kRowRefused) {
    return ESP_ERR_INVALID_SIZE;
  }
  if (io->held.size() == io->depth) {
    TakeRowBack(io);
  }
  io->held.push_back(color);
  io->waiting.push_back(us);
  SendNextRow(io);
  return ESP_OK;
}

esp_err_t esp_lcd_panel_io_del(esp_lcd_panel_io_handle_t io) {
  while (!io->held.empty()) {
    TakeRowBack(io);
  }
  (void)gpio_set_direction(static_cast<gpio_num_t>(io->select), GPIO_MODE_INPUT);
  delete io;
  Get().io = nullptr;
  return ESP_OK;
}

// The parts of hw/esp32 that the drivers use.

namespace bn::hw {

AwakeHold::AwakeHold(const char* /*name*/) noexcept {}

// The model has no locks of ESP-IDF's power management, so an AwakeHold only
// counts.
void AwakeHold::Hold() noexcept {
  test::idf::AwakeHolds() += held_ ? 0 : 1;
  held_ = speed_ == nullptr && awake_ == nullptr;
}

void AwakeHold::Release() noexcept {
  test::idf::AwakeHolds() -= held_ ? 1 : 0;
  held_ = false;
}

void KeepPinThroughSleep(gpio_num_t pin) noexcept { Get().kept.at(static_cast<std::size_t>(pin)) = true; }
void MarkLightSleep(bool asleep) noexcept { Get().markedAsleep = asleep; }
core::ByteSink& SystemSerial() noexcept { return test::idf::Serial(); }

void WakeLoop() noexcept { ++test::idf::LoopWakes(); }
void WakeLoopFromIsr() noexcept { ++test::idf::LoopWakes(); }

esp_err_t ConfigurePinsAgain(const gpio_config_t& config) noexcept { return gpio_config(&config); }

bool AddI2cPart(i2c_master_bus_handle_t /*bus*/, std::uint8_t address, i2c_master_dev_handle_t& device) noexcept {
  device = reinterpret_cast<i2c_master_dev_handle_t>(&i2cParts.at(address));
  return true;
}

bool ReadI2cPart(i2c_master_bus_handle_t bus, std::uint8_t address, std::uint8_t reg, std::uint8_t* out,
                 std::size_t count) noexcept {
  i2c_master_dev_handle_t device = nullptr;
  return AddI2cPart(bus, address, device) && i2c_master_transmit_receive(device, &reg, 1, out, count, 0) == ESP_OK;
}

}  // namespace bn::hw
