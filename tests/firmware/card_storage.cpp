// Runs the card's driver (hw/esp32/sd_storage.cpp) on the host, over the
// FatFS and the SD commands that a firmware build compiles and a simulated
// card that fails writes. tools/check-fatfs.py builds and runs it.
#include <diskio_impl.h>
#include <driver/gpio.h>
#include <driver/sdspi_host.h>
#include <driver/spi_master.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <ff.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <sd_protocol_defs.h>
#include <sdmmc_cmd.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "core/storage.h"
#include "esp32/card_bus.h"
#include "hw/platform.h"

namespace {

using bn::core::FileHandle;
using bn::core::OpenMode;
using bn::core::Storage;
using bn::core::StorageStatus;
using Bytes = std::vector<std::uint8_t>;

constexpr std::size_t kSector = 512;
constexpr unsigned kForever = 1'000'000;
// The application's watchdog (CONFIG_ESP_TASK_WDT_TIMEOUT_S).
constexpr std::int64_t kWatchdogUs = 5'000'000;

std::string scenario;  // What is running, for a failure's message.

#define CHECK(condition) ((condition) ? (void)0 : Fail(#condition, __LINE__))
[[noreturn]] void Fail(const char* condition, int line) {
  std::fprintf(stderr, "card storage: %s: line %d failed: %s\n", scenario.c_str(), line, condition);
  std::_Exit(EXIT_FAILURE);
}

// ---- The card ----

enum class Fault : std::uint8_t {
  kRefuse,  // The card refuses the data: it takes half of the blocks, and no more until it is told to stop.
  kStatus,  // The card accepts the data, stores nothing, and says so when it is asked for its status.
  kStall,   // The card stays busy after the first block.
};
const char* const kFaultNames[] = {"refuses", "stores nothing of", "stalls at"};

struct Card {
  // Mapped rather than allocated, so that a sector that nothing has written
  // takes no memory: each scenario runs in a copy of this process.
  std::span<std::uint8_t> bytes;
  bool present = true;
  Fault fault = Fault::kRefuse;
  unsigned faultAfter = kForever;     // How many more writes succeed before the first that fails.
  unsigned faults = 0;                // How many fail then.
  unsigned failed = 0;                // How many have.
  bool failRead = false;              // The next read fails.
  std::int64_t busyUs = 0;            // How long each block of a write that succeeds takes.
  std::int64_t stallUs = 60'000'000;  // How long it is busy after a write at which it stalls.
  std::int64_t busyUntil = 0;
  bool writing = false;      // It waits for the rest of a write, and does nothing else until it is told to stop.
  std::uint32_t status = 0;  // What it reports when asked, once.
  int device = 0;            // The driver's device for it, or 0.
  int serial = 1;
};
Card card;
std::int64_t now = 0;  // In microseconds.
bool sharedBus = false;

bool Busy() { return now < card.busyUntil; }

esp_err_t Write(const sdmmc_command_t& command, std::int64_t limitUs) {
  const std::size_t offset = std::size_t{command.arg} * kSector;
  const std::size_t blocks = command.datalen / kSector;
  CHECK(offset + command.datalen <= card.bytes.size());
  std::size_t stored = blocks;
  esp_err_t result = ESP_OK;
  if (card.faultAfter > 0) {
    --card.faultAfter;
    CHECK(card.busyUs < limitUs);
    now += card.busyUs * static_cast<std::int64_t>(blocks);
  } else if (card.faults > 0) {
    --card.faults;
    ++card.failed;
    card.writing = blocks > 1 && card.fault != Fault::kStatus;
    if (card.fault == Fault::kRefuse) {
      stored = blocks / 2;
      card.status = 0x0400;
      result = ESP_FAIL;
    } else if (card.fault == Fault::kStatus) {
      stored = 0;
      card.status = 0x2000;
    } else {
      stored = 1;
      card.busyUntil = now + card.stallUs;
      now += limitUs;
      result = ESP_ERR_TIMEOUT;
    }
  }
  std::memcpy(card.bytes.data() + offset, command.data, stored * kSector);
  return result;
}

}  // namespace

