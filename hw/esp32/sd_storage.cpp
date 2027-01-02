#include <diskio_impl.h>
#include <diskio_sdmmc.h>
#include <driver/gpio.h>
#include <driver/sdspi_host.h>
#include <driver/spi_master.h>
#include <esp_err.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <ff.h>
#include <freertos/FreeRTOS.h>
#include <sd_protocol_defs.h>
#include <sdmmc_cmd.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <memory>
#include <new>
#include <span>
#include <string_view>
#include <utility>

#include "core/metrics.h"
#include "core/storage.h"
#include "core/trace.h"
#include "esp32/card_bus.h"
#include "esp32/card_compatibility.h"
#include "esp32/card_writes.h"
#include "esp32/mutex.h"
#include "hw/platform.h"
#include "hw/trace_ids.h"

// The SD card's storage (docs/storage.md), through ESP-IDF's SD driver and
// FatFS. This code calls FatFS directly, and not the C library's file
// functions.
//
// It supports only FAT file systems, which cards of up to 32 GB have when new.
// Larger cards have exFAT, which ESP-IDF's build of FatFS does not support, so
// this code reports that they have no usable file system.

// Makes an open file usable again after a new mount of its volume, with its
// position at the start of the file. The project's patch adds this function to
// FatFS (app/firmware/fatfs.patch).
// NOLINTNEXTLINE(readability-identifier-naming): named as FatFS names its functions.
extern "C" FRESULT f_resume(FIL* file, FATFS* fileSystem);

