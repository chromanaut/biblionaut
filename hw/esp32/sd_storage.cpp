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
#include <freertos/semphr.h>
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
#include "hw/platform.h"
#include "hw/trace_ids.h"

// The SD card, on the wires it shares with the panel.
//
// ESP-IDF's driver talks to the card, and ESP-IDF's copy of FatFS reads the
// file system on it. This code calls FatFS directly: nothing here goes
// through the C library's file functions.
//
// Only FAT file systems are supported, which is what cards of up to 32 GB
// are sold with. Bigger cards come with exFAT, which ESP-IDF's FatFS is
// built without, so this code reports such a card as having no usable file
// system.

// Lets a file that was open before the volume was mounted again go on, from its
// start. The project's patch adds it to FatFS (app/firmware/fatfs.patch).
// NOLINTNEXTLINE(readability-identifier-naming): named as FatFS names its functions.
extern "C" FRESULT f_resume(FIL* file, FATFS* fileSystem);

namespace bn::hw {

namespace {

using core::StorageStatus;

// CONFIG_FATFS_FS_LOCK is set to match: FatFS keeps a record of each open
// file and each directory being listed, and has room for that many.
constexpr std::size_t kMaxOpenFiles = core::Storage::kMaxOpen;

// FatFS's map of a file (see MakeMap() below) needs two numbers for each
// contiguous run of the file on the card, plus two more. This is room for a
// file in 63 fragments, and occupies half a kilobyte.
constexpr std::size_t kMapItems = 128;

// How many open files can have a map at once. This is fewer than can be
// open: a map is for a large file read at places all over it, which is a
// book, and any other file open beside a book is small or is being written.
constexpr std::size_t kMaxMapped = 4;

// A file gets a map if its chain is longer than this many clusters, which is
// what one sector of a FAT32 card's table holds. A shorter chain needs one
// read of the table however it is followed, and a map of it would cost that
// read at every opening for no gain.
constexpr std::uint32_t kMapFromClusters = 128;

// A card's sector, the unit in which the card is read and written.
constexpr std::size_t kSectorBytes = 512;

#if BN_TRACE_LEVEL >= 3
// File writes omit the sectors FatFS writes for its own tables and directories.
// Time each write command at the SPI host, after the driver splits transfers.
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

// There is one storage volume. Keep both cutoffs at the host boundary so
// even a FatFS retry or a dirty file being closed cannot issue a write.
constinit WriteGate writeGate;
constinit CardGuard cardGuard;

// Sends every command to the card, on every board.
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

// Sends them on a bus that the card shares with the panel.
esp_err_t GuardedTransaction(sdspi_dev_handle_t device, sdmmc_command_t* command) {
  if (cardGuard.Blocked()) {
    return ESP_ERR_INVALID_STATE;
  }
  const esp_err_t result = CardTransaction(device, command);
  if (IsRead(*command)) {
    cardGuard.ReadResult(result == ESP_ERR_TIMEOUT || result == ESP_ERR_INVALID_CRC);
  } else if (command->opcode == MMC_SEND_STATUS) {
    // ESP-IDF asks for status even when a sector read failed.
    cardGuard.StatusResult(result == ESP_OK);
    if (cardGuard.Blocked()) {
      BN_TRACE_INSTANT(kInstantSdBlocked, 1U);
    }
  }
  return result;
}

// How many bytes of a read or a write of `size` bytes at `offset` in a
// file, into or out of `memory`, the card's driver moves through a block
// that it allocates from the heap for the purpose and frees afterward.
//
// FatFS moves the partial sector at either end through its own sector
// buffer, and passes the driver the whole sectors between them, at their
// place in the caller's memory. The driver transfers directly between the
// card and memory that begins at a multiple of four. It copies anything
// else through its own block, as large as the sectors if the heap has one.
// So what counts is the whole sectors, and where in memory the first of
// them falls: a read or write that begins at a sector boundary, with memory
// that begins at a multiple of four, never incurs this cost.
std::uint32_t CopiedByTheDriver(std::uint32_t offset, std::size_t size, const void* memory) noexcept {
  const std::size_t before = (kSectorBytes - (offset % kSectorBytes)) % kSectorBytes;
  if (size < before + kSectorBytes) {
    return 0;  // No whole sector in it.
  }
  if ((reinterpret_cast<std::uintptr_t>(memory) + before) % 4 == 0) {
    return 0;
  }
  return static_cast<std::uint32_t>(((size - before) / kSectorBytes) * kSectorBytes);
}

// Files that got a map, files in too many fragments to have one, files that
// got none because every map was in use, and how many numbers each file's
// map needed: the largest is the room that would have served all of them.
// Also the size of the card's clusters.
core::Counter sdMaps{"sd_maps"};
// Reads and writes that the card's driver could not transfer directly
// between the card and the caller's memory, and the bytes of the last such
// transfer (so the largest of any, as a gauge keeps it): see
// CopiedByTheDriver().
core::Counter sdReadsCopied{"sd_reads_copied"};
core::Counter sdWritesCopied{"sd_writes_copied"};
core::Gauge sdCopiedBytes{"sd_copied_bytes"};
core::Counter sdMapsRefused{"sd_maps_refused"};
core::Counter sdMapsNoneFree{"sd_maps_none_free"};
core::Gauge sdMapItems{"sd_map_items"};
core::Gauge sdClusterBytes{"sd_cluster_bytes"};
// The clock the card runs at, in kHz, as the driver set it.
core::Gauge sdClockKhz{"sd_clock_khz"};

// A byte of the card's identity as a printable character: the byte itself if
// it is printable, a question mark if not.
char Printable(int byte) noexcept { return byte >= 0x20 && byte < 0x7F ? static_cast<char>(byte) : '?'; }

// Logs to the console which card this is, from its identification register
// (CID), as the SD specification lays it out: the maker's number and the two
// letters of its OEM, the product's name and revision, its serial number and
// the year and month it was made; and its size. A capture then shows which
// card a run used, where cards that look alike differ only in their serial
// numbers.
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

// A card that a processor reset left in the middle of a transfer keeps its
// power through the reset, and ignores the command that starts its
// initialization (CMD0). The firmware then never finds the card again until
// the card loses power: someone would have to take it out. If the card is
// first told to stop the transfer, it answers as a card should. So when a
// first attempt fails within this time, the code treats the card as such a
// card (or no card at all), tells the card to stop, and starts it once more.
// It does not retry a card that took longer to fail, so that a start that
// fails slowly is not repeated past the watchdog's timeout.
constexpr std::int64_t kRestartWithinUs = 500'000;

// Bytes of 0xFF clocked to the card, with the card selected, before it is
// told to stop, so that it can send whatever it still had to send.
constexpr std::size_t kStopClockBytes = 640;

// Tells the card on `host`, selected by `select`, to stop the transfer it
// is in the middle of (CMD12, "stop transmission"), at the clock used for a
// card's first commands, through a separate device on the bus that drives
// no select line. Then deselects the card, with a few more bytes clocked.
// This ignores the card's answer: starting the card again shows whether the
// stop worked. Returns false if the bus rejects the device.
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
  // The driver that tried last released the select line as an input, so
  // this sets it as an output and drives it.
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

// Ends the write that the card rejected, so that the card can be started
// again. After a failed write of several blocks the card waits for more of
// them until it is told to stop (CMD12). Starting a card resets it (CMD0),
// and the SD specification (7.2.4) makes the host responsible for not
// resetting a card that is still writing, because that may destroy what the
// card holds. A card that is busy ignores CMD12 but keeps its busy signal,
// which the driver waits for after that command. Returns false if the card is
// still busy when the wait ends. Any other failure shows when the firmware
// starts the card.
bool EndRejectedWrite(sdspi_dev_handle_t device) noexcept {
  sdmmc_command_t stop = {};
  stop.opcode = MMC_STOP_TRANSMISSION;
  stop.flags = SCF_CMD_AC | SCF_RSP_R1B;
  stop.timeout_ms = kCardWaitMs;
  const std::int64_t began = esp_timer_get_time();
  const esp_err_t result = sdspi_host_do_transaction(device, &stop);
  // An empty slot times out too, but at once.
  return result != ESP_ERR_TIMEOUT || esp_timer_get_time() - began < std::int64_t{kCardWaitMs} * 1000;
}

// Drives the card's select line high, which is "not selected". Whenever
// ESP-IDF's driver removes its device from the bus, it leaves the line an
// input that nothing pulls either way. A card that is in the slot but not
// in use, such as one with no file system that this code reads, would then
// be selected or not as the line happens to float, while on an X4 or an X3
// the panel's data passes on the wires that the card shares.
void Deselect(gpio_num_t select) noexcept {
  gpio_set_level(select, 1);
  gpio_set_direction(select, GPIO_MODE_OUTPUT);
}

// Acquire the bus before touching either select, including on a remount
// while the panel is in use. The test device has no hardware select.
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

bool Compatible(sdmmc_card_t& card, const CardBus& bus) noexcept {
  if (card.csd.sector_size != kSectorBytes) {
    return false;
  }
  // From the heap, as the driver's own memory for the card is: a call that
  // names a path or uses an open file may mount the card again, from any depth
  // of the stack.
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
    // Use the same confirmation for the first read after the strip as
    // for every later read. A removal mid-check still permits a retry.
    card.host.do_transaction = GuardedTransaction;
    return true;
  };
  const CardCheck result = CheckSharedCard(*buffer, read, send);
  esp_rom_printf("SD shared bus check=%u read=%d\n", static_cast<unsigned>(result), error);
  // An absent card or a local setup error is not evidence of incompatibility.
  if (result == CardCheck::kChanged || result == CardCheck::kUnstable) {
    cardGuard.Block();
    BN_TRACE_INSTANT(kInstantSdBlocked, 2U);
  }
  return result == CardCheck::kPassed;
}

// The size of a cluster of a mounted file system, in bytes.
std::uint32_t ClusterBytes(const FATFS& fileSystem) noexcept {
#if FF_MAX_SS == FF_MIN_SS
  return std::uint32_t{fileSystem.csize} * static_cast<std::uint32_t>(FF_MAX_SS);
#else
  return std::uint32_t{fileSystem.csize} * std::uint32_t{fileSystem.ssize};
#endif
}

// Maps a FatFS result to a storage status.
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
      // These include: the card reported an error, a directory is not empty,
      // the file is open. FR_DENIED is one of them: the calls for which it
      // means a full card handle it themselves.
      return StorageStatus::kFailed;
  }
}

