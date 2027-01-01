# ESP-IDF component wrapper for the device hardware layer. The sources live
# under hw/ (esp32 for what every supported chip provides through ESP-IDF,
# parts for the drivers of parts that more than one board has, xteink for
# what the X4 and the X3 share beyond it, then one directory per device or
# board). This file is the only place where they meet ESP-IDF's
# build system. The board a firmware is built for (BN_BOARD,
# app/firmware/CMakeLists.txt) decides which of them the firmware includes.
get_filename_component(bn_root "${CMAKE_CURRENT_LIST_DIR}/../../../.." ABSOLUTE)

set(bn_hw_sources
  "${bn_root}/hw/device.cpp"
  "${bn_root}/hw/esp32/bring_up.cpp"
  "${bn_root}/hw/esp32/clock.cpp"
  "${bn_root}/hw/esp32/job_worker.cpp"
  "${bn_root}/hw/esp32/crash.cpp"
  "${bn_root}/hw/esp32/fonts.cpp"
  "${bn_root}/hw/esp32/i2c_registers.cpp"
  "${bn_root}/hw/esp32/keep_busy.cpp"
  "${bn_root}/hw/esp32/light_sleep.cpp"
  "${bn_root}/hw/esp32/loop.cpp"
  "${bn_root}/hw/esp32/memory_probe.cpp"
  "${bn_root}/hw/esp32/polled_input.cpp"
  "${bn_root}/hw/esp32/say_line.cpp"
  "${bn_root}/hw/esp32/sd_storage.cpp"
  "${bn_root}/hw/esp32/refresh_policy.cpp"
  "${bn_root}/hw/esp32/serial.cpp"
  "${bn_root}/hw/esp32/serial_number.cpp"
  "${bn_root}/hw/esp32/start.cpp"
  "${bn_root}/hw/esp32/trace_sync.cpp"
  "${bn_root}/hw/parts/register_clock.cpp")
set(bn_hw_requires
  efuse esp_adc esp_app_format esp_driver_gpio esp_driver_i2c esp_driver_sdspi esp_driver_spi esp_driver_usb_serial_jtag
  esp_hw_support esp_partition esp_pm esp_rom esp_system esp_timer fatfs freertos sdmmc soc spi_flash)
# What the T5, the PaperS3 and the Metalio E-Ink 4 Plus share: a panel with
# no controller, whose frames the processor generates (hw/panel's LevelPanel
# over hw/s3panel), touch, a card with a bus of its own, and parts on one I2C
# bus.
set(bn_hw_level_sources
  "${bn_root}/hw/esp32/card_bus.cpp"
  "${bn_root}/hw/panel/drive_codes.cpp"
  "${bn_root}/hw/panel/frame_clock.cpp"
  "${bn_root}/hw/panel/level_frames.cpp"
  "${bn_root}/hw/panel/level_panel.cpp"
  "${bn_root}/hw/panel/touch_turns.cpp"
  "${bn_root}/hw/s3panel/panel_bus.cpp"
  "${bn_root}/hw/s3panel/panel_controller.cpp")
if(BN_BOARD STREQUAL "t5")
  list(APPEND bn_hw_sources
    ${bn_hw_level_sources}
    "${bn_root}/hw/esp32/light_pwm.cpp"
    "${bn_root}/hw/t5/board.cpp"
    "${bn_root}/hw/t5/card_bus.cpp"
    "${bn_root}/hw/t5/first_light.cpp"
    "${bn_root}/hw/t5/input.cpp"
    "${bn_root}/hw/t5/light.cpp"
    "${bn_root}/hw/t5/panel_controller.cpp"
    "${bn_root}/hw/t5/panel_power.cpp"
    "${bn_root}/hw/t5/platform.cpp"
    "${bn_root}/hw/t5/power.cpp")