namespace bn::hw {

namespace {

using core::StorageStatus;

// CONFIG_FATFS_FS_LOCK, the number of open files and open directories that
// FatFS has room for, must have the same value.
constexpr std::size_t kMaxOpenFiles = core::Storage::kMaxOpen;

// FatFS's map of a file (MakeMap(), below) needs two numbers for each fragment
// of the file, plus two more. This size has room for 63 fragments, in half a
// kilobyte.
constexpr std::size_t kMapItems = 128;

// The number of open files that can have a map at once. It is less than the
// number of files that can be open, because only a book needs a map: a large
// file that the firmware reads at many positions. The other open files are
// small, or open for writing.
constexpr std::size_t kMaxMapped = 4;

// A file gets a map if its chain has more clusters than this, the number in one
// sector of a FAT32 card's table. To follow a shorter chain, FatFS reads the
// table about once, and a map would cost that same read at every opening.
constexpr std::uint32_t kMapFromClusters = 128;

// The size of a card's sector, the unit of every read and write.
constexpr std::size_t kSectorBytes = 512;

#if BN_TRACE_LEVEL >= 3
// Records a span for each write command. The spans of file writes do not
// include the sectors that FatFS writes for its tables and directories, and the
// driver splits transfers.
esp_err_t TraceTransaction(sdspi_dev_handle_t device, sdmmc_command_t* command) {
  if (command->opcode == MMC_WRITE_BLOCK_SINGLE || command->opcode == MMC_WRITE_BLOCK_MULTIPLE) {
    BN_TRACE_SCOPE_ARG(kSpanSdWriteBlocks, static_cast<std::uint32_t>(command->datalen / kSectorBytes));
    return sdspi_host_do_transaction(device, command);
  }
  return sdspi_host_do_transaction(device, command);
}
#endif

bool IsRead(const sdmmc_command_t& command) noexcept {
  return command.opcode == MMC_READ_BLOCK_SINGLE || command.opcode == MMC_READ_BLOCK_MULTIPLE;
}

// Both gates stop commands where the driver sends them to the card, so that
// even a retry by FatFS, or the closing of a file with unwritten data, cannot
// write.
constinit WriteGate writeGate;
constinit CardGuard cardGuard;

// Sends a command to the card. Every command that the driver sends passes
// through this function, on every board.
esp_err_t CardTransaction(sdspi_dev_handle_t device, sdmmc_command_t* command) {
  if (writeGate.Closed()) {
    return ESP_ERR_INVALID_STATE;
  }
#if BN_TRACE_LEVEL >= 3
  const esp_err_t result = TraceTransaction(device, command);
#else
  const esp_err_t result = sdspi_host_do_transaction(device, command);
#endif
  if (command->opcode == MMC_WRITE_BLOCK_SINGLE || command->opcode == MMC_WRITE_BLOCK_MULTIPLE) {
    writeGate.WriteEnded(result == ESP_OK);
  } else if (IsRead(*command)) {
    writeGate.ReadEnded();
  } else if (command->opcode == MMC_SEND_STATUS) {
    writeGate.StatusRead(result == ESP_OK && SD_SPI_R2(command->response) == 0);
  }
  return result;
}

// Sends a command on a bus that the card shares with the panel.
esp_err_t GuardedTransaction(sdspi_dev_handle_t device, sdmmc_command_t* command) {
  if (cardGuard.Blocked()) {
    return ESP_ERR_INVALID_STATE;
  }
  const esp_err_t result = CardTransaction(device, command);
  if (IsRead(*command)) {
    cardGuard.ReadResult(result == ESP_ERR_TIMEOUT || result == ESP_ERR_INVALID_CRC);
  } else if (command->opcode == MMC_SEND_STATUS) {
    // ESP-IDF requests the status even after a failed read.
    cardGuard.StatusResult(result == ESP_OK);
    if (cardGuard.Blocked()) {
      BN_TRACE_INSTANT(kInstantSdBlocked, 1U);
    }
  }
  return result;
}

// Returns the number of bytes that the card's driver copies through a temporary
// heap block when it transfers `size` bytes at `offset` in a file to or from
// `memory`.
//
// FatFS copies the partial sector at either end through its own buffer, and
// passes the driver the whole sectors between them. The driver transfers those
// directly only if they begin at a multiple of four in the caller's memory. So
// a transfer that begins at a sector boundary, with memory that begins at a
// multiple of four, needs no copy.
std::uint32_t CopiedByTheDriver(std::uint32_t offset, std::size_t size, const void* memory) noexcept {
  const std::size_t before = (kSectorBytes - (offset % kSectorBytes)) % kSectorBytes;
  if (size < before + kSectorBytes) {
    return 0;  // The transfer contains no whole sector.
  }
  if ((reinterpret_cast<std::uintptr_t>(memory) + before) % 4 == 0) {
    return 0;
  }
  return static_cast<std::uint32_t>(((size - before) / kSectorBytes) * kSectorBytes);
}

// The files that got a map.
core::Counter sdMaps{"sd_maps"};
// The reads and writes that the driver copied through a heap block, and the
// bytes of the last such copy (CopiedByTheDriver()). The gauge also keeps the
// largest.
core::Counter sdReadsCopied{"sd_reads_copied"};
core::Counter sdWritesCopied{"sd_writes_copied"};
core::Gauge sdCopiedBytes{"sd_copied_bytes"};
// The files that got no map because they have too many fragments.
core::Counter sdMapsRefused{"sd_maps_refused"};
// The files that got no map because every map was in use.
core::Counter sdMapsNoneFree{"sd_maps_none_free"};
// The number of items that the last file's map needed. The largest value is the
// kMapItems that would be enough for every file.
core::Gauge sdMapItems{"sd_map_items"};
// The size of the card's clusters.
core::Gauge sdClusterBytes{"sd_cluster_bytes"};
// The card's clock rate, in kHz, as the driver set it.
core::Gauge sdClockKhz{"sd_clock_khz"};

// Returns the byte as a character, or a question mark if it is not printable.
char Printable(int byte) noexcept { return byte >= 0x20 && byte < 0x7F ? static_cast<char>(byte) : '?'; }

// Logs the card's size and the contents of its identification register (CID) to
// the console. A capture then shows which card a run used. Two cards of the
// same model differ only in their serial numbers.
void SayCard(const sdmmc_card_t& card, std::uint64_t bytes) noexcept {
  const sdmmc_cid_t& id = card.cid;
  std::array<char, sizeof(id.name) + 1> name{};
  for (std::size_t i = 0; i < sizeof(id.name) && id.name[i] != '\0'; ++i) {
    name[i] = Printable(id.name[i]);
  }
  const auto oem = static_cast<unsigned>(id.oem_id);
  const std::array<char, 3> oemLetters = {Printable(static_cast<int>((oem >> 8U) & 0xFFU)),
                                          Printable(static_cast<int>(oem & 0xFFU)), '\0'};
  const auto revision = static_cast<unsigned>(id.revision);
  const auto made = static_cast<unsigned>(id.date);
  esp_rom_printf("SD card: maker 0x%02X \"%s\", product \"%s\" revision %u.%u, serial %08X, made %u-%02u; %u MB\n",
                 static_cast<unsigned>(id.mfg_id) & 0xFFU, oemLetters.data(), name.data(), (revision >> 4U) & 0xFU,
                 revision & 0xFU, static_cast<unsigned>(id.serial), 2000U + ((made >> 4U) & 0xFFU), made & 0xFU,
                 static_cast<unsigned>(bytes >> 20U));
}

// A card keeps its power through a reset of the processor. If the reset
// interrupted a transfer, the card ignores the command that starts its
// initialization (CMD0). It ignores CMD0 until someone removes the card, or
// until the card receives the command that stops a transfer. So if the first
// start fails within this time, the firmware sends that command and starts the
// card once more. If the first start took longer to fail, the firmware does not
// repeat it, because the two starts together could exceed the watchdog's
// timeout.
constexpr std::int64_t kRestartWithinUs = 500'000;

// The number of 0xFF bytes that the firmware sends to the selected card before
// the stop command, so that the card can send the rest of its data.
constexpr std::size_t kStopClockBytes = 640;

// Sends the card on `host` the command that stops a transfer (CMD12), at the
// clock rate of a card's first commands, and then deselects the card. This
// function uses a temporary device on the bus, and drives the select line
// `select` itself. It ignores the card's answer, because the next start shows
// whether the command worked. Returns false if the bus rejects the device.
bool StopTransfer(spi_host_device_t host, gpio_num_t select) noexcept {
  spi_device_interface_config_t config = {};
  config.clock_speed_hz = 400'000;
  config.mode = 0;
  config.spics_io_num = -1;
  config.queue_size = 1;
  spi_device_handle_t device = nullptr;
  if (spi_bus_add_device(host, &config, &device) != ESP_OK) {
    return false;
  }
  const auto send = [device](std::span<const std::uint8_t> bytes) noexcept {
    spi_transaction_t transfer = {};
    transfer.length = bytes.size() * 8;
    transfer.tx_buffer = bytes.data();
    (void)spi_device_polling_transmit(device, &transfer);
  };
  std::array<std::uint8_t, 64> ones{};
  ones.fill(0xFF);
  // ESP-IDF's driver left the select line as an input after the last attempt.
  gpio_set_level(select, 0);
  gpio_set_direction(select, GPIO_MODE_OUTPUT);
  for (std::size_t sent = 0; sent < kStopClockBytes; sent += ones.size()) {
    send(ones);
  }
  // CMD12 with its checksum, then room for its answer and its busy signal.
  const std::array<std::uint8_t, 6> stop = {0x4C, 0x00, 0x00, 0x00, 0x00, 0x61};
  send(stop);
  send(std::span<const std::uint8_t>(ones).first(16));
  gpio_set_level(select, 1);
  send(std::span<const std::uint8_t>(ones).first(2));
  spi_bus_remove_device(device);
  return true;
}

// Ends a write that the card rejected, so that the firmware can start the card
// again. Returns false if the card is still busy after kCardWaitMs. Do not
// start the card then: a start resets the card (CMD0), and a reset during a
// write may destroy the card's data (SD specification, 7.2.4).
//
// After a failed write of several blocks, the card waits for more blocks until
// it receives CMD12. A busy card ignores CMD12 but keeps its busy signal, for
// which the driver waits after that command. If the command fails in any other
// way, the next start of the card shows it.
bool EndRejectedWrite(sdspi_dev_handle_t device) noexcept {
  sdmmc_command_t stop = {};
  stop.opcode = MMC_STOP_TRANSMISSION;
  stop.flags = SCF_CMD_AC | SCF_RSP_R1B;
  stop.timeout_ms = kCardWaitMs;
  const std::int64_t began = esp_timer_get_time();
  const esp_err_t result = sdspi_host_do_transaction(device, &stop);
  // An empty slot also times out, but immediately.
  return result != ESP_ERR_TIMEOUT || esp_timer_get_time() - began < std::int64_t{kCardWaitMs} * 1000;
}

// Deselects the card by driving its select line high. Call it whenever
// ESP-IDF's driver has removed its device from the bus, because the driver
// leaves the line floating. A card that is in the slot but not in use could
// then be selected while, on an X4 or an X3, the panel's data passes on the
// same bus.
void Deselect(gpio_num_t select) noexcept {
  gpio_set_level(select, 1);
  gpio_set_direction(select, GPIO_MODE_OUTPUT);
}

// Sends the strip of CheckSharedCard() with both select lines high. It acquires
// the bus before it changes either line, because the panel may be using the bus
// when the firmware mounts a card again.
bool SendTestStrip(const CardBus& bus, std::span<const std::uint8_t> bytes) noexcept {
  spi_device_interface_config_t config = {};
  config.clock_speed_hz = 20'000'000;
  config.spics_io_num = -1;
  config.queue_size = 1;
  spi_device_handle_t device = nullptr;
  if (spi_bus_add_device(bus.host, &config, &device) != ESP_OK) {
    return false;
  }
  bool sent = false;
  if (spi_device_acquire_bus(device, portMAX_DELAY) == ESP_OK) {
    spi_transaction_t transfer = {};
    transfer.length = bytes.size() * 8;
    transfer.tx_buffer = bytes.data();
    sent = gpio_set_level(bus.select, 1) == ESP_OK && gpio_set_level(bus.panelSelect, 1) == ESP_OK &&
           gpio_set_direction(bus.panelSelect, GPIO_MODE_OUTPUT) == ESP_OK &&
           spi_device_polling_transmit(device, &transfer) == ESP_OK;
    spi_device_release_bus(device);
  }
  spi_bus_remove_device(device);
  return sent;
}

// Returns whether the card passes CheckSharedCard(). Blocks the card if the
// check shows that the card is incompatible.
bool Compatible(sdmmc_card_t& card, const CardBus& bus) noexcept {
  if (card.csd.sector_size != kSectorBytes) {
    return false;
  }
  // The buffer is on the heap, because a call of any storage function may mount
  // the card again, when little of the stack is left.
  const std::unique_ptr<std::array<std::uint8_t, kCardCheckBytes>> buffer(
      new (std::nothrow) std::array<std::uint8_t, kCardCheckBytes>{});
  if (buffer == nullptr) {
    return false;
  }
  esp_err_t error = ESP_OK;
  const auto read = [&](std::span<std::uint8_t> sector) noexcept {
    error = sdmmc_read_sectors(&card, sector.data(), 0, 1);
    return error == ESP_OK;
  };
  const auto send = [&](std::span<const std::uint8_t> bytes) noexcept {
    if (!SendTestStrip(bus, bytes)) {
      return false;
    }
    // From here on, the guard checks every read, including the next one. If
    // someone removes the card during the check, the card is not blocked.
    card.host.do_transaction = GuardedTransaction;
    return true;
  };
  const CardCheck result = CheckSharedCard(*buffer, read, send);
  esp_rom_printf("SD shared bus check=%u read=%d\n", static_cast<unsigned>(result), error);
  // A missing card or a failed transfer does not show that the card is
  // incompatible.
  if (result == CardCheck::kChanged || result == CardCheck::kUnstable) {
    cardGuard.Block();
    BN_TRACE_INSTANT(kInstantSdBlocked, 2U);
  }
  return result == CardCheck::kPassed;
}

// Returns the size of a cluster of a mounted file system, in bytes.
// sdkconfig.defaults gives FatFS one size for every sector.
std::uint32_t ClusterBytes(const FATFS& fileSystem) noexcept {
  static_assert(FF_MAX_SS == FF_MIN_SS);
  return std::uint32_t{fileSystem.csize} * static_cast<std::uint32_t>(FF_MAX_SS);
}

// Converts a FatFS result to a storage status.
StorageStatus FromFatFs(FRESULT result) noexcept {
  switch (result) {
    case FR_OK:
      return StorageStatus::kOk;
    case FR_NO_FILE:
    case FR_NO_PATH:
      return StorageStatus::kNotFound;
    case FR_EXIST:
      return StorageStatus::kExists;
    case FR_INVALID_NAME:
      return StorageStatus::kBadPath;
    case FR_TOO_MANY_OPEN_FILES:
      return StorageStatus::kTooManyOpen;
    default:
      // For example, the card reported an error, a directory is not empty, or
      // the file is open. FR_DENIED also gives kFailed here. The calls for
      // which it means a full card check for it before they call this function.
      return StorageStatus::kFailed;
  }
}

// Converts the result of a call that creates a name. For such a call, FR_DENIED
// means that the card or the directory has no room for another name.
StorageStatus FromMakingAName(FRESULT result) noexcept {
  return result == FR_DENIED ? StorageStatus::kNoSpace : FromFatFs(result);
}

// A path in the form that FatFS requires: on drive 0, and with a final null.
class FatPath {
 public:
  explicit FatPath(std::string_view path) noexcept {
    text_[0] = '0';
    text_[1] = ':';
    std::memcpy(text_.data() + 2, path.data(), path.size());
    text_[2 + path.size()] = '\0';
  }
  const char* Text() const noexcept { return text_.data(); }