// The same, for a call for which FR_DENIED means that the card, or the
// directory, has no room for one more name.
StorageStatus FromMakingAName(FRESULT result) noexcept {
  return result == FR_DENIED ? StorageStatus::kNoSpace : FromFatFs(result);
}

// A path as FatFS wants it: on drive 0, and ending in a zero byte.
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

// Holds the storage's lock for one call.
class Locked {
 public:
  explicit Locked(SemaphoreHandle_t lock) noexcept : lock_(lock) { xSemaphoreTake(lock_, portMAX_DELAY); }
  ~Locked() { xSemaphoreGive(lock_); }
  Locked(const Locked&) = delete;
  Locked& operator=(const Locked&) = delete;

 private:
  SemaphoreHandle_t lock_;
};

// The card's storage. One lock covers the whole of each call, because any
// call that names a path or uses an open file may have to start the card
// again, and no other task may be inside FatFS then.
class SdCardStorage final : public core::Storage {
 public:
  SdCardStorage() noexcept : lock_(xSemaphoreCreateMutexStatic(&lockStorage_)) {}

  bool Blocked() const noexcept override { return cardGuard.Blocked(); }

  [[nodiscard]] StorageStatus Start() noexcept override {
    const Locked locked(lock_);
    if (Blocked()) {
      return StorageStatus::kFailed;
    }
    if (started_ && writeGate.Closed()) {
      return MountAgain();
    }
    if (started_) {
      // Asks the card for its status. A card that someone has taken out and
      // put back has lost its power, and with it what Mount() told it: it
      // is waiting for the first command of a start, and answers nothing
      // to this one. Nor does an empty slot. One more try, so that a
      // single bad answer does not cost every open file.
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
    const Locked locked(lock_);
    if (const StorageStatus status = Check(path); status != StorageStatus::kOk) {
      return std::unexpected(status);
    }
    OpenFile* place = Claim();
    if (place == nullptr) {
      return std::unexpected(StorageStatus::kTooManyOpen);
    }
    // FatFS itself limits a file to one writer or any number of readers: it
    // fails to open a file that is open for writing, and to open for writing
    // a file that is already open.
    BYTE access = FA_READ;
    if (mode == core::OpenMode::kCreate) {
      access = static_cast<BYTE>(FA_READ | FA_WRITE | FA_CREATE_ALWAYS);
    } else if (mode == core::OpenMode::kUpdate) {
      access = static_cast<BYTE>(FA_READ | FA_WRITE);
    }
    const FatPath name(path);
    const FRESULT result = f_open(&place->file, name.Text(), access);
    if (result != FR_OK || writeGate.Closed()) {
      Release(*place);
      // FatFS denies the creation of a file for want of room, but also
      // because the name belongs to a directory or a read-only file.
      const bool full =
          result == FR_DENIED && mode == core::OpenMode::kCreate && f_stat(name.Text(), nullptr) == FR_NO_FILE;
      return std::unexpected(Changed(full ? StorageStatus::kNoSpace : FromFatFs(result)));
    }
    place->mount = mount_;
    place->writable = mode != core::OpenMode::kRead;
    place->unsynced = mode == core::OpenMode::kCreate;
    // Only a file opened for reading gets a map, because FatFS cannot extend
    // a file that has one.
    if (!place->writable && f_size(&place->file) > std::uint64_t{kMapFromClusters} * ClusterBytes(fileSystem_)) {
      MakeMap(*place);
    }
    return static_cast<core::FileHandle>(place - open_.data());
  }

  void Close(core::FileHandle file) noexcept override {
    const Locked locked(lock_);
    if (file < 0 || static_cast<std::size_t>(file) >= open_.size()) {
      return;
    }
    OpenFile& place = open_[static_cast<std::size_t>(file)];
    if (!place.inUse) {
      return;
    }
    // A file of a card that is gone has nothing to close, but its place
    // is still its owner's to give back. If FatFS cannot write what is left
    // of a file, it keeps the file open, and rejects every later opening of
    // it. Only mounting the card again makes FatFS forget the file.
    if (Current(file) != nullptr && f_close(&place.file) != FR_OK) {
      writeGate.Close();
    }
    Release(place);
  }

  [[nodiscard]] std::expected<std::uint32_t, StorageStatus> Size(core::FileHandle file) noexcept override {
    const Locked locked(lock_);
    OpenFile* found = Find(file);
    if (found == nullptr) {
      return std::unexpected(StorageStatus::kFailed);
    }
    return f_size(&found->file);
  }

  [[nodiscard]] std::expected<std::size_t, StorageStatus> ReadAt(core::FileHandle file, std::uint32_t offset,
                                                                 std::span<std::uint8_t> dst) noexcept override {
    const Locked locked(lock_);
    OpenFile* found = Find(file);
    if (found == nullptr) {
      return std::unexpected(StorageStatus::kFailed);
    }
    if (offset >= f_size(&found->file)) {
      return std::size_t{0};  // Nothing there to read.
    }
    BN_TRACE_SCOPE_ARG(kSpanSdRead, static_cast<std::uint32_t>(dst.size()));
    // A write to the file has failed, so the file is finished. The read below
    // fails, and must not clear the write's error.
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
      // FatFS keeps the error with the file, and would fail every later call.
      // The next seek starts from the file's first cluster, because this call
      // may have left a part of a position behind.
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
    const Locked locked(lock_);
    OpenFile* found = Find(file);
    // No gaps: seeking past the end of a file being written would extend it.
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
    // FatFS reports a full card by writing less than it was given.
    return Changed(count == src.size() ? StorageStatus::kOk : StorageStatus::kNoSpace);
  }

  [[nodiscard]] StorageStatus Sync(core::FileHandle file) noexcept override {
    const Locked locked(lock_);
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
    const Locked locked(lock_);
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
    const Locked locked(lock_);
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
    const Locked locked(lock_);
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
    const Locked locked(lock_);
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
    const Locked locked(lock_);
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
      return std::unexpected(FromFatFs(result));  // Possibly because the path is a file.
    }
    place->mount = mount_;
    return static_cast<core::DirectoryHandle>(place - listed_.data());
  }