elseif(BN_BOARD STREQUAL "papers3")
  list(APPEND bn_hw_sources
    ${bn_hw_level_sources}
    "${bn_root}/hw/papers3/board.cpp"
    "${bn_root}/hw/papers3/card_bus.cpp"
    "${bn_root}/hw/papers3/input.cpp"
    "${bn_root}/hw/papers3/panel.cpp"
    "${bn_root}/hw/papers3/platform.cpp"
    "${bn_root}/hw/papers3/power.cpp")
elseif(BN_BOARD STREQUAL "metalio4plus")
  list(APPEND bn_hw_sources
    ${bn_hw_level_sources}
    "${bn_root}/hw/esp32/light_pwm.cpp"
    "${bn_root}/hw/metalio4plus/board.cpp"
    "${bn_root}/hw/metalio4plus/card_bus.cpp"
    "${bn_root}/hw/metalio4plus/input.cpp"
    "${bn_root}/hw/metalio4plus/light.cpp"
    "${bn_root}/hw/metalio4plus/panel.cpp"
    "${bn_root}/hw/metalio4plus/platform.cpp"
    "${bn_root}/hw/metalio4plus/power.cpp"
    "${bn_root}/hw/metalio4plus/touch_sleep.cpp")
elseif(BN_BOARD STREQUAL "eegoreada4")
  # The Eegoread A4 and A4 Lite: one image for both, whose panel goes under
  # PlanePanel.
  list(APPEND bn_hw_sources
    "${bn_root}/hw/eegoreada4/board.cpp"
    "${bn_root}/hw/eegoreada4/card_bus.cpp"
    "${bn_root}/hw/eegoreada4/cw2015.cpp"
    "${bn_root}/hw/eegoreada4/display.cpp"
    "${bn_root}/hw/eegoreada4/gslx680.cpp"
    "${bn_root}/hw/eegoreada4/input.cpp"
    "${bn_root}/hw/eegoreada4/light.cpp"
    "${bn_root}/hw/eegoreada4/lm3630a.cpp"
    "${bn_root}/hw/eegoreada4/platform.cpp"
    "${bn_root}/hw/eegoreada4/power.cpp"
    "${bn_root}/hw/eegoreada4/touch.cpp"
    "${bn_root}/hw/esp32/card_bus.cpp"
    "${bn_root}/hw/esp32/start_press.cpp"
    "${bn_root}/hw/esp32/usb_wait.cpp"
    "${bn_root}/hw/panel/plane_panel.cpp"
    "${bn_root}/hw/panel/system_display.cpp"
    "${bn_root}/hw/panel/touch_turns.cpp")
elseif(BN_BOARD STREQUAL "metalio4")
  # The Metalio E-Ink 4, whose panel goes under PlanePanel.
  list(APPEND bn_hw_sources
    "${bn_root}/hw/esp32/card_bus.cpp"
    "${bn_root}/hw/esp32/start_press.cpp"
    "${bn_root}/hw/esp32/usb_wait.cpp"
    "${bn_root}/hw/metalio4/board.cpp"
    "${bn_root}/hw/metalio4/card_bus.cpp"
    "${bn_root}/hw/metalio4/display.cpp"
    "${bn_root}/hw/metalio4/input.cpp"
    "${bn_root}/hw/metalio4/platform.cpp"
    "${bn_root}/hw/metalio4/power.cpp"
    "${bn_root}/hw/panel/plane_panel.cpp"
    "${bn_root}/hw/panel/system_display.cpp"
    "${bn_root}/hw/panel/touch_turns.cpp")
else()
  # The X4 and the X3: one image for both, with their panels under PlanePanel.
  list(APPEND bn_hw_sources
    "${bn_root}/hw/esp32/start_press.cpp"
    "${bn_root}/hw/esp32/usb_wait.cpp"
    "${bn_root}/hw/panel/plane_panel.cpp"
    "${bn_root}/hw/panel/system_display.cpp"
    "${bn_root}/hw/x3/display.cpp"
    "${bn_root}/hw/x3/power.cpp"
    "${bn_root}/hw/x3/wall_clock.cpp"
    "${bn_root}/hw/x4/display.cpp"
    "${bn_root}/hw/x4/power.cpp"
    "${bn_root}/hw/xteink/adc.cpp"
    "${bn_root}/hw/xteink/board.cpp"
    "${bn_root}/hw/xteink/card_bus.cpp"
    "${bn_root}/hw/xteink/display.cpp"
    "${bn_root}/hw/xteink/input.cpp"
    "${bn_root}/hw/xteink/platform.cpp"
    "${bn_root}/hw/xteink/spi_bus.cpp")