 private:
  std::array<char, core::Storage::kMaxPath + 3> text_{};
};

// The card's storage. Each call holds one lock until it returns, because any
// call with a path or an open file may have to start the card again, and no
// other task may be inside FatFS then.
class SdCardStorage final : public core::Storage {
 public:
  bool Blocked() const noexcept override { return cardGuard.Blocked(); }

  [[nodiscard]] StorageStatus Start() noexcept override {
    const MutexLock lock(mutex_);
    if (Blocked()) {
      return StorageStatus::kFailed;
    }
    if (started_ && writeGate.Closed()) {
      return MountAgain();
    }
    if (started_) {
      // Checks that the card still answers. An empty slot does not answer. A
      // card that someone removed and put back does not answer until the
      // firmware starts it, because the card lost its power. The second try
      // prevents one bad answer from closing every open file.
      esp_err_t answer = sdmmc_get_status(&card_);
      if (answer != ESP_OK) {
        answer = sdmmc_get_status(&card_);
      }
      if (answer == ESP_OK) {
        return StorageStatus::kOk;
      }
      Unmount(answer);
    }
    return Restart();
  }

  [[nodiscard]] std::expected<core::FileHandle, StorageStatus> Open(std::string_view path,
                                                                    core::OpenMode mode) noexcept override {
    const MutexLock lock(mutex_);
    BN_TRACE_PROFILE_SCOPE_ARG(kSpanSdOpen, static_cast<std::uint32_t>(mode));
    if (const StorageStatus status = Check(path); status != StorageStatus::kOk) {
      return std::unexpected(status);
    }
    OpenFile* place = Claim();
    if (place == nullptr) {
      return std::unexpected(StorageStatus::kTooManyOpen);
    }
    // FatFS itself limits a file to one writer or any number of readers, and
    // rejects any other opening.
    BYTE access = FA_READ;
    if (mode == core::OpenMode::kCreate) {
      access = static_cast<BYTE>(FA_READ | FA_WRITE | FA_CREATE_ALWAYS);
    } else if (mode == core::OpenMode::kUpdateOrCreate) {
      access = static_cast<BYTE>(FA_READ | FA_WRITE | FA_OPEN_ALWAYS);
    } else if (mode == core::OpenMode::kUpdate) {
      access = static_cast<BYTE>(FA_READ | FA_WRITE);
    }
    const FatPath name(path);
    const FRESULT result = f_open(&place->file, name.Text(), access);
    if (result != FR_OK || writeGate.Closed()) {
      Release(*place);
      // FatFS returns FR_DENIED if there is no room for the file, but also if
      // the name belongs to a directory or a read-only file.
      const bool canCreate = mode == core::OpenMode::kCreate || mode == core::OpenMode::kUpdateOrCreate;
      const bool full = result == FR_DENIED && canCreate && f_stat(name.Text(), nullptr) == FR_NO_FILE;
      return std::unexpected(Changed(full ? StorageStatus::kNoSpace : FromFatFs(result)));
    }
    place->mount = mount_;
    place->writable = mode != core::OpenMode::kRead;
    // f_open sets FA_CREATE_ALWAYS when FA_OPEN_ALWAYS creates a file.
    // An existing file can still survive a remount until the first write.
    place->unsynced = (place->file.flag & FA_CREATE_ALWAYS) != 0;
    // Only a file opened for reading gets a map, because FatFS cannot extend
    // a file that has one.
    if (!place->writable && f_size(&place->file) > std::uint64_t{kMapFromClusters} * ClusterBytes(fileSystem_)) {
      MakeMap(*place);
    }
    return static_cast<core::FileHandle>(place - open_.data());
  }