  [[nodiscard]] StorageStatus NextInDirectory(core::DirectoryHandle directory, std::span<char> name,
                                              std::size_t& length, core::FileInfo& info) noexcept override {
    const Locked locked(lock_);
    length = 0;
    ListedDirectory* found = FindDirectory(directory);
    if (found == nullptr) {
      return StorageStatus::kFailed;
    }
    for (;;) {
      // FatFS returns the long name where there is one that fits in 255
      // bytes, and the short name otherwise. Either name opens the file.
      FILINFO item = {};
      const FRESULT result = f_readdir(&found->directory, &item);
      if (result != FR_OK) {
        return FromFatFs(result);
      }
      const std::string_view itemName(static_cast<const char*>(item.fname));
      if (itemName.empty()) {
        return StorageStatus::kOk;  // Nothing more.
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
    const Locked locked(lock_);
    if (directory < 0 || static_cast<std::size_t>(directory) >= listed_.size()) {
      return;
    }
    ListedDirectory& place = listed_[static_cast<std::size_t>(directory)];
    if (!place.inUse) {
      return;
    }
    // As for a file: see Close().
    if (FindDirectory(directory) != nullptr) {
      f_closedir(&place.directory);
    }
    place.inUse = false;
  }

 private:
  struct Map {
    bool inUse = false;
    std::array<DWORD, kMapItems> items;
  };

  struct OpenFile {
    FIL file;
    bool inUse = false;
    bool writable = false;
    // Whether the file was created or written since its last successful sync,
    // so that a card that rejects a write may not hold all of it.
    bool unsynced = false;
    std::uint32_t mount = 0;  // The mount of the card that it belongs to: see mount_.
    Map* map = nullptr;       // The file's map, if it has one.
  };

  // Has FatFS build its map of a file just opened for reading: where each
  // run of the file lies on the card. Without a map, FatFS seeks within a
  // file by following the file's chain of clusters, from the file's start
  // if the target is before the current position, and reads the card's
  // table of chains as it goes, which takes longer the larger the file is.
  // With the map, a seek reads nothing. Building the map follows the chain
  // once, here. A file in more runs than a map has room for gets no map,
  // and neither does a file opened while every map is in use: either is
  // read as it would be without a map.
  void MakeMap(OpenFile& place) noexcept {
    Map* map = ClaimMap();
    if (map == nullptr) {
      sdMapsNoneFree.Add();
      return;
    }
    map->items[0] = static_cast<DWORD>(map->items.size());
    place.file.cltbl = map->items.data();
    const FRESULT mapped = f_lseek(&place.file, CREATE_LINKMAP);
    if (mapped == FR_OK || mapped == FR_NOT_ENOUGH_CORE) {
      // Either way, FatFS has reported how many numbers the map needs.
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

  // Claims a free map and marks it as taken. Returns null if there is none.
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
    FF_DIR directory;
    bool inUse = false;
    std::uint32_t mount = 0;  // As for a file.
  };

  // Starts the card, as a device on its board's bus. On failure, no device
  // is left on the bus, and `busRefused` reports whether the bus rejected
  // the device outright, in which case there may still be a card.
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
    // The card runs at the driver's default clock, 20 MHz, although the
    // firmware drives an X4's panel on the same wires at 40. A card may be
    // clocked faster only after it has switched to its high speed, and the
    // card this was tested with (16 GB, in an X4) offers no high speed on
    // these wires: it reports only the default speed when queried for the
    // speeds it supports, and it rejects the command to switch. So this code
    // requests no switch. A card that did switch would be untested at
    // 40 MHz here.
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
      // Nothing in the slot, or nothing that answers as a card should.
      BN_TRACE_INSTANT(kInstantSdCardError, static_cast<std::uint32_t>(error));
      sdspi_host_remove_device(device);
    }
    return error;
  }

  // Mounts the card, if there is one, and records whether it can be used.
  StorageStatus Restart() noexcept {
    const std::uint32_t began = BN_TRACE_NOW();
    const StorageStatus status = Mount();
    started_ = status == StorageStatus::kOk;
    BN_TRACE_TOP_SPAN_SINCE(kSpanSdStart, began, std::uint32_t{std::to_underlying(status)});
    return status;
  }

  // Finds the card and the file system on it.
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
      // Every failure has removed the driver's device from the bus.
      Deselect(bus.select);
    }
    return status;
  }

  // Mount(), once the bus is ready. On failure, no device is left on the
  // bus.
  StorageStatus MountOn(const CardBus& bus) noexcept {
    // The card, as a device on its board's bus.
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

    // The file system on it.
    BYTE drive = FF_DRV_NOT_USED;
    if (ff_diskio_get_drive(&drive) != ESP_OK || drive != 0) {
      sdspi_host_remove_device(device);
      return StorageStatus::kFailed;  // Paths here are written for drive 0.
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

  // Gives up a card that Mount() set up, and that no longer answers or has
  // rejected a write: its file system, and the driver's device on the bus.
  // `why` is the driver's error. The files and the directories that were open
  // keep their places until their owners close them. Every other call on one of
  // them fails (Find()), unless MountAgain() lets it go on.
  void Unmount(esp_err_t why) noexcept {
    BN_TRACE_INSTANT(kInstantSdCardLost, static_cast<std::uint32_t>(why));
    f_mount(nullptr, "0:", 0);
    ff_diskio_unregister(0);
    sdspi_host_remove_device(device_);
    Deselect(select_);
    started_ = false;
  }

  // Mounts the card again after it rejected a write: FatFS then has nothing
  // left that it could not write, and no file that it could not close. If that
  // fails, there is no card until Start() finds one, so that the calls that
  // follow in the same turn do not wait for the card again.
  //
  // Every file with nothing unsynced goes on, as if nothing had happened: the
  // card holds all of it. A file that has lost what was written to it must
  // fail, because only its writer can write that again. A listing fails too.
  StorageStatus MountAgain() noexcept {
    const sdmmc_cid_t before = card_.cid;
    const std::uint32_t last = mount_;
    Unmount(ESP_ERR_INVALID_STATE);
    const StorageStatus status = Restart();
    // Someone may have put another card in the slot meanwhile.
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

  // Whether FatFS can be called with `path`. Mounts the card again first if it
  // rejected a write.
  StorageStatus Check(std::string_view path) noexcept {
    if (Blocked() || !started_) {
      return StorageStatus::kAbsent;
    }
    if (!core::IsStoragePath(path)) {
      return StorageStatus::kBadPath;
    }
    return writeGate.Closed() ? MountAgain() : StorageStatus::kOk;
  }

  // The status of a call that may have written to the card, where `status`
  // is what FatFS made of it: FatFS does not report every rejected write.
  static StorageStatus Changed(StorageStatus status) noexcept {
    return writeGate.Closed() ? StorageStatus::kFailed : status;
  }

  // Whether one more file may be opened or directory listed.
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

  // Claims a free slot for an open file and marks it as taken. Returns null
  // if there is none.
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

  // The same, for a directory to be listed.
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

  // Returns the open file that `file` names, or null. After a rejected write
  // this first mounts the card again if the file can go on.
  OpenFile* Find(core::FileHandle file) noexcept {
    if (writeGate.Closed() && started_ && !Blocked() && file >= 0 && static_cast<std::size_t>(file) < open_.size() &&
        open_[static_cast<std::size_t>(file)].inUse && !open_[static_cast<std::size_t>(file)].unsynced) {
      static_cast<void>(MountAgain());
    }
    return Current(file);
  }

  // The open file that `file` names, or null. Null too for a file that belongs
  // to an earlier mount of the card: what FatFS keeps for it describes a card
  // that has gone, or has changed since. Null for every file after a rejected
  // write, until the card is mounted again.
  OpenFile* Current(core::FileHandle file) noexcept {
    if (Blocked() || writeGate.Closed() || !started_ || file < 0 || static_cast<std::size_t>(file) >= open_.size()) {
      return nullptr;
    }
    OpenFile& found = open_[static_cast<std::size_t>(file)];
    return found.inUse && found.mount == mount_ ? &found : nullptr;
  }

  // The same, for a directory being listed.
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
  // How many times Mount() has succeeded. Each open file and directory
  // records the count at its opening, or when it last went on.
  std::uint32_t mount_ = 0;
  // The driver's device on the bus and the card's select line, while
  // started_.
  sdspi_dev_handle_t device_ = 0;
  gpio_num_t select_ = GPIO_NUM_NC;
  sdmmc_card_t card_ = {};
  FATFS fileSystem_ = {};
  StaticSemaphore_t lockStorage_ = {};
  SemaphoreHandle_t lock_;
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