endif()

# Drivers of parts that more than one board has (hw/parts), each built only
# for the boards whose firmware reads the part: the BQ27220 battery gauge,
# the GT911 touch controller, the TCA9555 expander, the SSD1677 panel
# controller, the UC82xx panel controllers, the SPI link that those two
# drivers share, the reader of a touch controller that reports one point, the
# DS1307 and similar clocks, the PCF8563 clock, and the TPS65185, which makes
# a panel's voltages. The boards whose parts are on one I2C bus also build the
# bus driven by hand, which frees a bus that a part holds as the board starts,
# and switches a panel's voltages off in a crash. Every board includes what
# the clocks share (hw/parts/register_clock.cpp, above).
if(BN_BOARD STREQUAL "xteink" OR BN_BOARD STREQUAL "t5" OR BN_BOARD STREQUAL "metalio4plus" OR
   BN_BOARD STREQUAL "metalio4")
  list(APPEND bn_hw_sources "${bn_root}/hw/parts/bq27220.cpp")
endif()
if(BN_BOARD STREQUAL "t5" OR BN_BOARD STREQUAL "papers3")
  list(APPEND bn_hw_sources "${bn_root}/hw/parts/gt911.cpp")
endif()
if(BN_BOARD STREQUAL "metalio4plus" OR BN_BOARD STREQUAL "metalio4")
  list(APPEND bn_hw_sources "${bn_root}/hw/parts/tca9555.cpp")
endif()
if(BN_BOARD STREQUAL "xteink" OR BN_BOARD STREQUAL "metalio4" OR BN_BOARD STREQUAL "eegoreada4")
  list(APPEND bn_hw_sources "${bn_root}/hw/parts/spi_panel_link.cpp")
endif()
if(BN_BOARD STREQUAL "xteink" OR BN_BOARD STREQUAL "metalio4")
  list(APPEND bn_hw_sources "${bn_root}/hw/parts/ssd1677.cpp")
endif()
if(BN_BOARD STREQUAL "xteink" OR BN_BOARD STREQUAL "eegoreada4")
  list(APPEND bn_hw_sources "${bn_root}/hw/parts/uc82xx.cpp")
endif()
if(BN_BOARD STREQUAL "metalio4plus" OR BN_BOARD STREQUAL "metalio4")
  list(APPEND bn_hw_sources "${bn_root}/hw/parts/point_touch.cpp")
endif()
if(BN_BOARD STREQUAL "t5" OR BN_BOARD STREQUAL "metalio4plus")
  list(APPEND bn_hw_sources
    "${bn_root}/hw/parts/tps65185.cpp")
endif()
if(BN_BOARD STREQUAL "xteink")
  list(APPEND bn_hw_sources "${bn_root}/hw/parts/ds1307.cpp")
else()
  list(APPEND bn_hw_sources
    "${bn_root}/hw/esp32/bare_i2c_pins.cpp"
    "${bn_root}/hw/esp32/board_clock.cpp"
    "${bn_root}/hw/parts/bare_i2c.cpp"
    "${bn_root}/hw/parts/pcf8563.cpp")
endif()

# The crash handler reads the processor's own exception frame, and the
# panels of the T5, the PaperS3 and the Metalio E-Ink 4 Plus are on the
# LCD unit of the S3 or the S31. The front lights of the T5 and the E-Ink 4
# Plus take a PWM from the LED PWM unit. These depend on the chip, not the
# board, because ESP-IDF resolves what components require before it reads the
# project's own settings.
if(IDF_TARGET STREQUAL "esp32s3")
  set(bn_hw_arch xtensa esp_lcd esp_driver_ledc)