  void Close(core::FileHandle file) noexcept override {
    const MutexLock lock(mutex_);
    BN_TRACE_PROFILE_SCOPE(kSpanSdClose);
    if (file < 0 || static_cast<std::size_t>(file) >= open_.size()) {
      return;
    }
    OpenFile& place = open_[static_cast<std::size_t>(file)];
    if (!place.inUse) {
      return;
    }
    // If the file belongs to an earlier mount, there is nothing to close, and
    // this call only frees the slot. If FatFS cannot write the rest of the
    // file, it keeps the file open and rejects every later opening of it until
    // the next mount. Closing the gate causes that mount.
    if (Current(file) != nullptr && f_close(&place.file) != FR_OK) {
      writeGate.Close();
    }
    Release(place);
  }

  [[nodiscard]] std::expected<std::uint32_t, StorageStatus> Size(core::FileHandle file) noexcept override {
    const MutexLock lock(mutex_);
    OpenFile* found = Find(file);
    if (found == nullptr) {
      return std::unexpected(StorageStatus::kFailed);
    }
    return f_size(&found->file);
  }

  [[nodiscard]] std::expected<std::size_t, StorageStatus> ReadAt(core::FileHandle file, std::uint32_t offset,
                                                                 std::span<std::uint8_t> dst) noexcept override {
    const MutexLock lock(mutex_);
    OpenFile* found = Find(file);
    if (found == nullptr) {
      return std::unexpected(StorageStatus::kFailed);
    }
    if (offset >= f_size(&found->file)) {
      return std::size_t{0};
    }
    BN_TRACE_SCOPE_ARG(kSpanSdRead, static_cast<std::uint32_t>(dst.size()));
    // After a failed write, the file must keep failing. The read below then
    // fails too, and must not clear the write's error.
    const bool finished = f_error(&found->file) != 0;
    FRESULT result = FR_OK;
    if (f_tell(&found->file) != offset) {
      result = f_lseek(&found->file, offset);
    }
    UINT count = 0;
    if (result == FR_OK) {
      if (const std::uint32_t copied = CopiedByTheDriver(offset, dst.size(), dst.data()); copied != 0) {
        sdReadsCopied.Add();
        sdCopiedBytes.Set(copied);
      }
      result = f_read(&found->file, dst.data(), static_cast<UINT>(dst.size()), &count);
    }
    if (result != FR_OK && !finished) {
      // Clears the error, which FatFS keeps with the file and would return from
      // every later call. Also resets the position, which this call may have
      // left incomplete, so that the next seek starts from the file's first
      // cluster.
      found->file.err = 0;
      found->file.fptr = 0;
      found->file.sect = 0;
    }
    if (result != FR_OK) {
      return std::unexpected(FromFatFs(result));
    }
    return std::size_t{count};
  }

