# The ESP-IDF component for the hardware layer. Its sources are in hw/:
#   esp32    the code that every supported chip shares
#   panel    panel and touch code that does not depend on one part
#   parts    drivers for parts that more than one board has
#   s3panel  the panels of the T5, the PaperS3, and the Metalio E-Ink 4 Plus
#   xteink   the code that the X4 and the X3 share
# and a directory for each device or board. BN_BOARD
# (app/firmware/CMakeLists.txt) selects the sources that the firmware includes.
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
# The sources that the T5, the PaperS3, and the Metalio E-Ink 4 Plus share. Their
# panels have no controller, so the processor generates the frames (LevelPanel in
# hw/panel, over hw/s3panel). They have a touch screen, and the card has a
# separate bus.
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
    "${bn_root}/hw/esp32/analog_pin.cpp"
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
  # One image for the Eegoread A4 and A4 Lite.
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
    "${bn_root}/hw/esp32/analog_pin.cpp"
    "${bn_root}/hw/esp32/card_bus.cpp"
    "${bn_root}/hw/esp32/start_press.cpp"
    "${bn_root}/hw/esp32/usb_wait.cpp"
    "${bn_root}/hw/panel/plane_panel.cpp"
    "${bn_root}/hw/panel/system_display.cpp"
    "${bn_root}/hw/panel/touch_turns.cpp")
elseif(BN_BOARD STREQUAL "metalio4")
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
  # One image for the X4 and the X3.
  list(APPEND bn_hw_sources
    "${bn_root}/hw/esp32/analog_pin.cpp"
    "${bn_root}/hw/esp32/start_press.cpp"
    "${bn_root}/hw/esp32/usb_wait.cpp"
    "${bn_root}/hw/panel/plane_panel.cpp"
    "${bn_root}/hw/panel/system_display.cpp"
    "${bn_root}/hw/x3/display.cpp"
    "${bn_root}/hw/x3/power.cpp"
    "${bn_root}/hw/x3/wall_clock.cpp"
    "${bn_root}/hw/x4/display.cpp"
    "${bn_root}/hw/x4/power.cpp"
    "${bn_root}/hw/xteink/board.cpp"
    "${bn_root}/hw/xteink/card_bus.cpp"
    "${bn_root}/hw/xteink/display.cpp"
    "${bn_root}/hw/xteink/input.cpp"
    "${bn_root}/hw/xteink/platform.cpp"
    "${bn_root}/hw/xteink/spi_bus.cpp")
endif()

# The drivers for the parts that more than one board has (hw/parts), each only
# for the boards whose code uses it:
#   bq27220         a battery gauge
#   gt911           a touch controller
#   tca9555         an I/O expander
#   ssd1677, uc82xx panel controllers, over spi_panel_link
#   point_touch     a touch controller that reports one point
#   tps65185        the supply of a panel's high voltages
#   ds1307, pcf8563 clocks, over register_clock (above)
#   bare_i2c        an I2C bus that the firmware drives by hand, to free a bus
#                   that a part holds at start, and to switch the panel's
#                   voltages off during a crash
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

# The components that only some chips or boards need. The crash handler reads the
# processor's exception frame (xtensa or riscv). The chip's LCD unit drives the
# panels of the T5, the PaperS3, and the Metalio E-Ink 4 Plus (esp_lcd), and its
# LED PWM unit drives the front lights of the T5 and the E-Ink 4 Plus
# (esp_driver_ledc). The list depends on the chip and not on the board, because
# ESP-IDF resolves it before it reads the project's settings.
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
  # For the headers that the device code shares, such as "esp32/loop.h" and
  # "xteink/panels.h".
  PRIV_INCLUDE_DIRS "${bn_root}/hw"
  PRIV_REQUIRES ${bn_hw_requires} ${bn_hw_arch})

# The project defines bn_core after it registers the components. That works
# because CMake resolves the name only when it generates the build.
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

# Gives this code the same trace level as the portable parts (BN_TRACE_LEVEL).
# This copies only the definitions of bn_options and not its warning flags,
# because the ESP-IDF headers that this code includes would cause those warnings.
target_compile_definitions(${COMPONENT_LIB} PRIVATE
  $<TARGET_PROPERTY:bn_options,INTERFACE_COMPILE_DEFINITIONS>)

# The project file (app/firmware/CMakeLists.txt) explains the switches of each
# board.
if(BN_BOARD STREQUAL "t5")
  if(BN_GLYPH_TRIAL AND NOT BN_T5_PANEL)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_MEMORY_PANEL=1)
  endif()
  target_compile_definitions(${COMPONENT_LIB} PRIVATE
    BN_T5_FIRST_LIGHT=$<BOOL:${BN_T5_FIRST_LIGHT}> BN_T5_PANEL=$<BOOL:${BN_T5_PANEL}>
    BN_T5_VCOM_MV=${BN_T5_VCOM_MV} BN_T5_LIGHT=${BN_T5_LIGHT})
endif()

if(BN_BOARD STREQUAL "papers3")
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BN_PAPERS3_PANEL=$<BOOL:${BN_PAPERS3_PANEL}>)
endif()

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

# The linker redirects every call of ESP-IDF's panic handler to
# __wrap_esp_panic_handler (hw/esp32/crash.cpp), which saves a crash report and
# then calls the real handler.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler")
