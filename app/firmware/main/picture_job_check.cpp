// Compares making a picture on one core and on two (docs/pictures.md, Dithering on
// the second core). This is a whole firmware (BN_PICTURE_JOB_CHECK). It embeds two
// covers, and uses no panel, card, or fonts image.
#include <esp_ipc.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <array>
#include <cstdint>
#include <memory>
#include <new>
#include <span>

#include "core/byte_source.h"
#include "core/checksum.h"
#include "draw/picture_maker.h"
#include "hw/platform.h"

namespace {

namespace core = bn::core;
namespace draw = bn::draw;
namespace hw = bn::hw;
using Bytes = std::span<const std::uint8_t>;
// NOLINTBEGIN(portability-no-assembler): the labels of the embedded files.
extern const std::uint8_t kJpeg[] asm("sample_jpg");
extern const std::uint32_t kJpegBytes asm("sample_jpg_length");
extern const std::uint8_t kPng[] asm("sample_png");
extern const std::uint32_t kPngBytes asm("sample_png_length");
// NOLINTEND(portability-no-assembler)

constexpr std::uint32_t kWidth = 524;
constexpr std::uint32_t kHeight = 723;

struct Workspace {
  std::array<std::uint8_t, draw::PngReader::kWindowBytes> window{};
  std::array<std::uint8_t, 32768> rows{};
  std::array<std::uint32_t, draw::Scaler::SumsFor(kWidth)> sums{};
  std::array<std::uint8_t, kWidth> scaled{};
  std::array<std::uint8_t, kWidth> row{};
  std::array<std::int16_t, draw::Ditherer::ErrorsFor(kWidth)> errors{};
  draw::PictureMaker maker{{window, rows, sums, scaled, row, errors}, &hw::SystemClock()};
};

class Result final : public draw::RowSink {
 public:
  void Row(std::uint32_t y, Bytes gray) noexcept override {
    good = good && y == count && gray.size() == kWidth;
    ++count;
    crc = core::Crc32(gray, crc);
  }
  bool good = true;
  std::uint32_t count = 0;
  std::uint32_t crc = 0;
};

struct Sample {
  std::uint32_t now;
  std::uint32_t idle0;
  std::uint32_t idle1;
};

Sample Read() noexcept {
  // FreeRTOS adds to an idle task's counter only when the task stops running. The
  // call makes core 1's idle task stop even in a run that uses only core 0.
  ESP_ERROR_CHECK(esp_ipc_call_blocking(1, [](void*) {}, nullptr));
  return {static_cast<std::uint32_t>(esp_timer_get_time()),
          static_cast<std::uint32_t>(ulTaskGetIdleRunTimeCounterForCore(0)),
          static_cast<std::uint32_t>(ulTaskGetIdleRunTimeCounterForCore(1))};
}

bool Compare(draw::PictureMaker& maker, draw::DitherJobs& jobs, Bytes image, core::PictureKind kind) noexcept {
  std::uint32_t reference = 0;
  for (unsigned round = 0; round < 6; ++round) {
    for (unsigned pass = 0; pass < 2; ++pass) {
      const bool parallel = (round + pass) % 2 != 0;
      vTaskDelay(2);
      Result result;
      core::MemoryByteSource header(image);
      core::MemoryByteSource source(image);
      const Sample start = Read();
      maker.BeginHeader(header, kind);
      while (maker.Step()) {
      }
      if (!maker.Make(source, kWidth, kHeight, 4, result)) {
        esp_rom_printf("jobs: cannot start: %s\n", draw::PictureMakeStatusName(maker.Status()));
        return false;
      }
      if (parallel) {
        maker.UseJobs(jobs);
      }
      while (maker.Step()) {
      }
      const Sample end = Read();
      if (round == 0 && pass == 0) {
        reference = result.crc;
      }
      esp_rom_printf("jobs: %s round=%u worker=%u us=%u idle0=%u idle1=%u dither=%u rows=%u crc=%08x\n",
                     kind == core::PictureKind::kPng ? "png" : "jpeg", round, unsigned{parallel},
                     static_cast<unsigned>(end.now - start.now), static_cast<unsigned>(end.idle0 - start.idle0),
                     static_cast<unsigned>(end.idle1 - start.idle1), static_cast<unsigned>(maker.Timing().dithering),
                     static_cast<unsigned>(result.count), static_cast<unsigned>(result.crc));
      if (!maker.Finished() || !result.good || result.count != kHeight || reference != result.crc) {
        esp_rom_printf("jobs: bad output: %s\n", maker.ReaderStatusName());
        return false;
      }
    }
  }
  return true;
}

}  // namespace

extern "C" void app_main() {
  vTaskDelay(pdMS_TO_TICKS(1500));
  auto* executor = bn::hw::SystemJobs();
  if (!executor) {
    esp_rom_printf("jobs: worker failed\n");
    return;
  }
  std::unique_ptr<bn::draw::DitherJobs> jobs(new (std::nothrow)
                                                 bn::draw::DitherJobs(*executor, &bn::hw::SystemClock()));
  std::unique_ptr<Workspace> work(new (std::nothrow) Workspace);
  const bool good = jobs && work && Compare(work->maker, *jobs, {kJpeg, kJpegBytes}, bn::core::PictureKind::kJpeg) &&
                    Compare(work->maker, *jobs, {kPng, kPngBytes}, bn::core::PictureKind::kPng);
  esp_rom_printf("jobs: stack_free=%u\n", bn::hw::JobStackFree());
  esp_rom_printf("jobs: %s\n", good ? "passed" : "FAILED");
}