  [[nodiscard]] StorageStatus WriteAt(core::FileHandle file, std::uint32_t offset,
                                      std::span<const std::uint8_t> src) noexcept override {
    const MutexLock lock(mutex_);
    OpenFile* found = Find(file);
    // Rejects an offset past the end, because the seek would extend the file
    // and leave a gap.
    if (found == nullptr || !found->writable || offset > f_size(&found->file)) {
      return StorageStatus::kFailed;
    }
    if (src.size() > UINT32_MAX - offset) {
      return StorageStatus::kTooBig;
    }
    BN_TRACE_SCOPE_ARG(kSpanSdWrite, static_cast<std::uint32_t>(src.size()));
    found->unsynced = true;
    FRESULT result = FR_OK;
    if (f_tell(&found->file) != offset) {
      result = f_lseek(&found->file, offset);
    }
    UINT count = 0;
    if (result == FR_OK) {
      if (const std::uint32_t copied = CopiedByTheDriver(offset, src.size(), src.data()); copied != 0) {
        sdWritesCopied.Add();
        sdCopiedBytes.Set(copied);
      }
      result = f_write(&found->file, src.data(), static_cast<UINT>(src.size()), &count);
    }
    if (result != FR_OK) {
      return FromFatFs(result);
    }
    // If the card is full, FatFS writes fewer bytes and reports no error.
    return Changed(count == src.size() ? StorageStatus::kOk : StorageStatus::kNoSpace);
  }

  [[nodiscard]] StorageStatus Sync(core::FileHandle file) noexcept override {
    const MutexLock lock(mutex_);
    OpenFile* found = Find(file);
    if (found == nullptr) {
      return StorageStatus::kFailed;
    }
    BN_TRACE_SCOPE(kSpanSdSync);
    const StorageStatus status = Changed(FromFatFs(f_sync(&found->file)));
    found->unsynced = found->unsynced && status != StorageStatus::kOk;
    return status;
  }

  [[nodiscard]] std::expected<core::FileInfo, StorageStatus> Stat(std::string_view path) noexcept override {
    const MutexLock lock(mutex_);
    BN_TRACE_PROFILE_SCOPE(kSpanSdStat);
    if (const StorageStatus status = Check(path); status != StorageStatus::kOk) {
      return std::unexpected(status);
    }
    if (path.size() == 1) {
      // FatFS has no entry for the root directory.
      return core::FileInfo{.size = 0, .isDirectory = true, .modified = 0};
    }
    const FatPath name(path);
    FILINFO found = {};
    const FRESULT result = f_stat(name.Text(), &found);
    if (result != FR_OK) {
      return std::unexpected(FromFatFs(result));
    }
    const bool isDirectory = (found.fattrib & AM_DIR) != 0;
    return core::FileInfo{.size = isDirectory ? 0 : found.fsize,
                          .isDirectory = isDirectory,
                          .modified = (std::uint32_t{found.fdate} << 16U) | found.ftime};
  }

  [[nodiscard]] StorageStatus Remove(std::string_view path) noexcept override {
    const MutexLock lock(mutex_);
    if (const StorageStatus status = Check(path); status != StorageStatus::kOk) {
      return status;
    }
    if (path.size() == 1) {
      return StorageStatus::kFailed;
    }
    const FatPath name(path);
    return Changed(FromFatFs(f_unlink(name.Text())));
  }

  [[nodiscard]] StorageStatus Rename(std::string_view from, std::string_view to) noexcept override {
    const MutexLock lock(mutex_);
    if (const StorageStatus status = Check(from); status != StorageStatus::kOk) {
      return status;
    }
    if (!core::IsStoragePath(to)) {
      return StorageStatus::kBadPath;
    }
    if (from.size() == 1 || to.size() == 1) {
      return StorageStatus::kFailed;
    }
    const FatPath oldName(from);
    const FatPath newName(to);
    return Changed(FromMakingAName(f_rename(oldName.Text(), newName.Text())));
  }