extern "C" {

// As ESP-IDF's driver does it, with the answers of a card on an SPI bus.
esp_err_t sdspi_host_do_transaction(int slot, sdmmc_command_t* command) {
  CHECK(slot == card.device && slot != 0);
  const std::int64_t limitUs = std::int64_t{command->timeout_ms} * 1000;
  now += 100;
  if (!card.present) {
    return ESP_ERR_TIMEOUT;
  }
  if (Busy()) {
    now = std::min(card.busyUntil, now + 40'000);  // The driver waits this long, and then sends the command anyway.
  }
  if (Busy()) {  // The card ignores the command, and holds its data line low.
    command->response[0] = 0;
    if (command->opcode == MMC_STOP_TRANSMISSION || command->opcode == MMC_READ_BLOCK_SINGLE ||
        command->opcode == MMC_READ_BLOCK_MULTIPLE || command->opcode == SD_APP_SEND_NUM_WR_BLOCKS) {
      const bool ends = command->opcode == MMC_STOP_TRANSMISSION && card.busyUntil <= now + limitUs;
      now = ends ? card.busyUntil : now + limitUs;
      return ends ? ESP_OK : ESP_ERR_TIMEOUT;
    }
    return command->opcode == MMC_SEND_STATUS || command->opcode == MMC_APP_CMD ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
  }
  switch (command->opcode) {
    case MMC_STOP_TRANSMISSION: {
      const bool stopped = std::exchange(card.writing, false);
      return stopped ? ESP_OK : ESP_ERR_NOT_SUPPORTED;
    }
    case MMC_SEND_STATUS:
      command->response[0] = std::exchange(card.status, 0U);
      return ESP_OK;
    case MMC_APP_CMD:
      return ESP_OK;
    case SD_APP_SEND_NUM_WR_BLOCKS:
      std::memset(command->data, 0, command->datalen);
      return ESP_OK;
    case MMC_READ_BLOCK_SINGLE:
    case MMC_READ_BLOCK_MULTIPLE:
      if (card.writing) {
        now += limitUs;
        return ESP_ERR_TIMEOUT;
      }
      if (std::exchange(card.failRead, false)) {
        return ESP_ERR_INVALID_RESPONSE;
      }
      CHECK((std::size_t{command->arg} * kSector) + command->datalen <= card.bytes.size());
      std::memcpy(command->data, card.bytes.data() + (std::size_t{command->arg} * kSector), command->datalen);
      return ESP_OK;
    case MMC_WRITE_BLOCK_SINGLE:
    case MMC_WRITE_BLOCK_MULTIPLE:
      return card.writing ? ESP_ERR_NOT_SUPPORTED : Write(*command, limitUs);
    default:
      Fail("a command that the driver sends", __LINE__);
  }
}

esp_err_t sdmmc_card_init(const sdmmc_host_t* host, sdmmc_card_t* out) {
  // Its first command resets the card, and a reset may destroy what a busy
  // card is writing.
  CHECK(!Busy());
  now += 60'000;
  if (!card.present || card.writing) {
    return ESP_ERR_TIMEOUT;
  }
  *out = {};
  out->host = *host;
  out->ocr = SD_OCR_SDHC_CAP;
  out->csd.capacity = static_cast<int>(card.bytes.size() / kSector);
  out->csd.sector_size = kSector;
  out->cid.serial = card.serial;
  out->is_mem = 1;
  return ESP_OK;
}

esp_err_t sdspi_host_init(void) { return ESP_OK; }
esp_err_t sdspi_host_init_device(const sdspi_device_config_t* config, sdspi_dev_handle_t* handle) {
  static int devices = 0;
  CHECK(card.device == 0 && config->gpio_cs == GPIO_NUM_13);
  card.device = ++devices;
  *handle = card.device;
  return ESP_OK;
}
esp_err_t sdspi_host_remove_device(sdspi_dev_handle_t handle) {
  CHECK(handle == card.device);
  card.device = 0;
  return ESP_OK;
}
esp_err_t sdspi_host_set_card_clk(sdspi_dev_handle_t, uint32_t) { return ESP_OK; }
esp_err_t sdspi_host_get_real_freq(sdspi_dev_handle_t, int*) { return ESP_OK; }
esp_err_t sdspi_host_io_int_enable(sdspi_dev_handle_t) { return ESP_OK; }
esp_err_t sdspi_host_io_int_wait(sdspi_dev_handle_t, uint32_t) { return ESP_OK; }
bool sdspi_host_check_buffer_alignment(int, const void* bytes, size_t size) {
  return reinterpret_cast<std::uintptr_t>(bytes) % 4 == 0 && size % 4 == 0;
}

esp_err_t gpio_set_level(gpio_num_t, uint32_t) { return ESP_OK; }
esp_err_t gpio_set_direction(gpio_num_t, gpio_mode_t) { return ESP_OK; }
esp_err_t spi_bus_add_device(spi_host_device_t, const spi_device_interface_config_t*, spi_device_handle_t*) {
  return ESP_OK;
}
esp_err_t spi_bus_remove_device(spi_device_handle_t) { return ESP_OK; }
esp_err_t spi_device_acquire_bus(spi_device_handle_t, TickType_t) { return ESP_OK; }
void spi_device_release_bus(spi_device_handle_t) {}
esp_err_t spi_device_polling_transmit(spi_device_handle_t, spi_transaction_t* transfer) {
  // StopTransfer() sends its command to stop as bytes of its own.
  if (transfer->length == 48 && !Busy()) {
    card.writing = false;
  }
  return ESP_OK;
}

int esp_rom_printf(const char*, ...) { return 0; }
void vTaskDelay(TickType_t ticks) { now += std::int64_t{ticks} * 1000; }
int64_t esp_timer_get_time(void) { return ++now; }
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t* memory) {
  *memory = {};
  return memory;
}
BaseType_t xSemaphoreTake(SemaphoreHandle_t mutex, TickType_t) {
  CHECK(!mutex->taken);  // One task runs here, which would wait for itself.
  mutex->taken = true;
  return pdTRUE;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t mutex) {
  CHECK(mutex->taken);
  mutex->taken = false;
  return pdTRUE;
}
void* heap_caps_malloc(size_t bytes, uint32_t) { return std::malloc(bytes); }
void heap_caps_free(void* block) { std::free(block); }
size_t heap_caps_get_allocated_size(void*) { return kSector; }

// What the SD commands take from the rest of ESP-IDF's SD driver, all of it
// for starting a card, erasing one, or one that is not on an SPI bus.
void sdmmc_flip_byte_order(uint32_t*, size_t) { Fail(__func__, __LINE__); }
esp_err_t sdmmc_decode_cid(sdmmc_response_t, sdmmc_cid_t*) { Fail(__func__, __LINE__); }
esp_err_t sdmmc_decode_csd(sdmmc_response_t, sdmmc_csd_t*) { Fail(__func__, __LINE__); }
esp_err_t sdmmc_mmc_decode_csd(sdmmc_response_t, sdmmc_csd_t*) { Fail(__func__, __LINE__); }
esp_err_t sdmmc_decode_scr(uint32_t*, sdmmc_scr_t*) { Fail(__func__, __LINE__); }
uint32_t sdmmc_get_erase_timeout_ms(const sdmmc_card_t*, int, size_t) { Fail(__func__, __LINE__); }
esp_err_t sdmmc_wait_for_idle(sdmmc_card_t*, uint32_t) { Fail(__func__, __LINE__); }

// What FatFS takes from ESP-IDF's port of it.
StaticSemaphore_t volumes[FF_VOLUMES + 1];
int ff_mutex_create(int volume) { return xSemaphoreCreateMutexStatic(&volumes[volume]) != nullptr; }
void ff_mutex_delete(int volume) { CHECK(!volumes[volume].taken); }
int ff_mutex_take(int volume) { return xSemaphoreTake(&volumes[volume], FF_FS_TIMEOUT); }
void ff_mutex_give(int volume) { (void)xSemaphoreGive(&volumes[volume]); }
void* ff_memalloc(size_t bytes) { return std::malloc(bytes); }
void ff_memfree(void* block) { std::free(block); }

}  // extern "C"