elseif(IDF_TARGET STREQUAL "esp32s31")
  set(bn_hw_arch riscv esp_lcd esp_driver_ledc)
else()
  set(bn_hw_arch riscv)
endif()

idf_component_register(
  SRCS ${bn_hw_sources}
  INCLUDE_DIRS "${bn_root}/hw/include"
  # hw/ itself, for headers the device code shares, such as "esp32/loop.h"
  # and "xteink/panels.h".
  PRIV_INCLUDE_DIRS "${bn_root}/hw"
  PRIV_REQUIRES ${bn_hw_requires} ${bn_hw_arch})

# hw -> core. The project defines bn_core after it registers the
# components. CMake resolves the name when it generates the build.
target_link_libraries(${COMPONENT_LIB} PUBLIC bn_core)

if(BN_PICTURE_JOBS OR BN_PICTURE_JOB_CHECK)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_DITHER_WORKER=1)
endif()
if(BN_IMPORT_JOBS OR BN_IMPORT_JOB_CHECK)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_XML_WORKER=1)
endif()

if(BN_BOOK_RESPONSIVENESS AND NOT "${BN_REFRESH_TRIAL}" STREQUAL "")
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_REFRESH_TRIAL="${BN_REFRESH_TRIAL}")
endif()

# The trace level the portable parts are built with (BN_TRACE_LEVEL), so the
# device code compiles the same trace points in or out. This copies only that
# setting from bn_options, not its warning flags, because this code includes
# ESP-IDF headers, which are not written to pass those warnings.
target_compile_definitions(${COMPONENT_LIB} PRIVATE
  $<TARGET_PROPERTY:bn_options,INTERFACE_COMPILE_DEFINITIONS>)

# The T5's first light on its panel, its display driver, and the panel's
# VCOM (app/firmware/CMakeLists.txt).
if(BN_BOARD STREQUAL "t5")
  if(BN_GLYPH_TRIAL AND NOT BN_T5_PANEL)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_MEMORY_PANEL=1)
  endif()
  target_compile_definitions(${COMPONENT_LIB} PRIVATE
    BN_T5_FIRST_LIGHT=$<BOOL:${BN_T5_FIRST_LIGHT}> BN_T5_PANEL=$<BOOL:${BN_T5_PANEL}>
    BN_T5_VCOM_MV=${BN_T5_VCOM_MV} BN_T5_LIGHT=${BN_T5_LIGHT})
endif()

# The PaperS3's display driver (app/firmware/CMakeLists.txt).
if(BN_BOARD STREQUAL "papers3")
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_PAPERS3_PANEL=$<BOOL:${BN_PAPERS3_PANEL}>)
endif()

# The Metalio E-Ink 4 Plus's display driver, whether it has a front light, the
# measurement of its panel's VCOM, and the VCOM the driver sets
# (app/firmware/CMakeLists.txt).
if(BN_BOARD STREQUAL "metalio4plus")
  target_compile_definitions(${COMPONENT_LIB} PRIVATE
    BN_METALIO4PLUS_PANEL=$<BOOL:${BN_METALIO4PLUS_PANEL}>
    BN_METALIO4PLUS_LIGHT=$<BOOL:${BN_METALIO4PLUS_LIGHT}>
    BN_METALIO4PLUS_MEASURE_VCOM=$<BOOL:${BN_METALIO4PLUS_MEASURE_VCOM}>
    BN_METALIO4PLUS_VCOM_MV=${BN_METALIO4PLUS_VCOM_MV})
endif()

if(BN_BOARD STREQUAL "eegoreada4")
  include("${bn_root}/app/firmware/gslx680.cmake")
endif()

# Crash reports: every call to ESP-IDF's panic handler goes to
# __wrap_esp_panic_handler in hw/esp32/crash.cpp first, which saves a
# report and then calls the real handler.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler")