  [[nodiscard]] StorageStatus MakeDirectory(std::string_view path) noexcept override {
    const MutexLock lock(mutex_);
    if (const StorageStatus status = Check(path); status != StorageStatus::kOk) {
      return status;
    }
    if (path.size() == 1) {
      return StorageStatus::kExists;
    }
    const FatPath name(path);
    BN_TRACE_PROFILE_SCOPE(kSpanSdMakeDirectory);
    return Changed(FromMakingAName(f_mkdir(name.Text())));
  }

  [[nodiscard]] std::expected<core::DirectoryHandle, StorageStatus> OpenDirectory(
      std::string_view path) noexcept override {
    const MutexLock lock(mutex_);
    if (const StorageStatus status = Check(path); status != StorageStatus::kOk) {
      return std::unexpected(status);
    }
    ListedDirectory* place = ClaimDirectory();
    if (place == nullptr) {
      return std::unexpected(StorageStatus::kTooManyOpen);
    }
    const FatPath name(path);
    const FRESULT result = f_opendir(&place->directory, name.Text());
    if (result != FR_OK) {
      place->inUse = false;
      return std::unexpected(FromFatFs(result));  // The path may be a file.
    }
    place->mount = mount_;
    return static_cast<core::DirectoryHandle>(place - listed_.data());
  }

  [[nodiscard]] StorageStatus NextInDirectory(core::DirectoryHandle directory, std::span<char> name,
                                              std::size_t& length, core::FileInfo& info) noexcept override {
    const MutexLock lock(mutex_);
    length = 0;
    ListedDirectory* found = FindDirectory(directory);
    if (found == nullptr) {
      return StorageStatus::kFailed;
    }
    for (;;) {
      // FatFS returns the long name if it has one of at most 255 bytes, and the
      // short name otherwise. Either name opens the file.
      FILINFO item = {};
      const FRESULT result = f_readdir(&found->directory, &item);
      if (result != FR_OK) {
        return FromFatFs(result);
      }
      const std::string_view itemName(static_cast<const char*>(item.fname));
      if (itemName.empty()) {
        return StorageStatus::kOk;  // The end of the directory.
      }
      if (itemName.size() > name.size() || !core::IsStorageName(itemName)) {
        continue;
      }
      info.isDirectory = (item.fattrib & AM_DIR) != 0;
      info.size = info.isDirectory ? 0 : item.fsize;
      info.modified = (std::uint32_t{item.fdate} << 16U) | item.ftime;
      std::memcpy(name.data(), itemName.data(), itemName.size());
      length = itemName.size();
      return StorageStatus::kOk;
    }
  }

  void CloseDirectory(core::DirectoryHandle directory) noexcept override {
    const MutexLock lock(mutex_);
    if (directory < 0 || static_cast<std::size_t>(directory) >= listed_.size()) {
      return;
    }
    ListedDirectory& place = listed_[static_cast<std::size_t>(directory)];
    if (!place.inUse) {
      return;
    }
    // A directory of an earlier mount has nothing to close, as in Close().
    if (FindDirectory(directory) != nullptr) {
      f_closedir(&place.directory);
    }
    place.inUse = false;
  }

 private:
  struct Map {
    bool inUse = false;
    std::array<DWORD, kMapItems> items = {};
  };

  struct OpenFile {
    FIL file = {};
    bool inUse = false;
    bool writable = false;
    // Whether the firmware has created or written the file since its last
    // successful sync. The card may then not hold all of it after a rejected
    // write.
    bool unsynced = false;
    std::uint32_t mount = 0;  // The mount that the file belongs to (mount_).
    Map* map = nullptr;       // Null if the file has no map.
  };

  // Makes FatFS build a map of the fragments of a file that is open for
  // reading. Without a map, each seek follows the file's chain of clusters in
  // the card's allocation table, which takes longer for a larger file. With a
  // map, a seek reads nothing. A file gets no map if it has too many fragments
  // or if every map is in use, and then only its seeks are slower.
  void MakeMap(OpenFile& place) noexcept {
    Map* map = ClaimMap();
    if (map == nullptr) {
      sdMapsNoneFree.Add();
      return;
    }
    map->items[0] = static_cast<DWORD>(map->items.size());
    place.file.cltbl = map->items.data();
    BN_TRACE_PROFILE_SCOPE(kSpanSdMap);
    const FRESULT mapped = f_lseek(&place.file, CREATE_LINKMAP);
    if (mapped == FR_OK || mapped == FR_NOT_ENOUGH_CORE) {
      // In both cases, FatFS has written the number of items that the map
      // needs.
      sdMapItems.Set(static_cast<std::uint32_t>(map->items[0]));
    }
    if (mapped == FR_OK) {
      place.map = map;
      sdMaps.Add();
    } else {
      place.file.cltbl = nullptr;
      map->inUse = false;
      sdMapsRefused.Add();
    }
  }

  // Returns a free map and marks it as in use. Returns null if none is free.
  Map* ClaimMap() noexcept {
    for (Map& candidate : maps_) {
      if (!candidate.inUse) {
        candidate.inUse = true;
        return &candidate;
      }
    }
    return nullptr;
  }

  struct ListedDirectory {
    FF_DIR directory = {};
    bool inUse = false;
    std::uint32_t mount = 0;  // The mount that the directory belongs to (mount_).
  };