bool bn::hw::StartCardBus(CardBus& bus) noexcept {
  bus = CardBus{.host = SPI2_HOST, .select = GPIO_NUM_13, .panelSelect = sharedBus ? GPIO_NUM_0 : GPIO_NUM_NC};
  return true;
}

namespace {

// ---- What the tests do with it ----

Storage& Files() { return bn::hw::SystemStorage(); }

Bytes Pattern(std::size_t size, unsigned seed) {
  Bytes bytes(size);
  for (std::size_t i = 0; i < size; ++i) {
    bytes[i] = static_cast<std::uint8_t>((i * 7) + (i >> 8U) + seed);
  }
  return bytes;
}

// Opens a file and returns the status of that: `file` receives the handle, or
// kNoFile. The checks below compare statuses, kOk among them.
StorageStatus OpenFile(std::string_view path, OpenMode mode, FileHandle& file) {
  const std::expected<FileHandle, StorageStatus> opened = Files().Open(path, mode);
  file = opened.value_or(bn::core::kNoFile);
  return opened ? StorageStatus::kOk : opened.error();
}

StorageStatus Put(const char* path, const Bytes& bytes) {
  FileHandle file = bn::core::kNoFile;
  StorageStatus status = OpenFile(path, OpenMode::kCreate, file);
  if (status != StorageStatus::kOk) {
    return status;
  }
  status = Files().WriteAt(file, 0, bytes);
  if (status == StorageStatus::kOk) {
    status = Files().Sync(file);
  }
  Files().Close(file);
  return status;
}

std::optional<Bytes> Get(const char* path) {
  FileHandle file = bn::core::kNoFile;
  if (OpenFile(path, OpenMode::kRead, file) != StorageStatus::kOk) {
    return std::nullopt;
  }
  const std::expected<std::uint32_t, StorageStatus> sized = Files().Size(file);
  CHECK(sized.has_value());
  const std::uint32_t size = *sized;
  Bytes bytes(size);
  const std::expected<std::size_t, StorageStatus> read = Files().ReadAt(file, 0, bytes);
  Files().Close(file);
  return read == size ? std::optional(bytes) : std::nullopt;
}

// Whether `path` holds at least the bytes that a sync reported as written.
bool Holds(const char* path, const Bytes& synced) {
  const std::optional<Bytes> found = Get(path);
  return found && found->size() >= synced.size() && std::equal(synced.begin(), synced.end(), found->begin());
}

void Format(std::size_t sectors, BYTE kind) {
  static const ff_diskio_impl_t kMemory = {
      .init = [](BYTE) -> DSTATUS { return 0; },
      .status = [](BYTE) -> DSTATUS { return 0; },
      .read = [](BYTE, BYTE* to, std::uint32_t sector, UINT count) -> DRESULT {
        std::memcpy(to, card.bytes.data() + (sector * kSector), count * kSector);
        return RES_OK;
      },
      .write = [](BYTE, const BYTE* from, std::uint32_t sector, UINT count) -> DRESULT {
        std::memcpy(card.bytes.data() + (sector * kSector), from, count * kSector);
        return RES_OK;
      },
      .ioctl = [](BYTE, BYTE command, void* answer) -> DRESULT {
        if (command == GET_SECTOR_COUNT) {
          *static_cast<DWORD*>(answer) = static_cast<DWORD>(card.bytes.size() / kSector);
        }
        return command == GET_BLOCK_SIZE ? RES_ERROR : RES_OK;
      }};
  const std::size_t size = sectors * kSector;
  void* mapped = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
  CHECK(mapped != MAP_FAILED);
  card.bytes = {static_cast<std::uint8_t*>(mapped), size};
  ff_diskio_register(0, &kMemory);
  const MKFS_PARM how = {.fmt = kind, .n_fat = 2, .align = 1, .n_root = 0, .au_size = kSector};
  std::array<BYTE, 4096> work{};
  CHECK(f_mkfs("0:", &how, work.data(), work.size()) == FR_OK);
  ff_diskio_unregister(0);
}

constexpr std::uint32_t kSyncedBytes = 10'000;
const Bytes kSynced = Pattern(kSyncedBytes, 1);

void FailWrites(Fault fault, unsigned after, unsigned times) {
  card.fault = fault;
  card.faultAfter = after;
  card.faults = times;
  card.failed = 0;
}

void Begin() {
  CHECK(Files().Start() == StorageStatus::kOk);
  CHECK(Files().MakeDirectory("/d") == StorageStatus::kOk);
  CHECK(Put("/d/synced", kSynced) == StorageStatus::kOk);
}

// ---- The tests ----

void EndsAStalledWriteWellInsideTheWatchdogsTime(std::size_t size) {
  Begin();
  FileHandle file = bn::core::kNoFile;
  CHECK(OpenFile("/d/new", OpenMode::kCreate, file) == StorageStatus::kOk);
  CHECK(Files().Sync(file) == StorageStatus::kOk);
  FailWrites(Fault::kStall, 0, 1);
  const std::int64_t began = now;
  CHECK(Files().WriteAt(file, 0, Pattern(size, 2)) == StorageStatus::kFailed);
  CHECK(now - began < kWatchdogUs / 2);
  // What the same turn may still do: none of it waits for the card twice.
  Files().Close(file);
  for (int tries = 0; tries < 8; ++tries) {
    CHECK(!Get("/d/synced"));
  }
  CHECK(now - began < kWatchdogUs / 2);
  // Asked again too early, and then once the card has finished.
  CHECK(Files().Start() != StorageStatus::kOk);
  now += card.stallUs;
  CHECK(Files().Start() == StorageStatus::kOk);
  CHECK(!Files().Blocked() && Get("/d/synced") == kSynced);
}

void UsesTheCardAgainOnceItHasFinishedALateWrite() {
  Begin();
  FailWrites(Fault::kStall, 0, 1);
  card.stallUs = 1'500'000;
  CHECK(Put("/d/new", Pattern(4096, 2)) == StorageStatus::kFailed);
  CHECK(Get("/d/synced") == kSynced);
}

void WaitsForTheSlowestWriteThatACardMayTake() {
  card.busyUs = 500'000;
  Begin();
  CHECK(Get("/d/synced") == kSynced);
}

void ReadsACardThatRefusesEveryWrite(Fault fault, std::size_t size) {
  Begin();
  FileHandle book = bn::core::kNoFile;
  CHECK(OpenFile("/d/synced", OpenMode::kUpdate, book) == StorageStatus::kOk);
  CHECK(Files().WriteAt(book, kSyncedBytes, Pattern(100, 3)) == StorageStatus::kOk);
  FailWrites(fault, 0, kForever);
  const Bytes more = Pattern(size, 4);
  StorageStatus status = Files().WriteAt(book, kSyncedBytes + 100, more);
  if (status == StorageStatus::kOk) {
    status = Files().Sync(book);
  }
  CHECK(status == StorageStatus::kFailed);
  CHECK(Files().Sync(book) == StorageStatus::kFailed);
  Files().Close(book);
  // More often than FatFS has places for open files.
  for (int tries = 0; tries < 10; ++tries) {
    CHECK(Holds("/d/synced", kSynced));
    CHECK(OpenFile("/d/synced", OpenMode::kUpdate, book) == StorageStatus::kOk);
    CHECK(Files().WriteAt(book, 0, more) == StorageStatus::kFailed || Files().Sync(book) == StorageStatus::kFailed);
    Files().Close(book);
  }
  CHECK(!Files().Blocked());
}

// Without a fault it is the read of the file's directory that fails.
void OpensAFileAgainThatCloseCouldNotWrite(std::optional<Fault> fault) {
  Begin();
  // More often than FatFS has places for open files.
  for (int tries = 0; tries < 10; ++tries) {
    FileHandle file = bn::core::kNoFile;
    CHECK(OpenFile("/d/synced", OpenMode::kUpdate, file) == StorageStatus::kOk);
    CHECK(Files().WriteAt(file, kSyncedBytes, Pattern(100, 3)) == StorageStatus::kOk);
    if (fault) {
      FailWrites(*fault, 0, 1);
    } else {
      card.failRead = true;
    }
    Files().Close(file);
    CHECK(!card.failRead && (!fault || card.failed == 1));
    CHECK(Holds("/d/synced", kSynced));
  }
}

void ReportsTheUnsyncedDataOfAnotherFileAsLost() {
  Begin();
  CHECK(Put("/d/place", Pattern(kSector, 5)) == StorageStatus::kOk);
  FileHandle place = bn::core::kNoFile;
  CHECK(OpenFile("/d/place", OpenMode::kUpdate, place) == StorageStatus::kOk);
  CHECK(Files().WriteAt(place, 10, Pattern(20, 6)) == StorageStatus::kOk);
  FailWrites(Fault::kRefuse, 0, 1);
  CHECK(Put("/d/other", Pattern(4096, 7)) == StorageStatus::kFailed);
  CHECK(Files().Size(place) == std::unexpected(StorageStatus::kFailed));
  CHECK(Files().Sync(place) == StorageStatus::kFailed);
  CHECK(Get("/d/synced") == kSynced);
  CHECK(Files().Sync(place) == StorageStatus::kFailed);
  Files().Close(place);
  CHECK(Get("/d/place") == Pattern(kSector, 5));
}

bool Reads(FileHandle file, std::uint32_t offset, std::size_t size, const Bytes& whole) {
  Bytes bytes(size);
  return Files().ReadAt(file, offset, bytes) == size && std::equal(bytes.begin(), bytes.end(), whole.begin() + offset);
}

FileHandle Opened(const char* path, OpenMode mode) {
  FileHandle file = bn::core::kNoFile;
  CHECK(OpenFile(path, mode, file) == StorageStatus::kOk);
  return file;
}

// A book in enough clusters for a map, with a file of its own between its
// halves, so that it lies in two fragments.
Bytes PutFragmented() {
  const Bytes book = Pattern(200'000, 11);
  const FileHandle file = Opened("/d/book", OpenMode::kCreate);
  CHECK(Files().WriteAt(file, 0, std::span<const std::uint8_t>(book).first(100'000)) == StorageStatus::kOk);
  CHECK(Files().Sync(file) == StorageStatus::kOk);
  CHECK(Put("/d/between", Pattern(3000, 12)) == StorageStatus::kOk);
  CHECK(Files().WriteAt(file, 100'000, std::span<const std::uint8_t>(book).subspan(100'000)) == StorageStatus::kOk);
  CHECK(Files().Sync(file) == StorageStatus::kOk);
  Files().Close(file);
  return book;
}

void GoesOnWithEveryFileThatHasNothingUnsynced(Fault fault, unsigned times) {
  Begin();
  const Bytes book = PutFragmented();
  CHECK(Put("/d/dirty", kSynced) == StorageStatus::kOk);
  Bytes grown = kSynced;
  CHECK(Put("/d/clean", grown) == StorageStatus::kOk);
  // More often than FatFS has places for open files.
  for (int tries = 0; tries < 10; ++tries) {
    const FileHandle one = Opened("/d/book", OpenMode::kRead);
    const FileHandle two = Opened("/d/book", OpenMode::kRead);
    const FileHandle gone = Opened("/d/book", OpenMode::kRead);
    const FileHandle small = Opened("/d/synced", OpenMode::kRead);
    const FileHandle clean = Opened("/d/clean", OpenMode::kUpdate);
    const FileHandle dirty = Opened("/d/dirty", OpenMode::kUpdate);
    const FileHandle created = Opened("/d/created", OpenMode::kCreate);
    const auto end = static_cast<std::uint32_t>(grown.size());
    const Bytes more = Pattern(100, 20U + static_cast<unsigned>(tries));
    CHECK(Files().WriteAt(clean, end, more) == StorageStatus::kOk && Files().Sync(clean) == StorageStatus::kOk);
    grown.insert(grown.end(), more.begin(), more.end());
    CHECK(Files().WriteAt(dirty, 0, more) == StorageStatus::kOk);
    CHECK(Reads(one, 150'100, 300, book) && Reads(small, 5'000, 700, kSynced));
    FailWrites(fault, 0, times);
    CHECK(Put("/d/other", Pattern(4096, 7)) == StorageStatus::kFailed);
    CHECK(card.failed > 0);
    // One reader is closed before the card is mounted again.
    Files().Close(gone);
    // No call names a path before these.
    CHECK(Reads(one, 150'400, 5'000, book));
    CHECK(Reads(two, 99'000, 3'000, book) && Reads(small, 5'700, 1'000, kSynced));
    CHECK(Reads(clean, 0, grown.size(), grown));
    // Only the files that the card may not hold all of have failed.
    CHECK(Files().Sync(dirty) == StorageStatus::kFailed && !Reads(dirty, 0, 10, kSynced));
    CHECK(Files().Sync(created) == StorageStatus::kFailed);
    Files().Close(dirty);
    Files().Close(created);
    FailWrites(fault, 0, 0);
    if (times == 1) {
      CHECK(Files().WriteAt(clean, static_cast<std::uint32_t>(grown.size()), more) == StorageStatus::kOk);
      CHECK(Files().Sync(clean) == StorageStatus::kOk);
      grown.insert(grown.end(), more.begin(), more.end());
    }
    // A file that went on is still open to FatFS too.
    FileHandle writer = bn::core::kNoFile;
    CHECK(OpenFile("/d/book", OpenMode::kUpdate, writer) == StorageStatus::kFailed);
    CHECK(OpenFile("/d/clean", OpenMode::kRead, writer) == StorageStatus::kFailed);
    CHECK(Files().Remove("/d/clean") == StorageStatus::kFailed);
    Files().Close(one);
    CHECK(OpenFile("/d/book", OpenMode::kUpdate, writer) == StorageStatus::kFailed);
    Files().Close(two);
    Files().Close(Opened("/d/book", OpenMode::kUpdate));
    Files().Close(small);
    Files().Close(clean);
    CHECK(Get("/d/clean") == grown && Get("/d/synced") == kSynced && Get("/d/book") == book);
    CHECK(Put("/d/dirty", kSynced) == StorageStatus::kOk);
  }
}

void GoesOnAfterOneFailedRead() {
  Begin();
  const Bytes book = PutFragmented();
  const FileHandle file = Opened("/d/book", OpenMode::kRead);
  for (const std::uint32_t offset : {0U, 700U, 99'900U, 180'000U}) {
    CHECK(Reads(file, 50'000, 100, book));
    card.failRead = true;
    CHECK(!Reads(file, offset, 2'000, book) && !card.failRead);
    CHECK(Reads(file, offset, 2'000, book));
  }
  Files().Close(file);
}

// The card accepts every write here: it is a read that the write needs that
// fails.
void FinishesAFileWhoseWriteAReadErrorFailed() {
  Begin();
  const FileHandle file = Opened("/d/synced", OpenMode::kUpdate);
  CHECK(Put("/d/other", Pattern(4096, 7)) == StorageStatus::kOk);  // FatFS's buffer holds another file's sector.
  card.failRead = true;
  CHECK(Files().WriteAt(file, kSyncedBytes, Pattern(3000, 8)) == StorageStatus::kFailed && !card.failRead);
  const auto finished = [file] {
    for (int tries = 0; tries < 2; ++tries) {
      CHECK(!Reads(file, 0, 100, kSynced));
      CHECK(Files().WriteAt(file, kSyncedBytes, Pattern(10, 9)) == StorageStatus::kFailed);
    }
  };
  finished();
  // Nor does it go on once the card has been mounted again.
  static_cast<void>(Files().Sync(file));
  FailWrites(Fault::kRefuse, 0, 1);
  CHECK(Put("/d/other", Pattern(4096, 7)) == StorageStatus::kFailed);
  CHECK(Get("/d/other").has_value());
  finished();
  Files().Close(file);
  CHECK(Get("/d/synced") == kSynced);
}

void DoesNotGoOnWithAnotherCard() {
  Begin();
  const FileHandle file = Opened("/d/synced", OpenMode::kRead);
  FailWrites(Fault::kRefuse, 0, 1);
  CHECK(Put("/d/other", Pattern(4096, 7)) == StorageStatus::kFailed);
  card.serial = 2;
  CHECK(!Reads(file, 0, 100, kSynced));
  CHECK(Get("/d/synced") == kSynced);
  CHECK(!Reads(file, 0, 100, kSynced));
  Files().Close(file);
}

void LooksForAnotherCardOnceTheCardIsGone() {
  Begin();
  FileHandle file = bn::core::kNoFile;
  CHECK(OpenFile("/d/new", OpenMode::kCreate, file) == StorageStatus::kOk);
  card.present = false;
  CHECK(Files().WriteAt(file, 0, Pattern(4096, 2)) == StorageStatus::kFailed);
  Files().Close(file);
  CHECK(OpenFile("/d/synced", OpenMode::kRead, file) == StorageStatus::kAbsent);
  CHECK(Files().Start() == StorageStatus::kAbsent);
  card.present = true;
  CHECK(Files().Start() == StorageStatus::kOk);
  CHECK(Get("/d/synced") == kSynced);
}

void ReportsAFullCardOnlyWhereItIsFull() {
  Begin();
  CHECK(Files().MakeDirectory("/e") == StorageStatus::kOk);
  CHECK(Put("/e/kept", kSynced) == StorageStatus::kOk);
  FileHandle file = bn::core::kNoFile;
  CHECK(OpenFile("/d/all", OpenMode::kCreate, file) == StorageStatus::kOk);
  const Bytes block = Pattern(4096, 8);
  StorageStatus status = StorageStatus::kOk;
  for (std::uint32_t offset = 0; status == StorageStatus::kOk; offset += 4096) {
    status = Files().WriteAt(file, offset, block);
  }
  CHECK(status == StorageStatus::kNoSpace);
  Files().Close(file);
  // One sector of the card is a folder's cluster, with room for 16 names.
  std::string name = "/d/n00";
  for (int i = 0; i < 16; ++i) {
    name.back() = static_cast<char>('A' + i);
    status = OpenFile(name, OpenMode::kCreate, file);
    if (status != StorageStatus::kOk) {
      break;
    }
    Files().Close(file);
  }
  CHECK(status == StorageStatus::kNoSpace);
  CHECK(Files().Rename("/e/kept", "/d/moved") == StorageStatus::kNoSpace);
  CHECK(Files().MakeDirectory("/f") == StorageStatus::kNoSpace);
  CHECK(Get("/e/kept") == kSynced);
  // FatFS answers these as it does a full card.
  CHECK(OpenFile("/e", OpenMode::kCreate, file) == StorageStatus::kFailed);
  CHECK(Files().Remove("/e") == StorageStatus::kFailed);
  CHECK(f_chmod("0:/e/kept", AM_RDO, AM_RDO) == FR_OK);
  CHECK(OpenFile("/e/kept", OpenMode::kCreate, file) == StorageStatus::kFailed);
  CHECK(OpenFile("/e/kept", OpenMode::kUpdate, file) == StorageStatus::kFailed);
  // Room again.
  CHECK(Files().Remove("/d/all") == StorageStatus::kOk);
  CHECK(Files().Rename("/e/kept", "/d/moved") == StorageStatus::kOk);
  CHECK(Files().MakeDirectory("/f") == StorageStatus::kOk);
}

// Makes a book's file as an importer does, and moves it, until a call fails.
// `synced` receives what storage reported as done: each file's path, with
// the bytes that it must hold at least.
StorageStatus Import(std::map<std::string, Bytes>& synced) {
  static const Bytes kBook = Pattern(20'000, 9);
  const std::string made = "/d/a long name.book";
  FileHandle file = bn::core::kNoFile;
  StorageStatus status = OpenFile(made, OpenMode::kCreate, file);
  if (status != StorageStatus::kOk) {
    return status;
  }
  std::uint32_t written = 0;
  for (const std::size_t size : {4096, 4096, 100, 5000, 700, 1024}) {
    status = Files().WriteAt(file, written, std::span<const std::uint8_t>(kBook).subspan(written, size));
    if (status == StorageStatus::kOk) {
      written += static_cast<std::uint32_t>(size);
      status = size < 4096 ? Files().Sync(file) : StorageStatus::kOk;
    }
    if (status != StorageStatus::kOk) {
      // A second try must not report what the first did not write.
      CHECK(Files().Sync(file) != StorageStatus::kOk);
      break;
    }
    if (size < 4096) {
      synced[made] = Bytes(kBook.begin(), kBook.begin() + written);
    }
  }
  Files().Close(file);
  if (status != StorageStatus::kOk) {
    return status;
  }
  if (status = Files().MakeDirectory("/new"); status != StorageStatus::kOk) {
    return status;
  }
  if (status = Files().Rename(made, "/new/b"); status == StorageStatus::kOk) {
    synced["/new/b"] = synced[made];
  }
  // A rename that failed may leave the file under either name.
  synced.erase(made);
  if (status != StorageStatus::kOk) {
    return status;
  }
  return Files().Remove("/d/old");
}

// Fails the writes of an import from one of them on, and then checks what the
// card holds. Returns false if the import wrote less than that.
bool KeepsWhatItReportedAsDone(Fault fault, unsigned after, unsigned times) {
  Begin();
  CHECK(Put("/d/old", kSynced) == StorageStatus::kOk);
  std::map<std::string, Bytes> synced = {{"/d/synced", kSynced}};
  FailWrites(fault, after, times);
  const StorageStatus status = Import(synced);
  CHECK(status == (card.failed > 0 ? StorageStatus::kFailed : StorageStatus::kOk));
  now += card.stallUs;
  if (fault == Fault::kStall) {
    CHECK(Files().Start() == StorageStatus::kOk);
  }
  for (const auto& [path, bytes] : synced) {
    CHECK(Holds(path.c_str(), bytes));
  }
  // The same from what is on the card alone, with nothing in memory.
  card.present = false;
  CHECK(Files().Start() == StorageStatus::kAbsent);
  card.present = true;
  CHECK(Files().Start() == StorageStatus::kOk);
  for (const auto& [path, bytes] : synced) {
    CHECK(Holds(path.c_str(), bytes));
  }
  CHECK(!Files().Blocked());
  return card.failed > 0;
}

// ---- Running them ----

unsigned scenarios = 0;
unsigned failures = 0;

// Runs a test in a process of its own, because the storage is one object
// that a program never takes down. Returns what the test returned, or true
// if it failed.
template <class Test>
bool Run(const std::string& what, Test test) {
  scenario = what + (sharedBus ? ", on the panel's bus" : ", on its own bus");
  ++scenarios;
  std::fflush(nullptr);
  const pid_t child = fork();
  if (child == 0) {
    std::_Exit(test() ? EXIT_SUCCESS : 2);
  }
  int ended = 0;
  if (child < 0 || waitpid(child, &ended, 0) != child) {
    Fail("the test's process ran", __LINE__);
  }
  if (WIFEXITED(ended) && WEXITSTATUS(ended) == 2) {
    return false;
  }
  if (!WIFEXITED(ended) || WEXITSTATUS(ended) != EXIT_SUCCESS) {
    ++failures;
  }
  return true;
}

void RunAll() {
  const auto always = [](auto test) {
    return [test] {
      test();
      return true;
    };
  };
  for (const std::size_t size : {std::size_t{100}, kSector, std::size_t{4096}}) {
    const std::string bytes = std::to_string(size) + " bytes";
    if (size >= kSector) {
      Run("a write of " + bytes + " that never ends",
          always([size] { EndsAStalledWriteWellInsideTheWatchdogsTime(size); }));
    }
    for (const Fault fault : {Fault::kRefuse, Fault::kStatus}) {
      Run(std::string("a card that ") + kFaultNames[static_cast<int>(fault)] + " every write, of " + bytes,
          always([fault, size] { ReadsACardThatRefusesEveryWrite(fault, size); }));
    }
  }
  for (const Fault fault : {Fault::kRefuse, Fault::kStatus}) {
    Run(std::string("a card that ") + kFaultNames[static_cast<int>(fault)] + " what is left of a file that is closed",
        always([fault] { OpensAFileAgainThatCloseCouldNotWrite(fault); }));
  }
  Run("a card that fails the read that closing a file needs",
      always([] { OpensAFileAgainThatCloseCouldNotWrite(std::nullopt); }));
  Run("a card that finishes a write too late", always(UsesTheCardAgainOnceItHasFinishedALateWrite));
  Run("a slow card", always(WaitsForTheSlowestWriteThatACardMayTake));
  Run("another file's data", always(ReportsTheUnsyncedDataOfAnotherFileAsLost));
  Run("a card taken out", always(LooksForAnotherCardOnceTheCardIsGone));
  for (const Fault fault : {Fault::kRefuse, Fault::kStatus}) {
    for (const unsigned times : {1U, kForever}) {
      Run(std::string("files that go on, a card that ") + kFaultNames[static_cast<int>(fault)] +
              (times > 1 ? " every write" : " one write"),
          always([fault, times] { GoesOnWithEveryFileThatHasNothingUnsynced(fault, times); }));
    }
  }
  Run("one failed read", always(GoesOnAfterOneFailedRead));
  Run("a write that a read error fails", always(FinishesAFileWhoseWriteAReadErrorFailed));
  Run("another card", always(DoesNotGoOnWithAnotherCard));
  for (const Fault fault : {Fault::kRefuse, Fault::kStatus, Fault::kStall}) {
    for (const unsigned times : {1U, kForever}) {
      if (fault == Fault::kStall && times > 1) {
        continue;  // A card that is busy accepts nothing that it could stall at again.
      }
      unsigned after = 0;
      const auto fails = [&] {
        return Run(std::string("a card that ") + kFaultNames[static_cast<int>(fault)] +
                       (times > 1 ? " every" : " one") + " write after " + std::to_string(after),
                   [&] { return KeepsWhatItReportedAsDone(fault, after, times); });
      };
      while (after < 200 && fails()) {
        ++after;
      }
    }
  }
}

}  // namespace

int main() {
  for (const bool shared : {false, true}) {
    sharedBus = shared;
    // The smallest FAT16, whose top folder has a fixed size.
    Format(4400, FM_FAT | FM_SFD);
    Run("a full card", [] {
      ReportsAFullCardOnlyWhereItIsFull();
      return true;
    });
    RunAll();
    // The smallest FAT32, which also keeps a count of its free clusters.
    Format(67'000, FM_FAT32 | FM_SFD);
    RunAll();
  }
  if (failures > 0) {
    std::fprintf(stderr, "card storage: %u of %u scenarios failed\n", failures, scenarios);
    return 1;
  }
  std::printf("The card's driver passed %u scenarios.\n", scenarios);
  return 0;
}