  // Adds the card to the bus as a device, and starts it. On failure, it leaves
  // no device on the bus. It sets `busRefused` if the bus rejected the device,
  // which does not show whether there is a card.
  esp_err_t StartCard(const CardBus& bus, sdspi_dev_handle_t& device, bool& busRefused) noexcept {
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.host_id = bus.host;
    slot.gpio_cs = bus.select;
    esp_err_t error = sdspi_host_init_device(&slot, &device);
    if (error != ESP_OK) {
      BN_TRACE_INSTANT(kInstantSdCardError, static_cast<std::uint32_t>(error));
      busRefused = true;
      return error;
    }
    // The card runs at the driver's default clock rate, 20 MHz. A faster clock
    // is allowed only after the card has switched to its high speed. This code
    // does not request the switch, because the card in the project's test (16
    // GB, in an X4) rejects it over SPI, and nobody has tested a card at 40 MHz
    // here.
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = device;
    host.command_timeout_ms = kCardWaitMs;
    host.do_transaction = CardTransaction;
    if (writeGate.Closed()) {
      if (!EndRejectedWrite(device)) {
        BN_TRACE_INSTANT(kInstantSdCardError, static_cast<std::uint32_t>(ESP_ERR_TIMEOUT));
        sdspi_host_remove_device(device);
        return ESP_ERR_TIMEOUT;
      }
      writeGate.Open();
    }
    error = sdmmc_card_init(&host, &card_);
    if (error != ESP_OK) {
      // The slot is empty, or the card does not answer correctly.
      BN_TRACE_INSTANT(kInstantSdCardError, static_cast<std::uint32_t>(error));
      sdspi_host_remove_device(device);
    }
    return error;
  }

  // Mounts the card, and records whether that succeeded.
  StorageStatus Restart() noexcept {
    const std::uint32_t began = BN_TRACE_NOW();
    const StorageStatus status = Mount();
    started_ = status == StorageStatus::kOk;
    BN_TRACE_TOP_SPAN_SINCE(kSpanSdStart, began, std::uint32_t{std::to_underlying(status)});
    return status;
  }

  // Sets up the bus, and mounts the card and its file system.
  StorageStatus Mount() noexcept {
    CardBus bus;
    if (!StartCardBus(bus)) {
      return StorageStatus::kFailed;
    }
    if (!hostReady_) {
      if (sdspi_host_init() != ESP_OK) {
        return StorageStatus::kFailed;
      }
      hostReady_ = true;
    }
    const StorageStatus status = MountOn(bus);
    if (status != StorageStatus::kOk) {
      // After any failure, the driver's device is no longer on the bus.
      Deselect(bus.select);
    }
    return status;
  }

  // Does the work of Mount() once the bus is ready. On failure, it leaves no
  // device on the bus.
  StorageStatus MountOn(const CardBus& bus) noexcept {
    sdspi_dev_handle_t device = 0;
    bool busRefused = false;
    const std::int64_t began = esp_timer_get_time();
    esp_err_t error = StartCard(bus, device, busRefused);
    if (error != ESP_OK && !busRefused && esp_timer_get_time() - began < kRestartWithinUs &&
        StopTransfer(bus.host, bus.select)) {
      error = StartCard(bus, device, busRefused);
      BN_TRACE_INSTANT(kInstantSdCardRestarted, error == ESP_OK ? 1U : 0U);
    }
    if (error != ESP_OK) {
      return busRefused ? StorageStatus::kFailed : StorageStatus::kAbsent;
    }
    sdClockKhz.Set(static_cast<std::uint32_t>(card_.real_freq_khz));
    const std::uint64_t bytes = static_cast<std::uint64_t>(card_.csd.capacity) * card_.csd.sector_size;
    BN_TRACE_INSTANT(kInstantSdCard, static_cast<std::uint32_t>(bytes >> 20U));
    SayCard(card_, bytes);
    if (bus.panelSelect != GPIO_NUM_NC && !Compatible(card_, bus)) {
      sdspi_host_remove_device(device);
      return StorageStatus::kFailed;
    }

    BYTE drive = FF_DRV_NOT_USED;
    if (ff_diskio_get_drive(&drive) != ESP_OK || drive != 0) {
      sdspi_host_remove_device(device);
      return StorageStatus::kFailed;  // FatPath names drive 0.
    }
    ff_diskio_register_sdmmc(drive, &card_);
    const FRESULT result = f_mount(&fileSystem_, "0:", 1);
    if (result != FR_OK) {
      BN_TRACE_INSTANT(kInstantSdMountError, std::uint32_t{std::to_underlying(result)});
      f_mount(nullptr, "0:", 0);
      ff_diskio_unregister(drive);
      sdspi_host_remove_device(device);
      return StorageStatus::kFailed;
    }
    BN_TRACE_INSTANT(kInstantSdFileSystem, fileSystem_.fs_type);
    sdClusterBytes.Set(ClusterBytes(fileSystem_));
    device_ = device;
    select_ = bus.select;
    ++mount_;
    return StorageStatus::kOk;
  }

  // Unmounts the card and removes its device from the bus, because the card
  // does not answer or has rejected a write. `why` is the driver's error. Open
  // files and directories keep their slots until their owners close them. Every
  // other call with such a handle fails (Find()), unless MountAgain() makes the
  // file usable again.
  void Unmount(esp_err_t why) noexcept {
    BN_TRACE_INSTANT(kInstantSdCardLost, static_cast<std::uint32_t>(why));
    f_mount(nullptr, "0:", 0);
    ff_diskio_unregister(0);
    sdspi_host_remove_device(device_);
    Deselect(select_);
    started_ = false;
  }

  // Mounts the card again after it rejected a write. FatFS then discards the
  // data that it could not write and the files that it could not close. If the
  // mount fails, every call fails until a Start() succeeds, so that later calls
  // in the same turn do not wait for the card again.
  //
  // A file without unsynced data stays usable, because the card holds all of
  // it. Every later call on a file with unsynced data fails, because only its
  // writer can write that data again. Calls on an open directory fail too.
  StorageStatus MountAgain() noexcept {
    const sdmmc_cid_t before = card_.cid;
    const std::uint32_t last = mount_;
    Unmount(ESP_ERR_INVALID_STATE);
    const StorageStatus status = Restart();
    // Someone may have put another card into the slot.
    if (status == StorageStatus::kOk && SameCard(before, card_.cid)) {
      for (OpenFile& file : open_) {
        if (file.inUse && !file.unsynced && file.mount == last && f_resume(&file.file, &fileSystem_) == FR_OK) {
          file.mount = mount_;
        }
      }
    }
    return status;
  }

  static bool SameCard(const sdmmc_cid_t& one, const sdmmc_cid_t& other) noexcept {
    return one.mfg_id == other.mfg_id && one.oem_id == other.oem_id && std::ranges::equal(one.name, other.name) &&
           one.revision == other.revision && one.serial == other.serial && one.date == other.date;
  }

  // Returns kOk if the caller can pass `path` to FatFS. Mounts the card again
  // first if it rejected a write.
  StorageStatus Check(std::string_view path) noexcept {
    if (Blocked() || !started_) {
      return StorageStatus::kAbsent;
    }
    if (!core::IsStoragePath(path)) {
      return StorageStatus::kBadPath;
    }
    return writeGate.Closed() ? MountAgain() : StorageStatus::kOk;
  }

  // Returns the status of a call that may have written to the card, given
  // FatFS's own `status`. FatFS does not report every rejected write.
  static StorageStatus Changed(StorageStatus status) noexcept {
    return writeGate.Closed() ? StorageStatus::kFailed : status;
  }

  // Returns whether the caller can open one more file or directory.
  bool HasRoomForOneMore() const noexcept {
    std::size_t taken = 0;
    for (const OpenFile& file : open_) {
      taken += file.inUse ? 1 : 0;
    }
    for (const ListedDirectory& directory : listed_) {
      taken += directory.inUse ? 1 : 0;
    }
    return taken < kMaxOpenFiles;
  }

  // Returns a free slot for an open file, and marks it as in use. Returns null
  // if none is free.
  OpenFile* Claim() noexcept {
    if (HasRoomForOneMore()) {
      for (OpenFile& candidate : open_) {
        if (!candidate.inUse) {
          candidate.inUse = true;
          return &candidate;
        }
      }
    }
    return nullptr;
  }

  // Returns a free slot for an open directory, in the same way.
  ListedDirectory* ClaimDirectory() noexcept {
    if (HasRoomForOneMore()) {
      for (ListedDirectory& candidate : listed_) {
        if (!candidate.inUse) {
          candidate.inUse = true;
          return &candidate;
        }
      }
    }
    return nullptr;
  }

  static void Release(OpenFile& place) noexcept {
    if (place.map != nullptr) {
      place.map->inUse = false;
      place.map = nullptr;
    }
    place.inUse = false;
    place.writable = false;
  }

  // Returns the open file with the handle `file`, or null. After a rejected
  // write, it first mounts the card again if the file has no unsynced data.
  OpenFile* Find(core::FileHandle file) noexcept {
    if (writeGate.Closed() && started_ && !Blocked() && file >= 0 && static_cast<std::size_t>(file) < open_.size() &&
        open_[static_cast<std::size_t>(file)].inUse && !open_[static_cast<std::size_t>(file)].unsynced) {
      static_cast<void>(MountAgain());
    }
    return Current(file);
  }

  // Returns the open file with the handle `file`, or null. Returns null for a
  // file of an earlier mount, because FatFS's data about the file may no longer
  // match the card. After a rejected write, returns null for every file until
  // the next mount.
  OpenFile* Current(core::FileHandle file) noexcept {
    if (Blocked() || writeGate.Closed() || !started_ || file < 0 || static_cast<std::size_t>(file) >= open_.size()) {
      return nullptr;
    }
    OpenFile& found = open_[static_cast<std::size_t>(file)];
    return found.inUse && found.mount == mount_ ? &found : nullptr;
  }

  // Returns the open directory with the handle `directory`, in the same way.
  ListedDirectory* FindDirectory(core::DirectoryHandle directory) noexcept {
    if (Blocked() || writeGate.Closed() || !started_ || directory < 0 ||
        static_cast<std::size_t>(directory) >= listed_.size()) {
      return nullptr;
    }
    ListedDirectory& found = listed_[static_cast<std::size_t>(directory)];
    return found.inUse && found.mount == mount_ ? &found : nullptr;
  }

  bool started_ = false;
  bool hostReady_ = false;
  // The number of successful mounts. Each open file and directory records the
  // mount that it belongs to. MountAgain() updates that record for a file that
  // stays usable.
  std::uint32_t mount_ = 0;
  // The driver's device on the bus, and the card's select line. Both are valid
  // while started_ is true.
  sdspi_dev_handle_t device_ = 0;
  gpio_num_t select_ = GPIO_NUM_NC;
  sdmmc_card_t card_ = {};
  FATFS fileSystem_ = {};
  Mutex mutex_;
  std::array<OpenFile, kMaxOpenFiles> open_ = {};
  std::array<Map, kMaxMapped> maps_ = {};
  std::array<ListedDirectory, core::Storage::kMaxListed> listed_ = {};
};

}  // namespace

core::Storage& SystemStorage() noexcept {
  static SdCardStorage instance;
  return instance;
}

}  // namespace bn::hw
