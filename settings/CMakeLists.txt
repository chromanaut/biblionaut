# settings: what the library and the book viewer both show or save about the
# device and the reader's choices: the settings file, the device's menu and the
# clock's, About and its license texts, the battery's level, and the rows of
# reading statistics.
#
# It links neither the library nor the reader, so nothing here can depend on
# either screen.
add_library(bn_settings STATIC
  src/about.cpp
  src/battery_level.cpp
  src/clock_menu.cpp
  src/device_menu.cpp
  src/device_settings.cpp
  src/license_page.cpp
  src/license_texts.cpp
  src/reader_settings.cpp
  src/settings_file.cpp
  src/settings_keeper.cpp
  src/settings_session.cpp
  src/stats_rows.cpp
  src/version.cpp)
target_include_directories(bn_settings PUBLIC include)
# Writes the license texts that the About list shows as the tables that
# license_texts.cpp compiles in (third_party/licenses/texts.cmake). The build
# looks for new texts each time it runs.
set(bn_license_dir "${CMAKE_CURRENT_BINARY_DIR}/licenses")
set(bn_license_texts "${BN_ROOT}/third_party/licenses/about")
file(GLOB bn_license_files CONFIGURE_DEPENDS "${bn_license_texts}/*.txt")
set(bn_license_tables "")
foreach(table bytes paragraphs numbers names)
  list(APPEND bn_license_tables "${bn_license_dir}/license_${table}.inc")
endforeach()
add_custom_command(
  OUTPUT ${bn_license_tables}
  COMMAND "${CMAKE_COMMAND}" "-DTEXTS=${bn_license_texts}" "-DBYTES=${bn_license_dir}/license_bytes.inc"
          "-DPARAGRAPHS=${bn_license_dir}/license_paragraphs.inc" "-DNUMBERS=${bn_license_dir}/license_numbers.inc"
          "-DNAMES=${bn_license_dir}/license_names.inc" -P "${BN_ROOT}/third_party/licenses/texts.cmake"
  DEPENDS ${bn_license_files} "${BN_ROOT}/third_party/licenses/texts.cmake"
  COMMENT "Writing the license texts that the About list shows"
  VERBATIM)
target_sources(bn_settings PRIVATE ${bn_license_tables})
set_source_files_properties(src/license_texts.cpp PROPERTIES INCLUDE_DIRECTORIES "${bn_license_dir}")
# Writes the version header (settings/version.h). This target runs at every build,
# but rewrites the header only when the version changes. Only version.cpp includes
# it, so a new commit recompiles one file.
set(bn_version_dir "${CMAKE_CURRENT_BINARY_DIR}/version")
add_custom_target(bn_version
  COMMAND "${CMAKE_COMMAND}" "-DBN_ROOT=${BN_ROOT}" "-DBN_GIT=${GIT_EXECUTABLE}" "-DBN_RELEASE=${BN_VERSION_BASE}"
          "-DBN_HEADER=${bn_version_dir}/build_version.h" -P "${BN_ROOT}/cmake/write_version.cmake"
  BYPRODUCTS "${bn_version_dir}/build_version.h"
  COMMENT "Reading the current commit"
  VERBATIM)
add_dependencies(bn_settings bn_version)
set_source_files_properties(src/version.cpp PROPERTIES INCLUDE_DIRECTORIES "${bn_version_dir}")
target_link_libraries(bn_settings
  PUBLIC bn_books bn_core bn_draw bn_layout bn_epub bn_ui
  PRIVATE bn_options)
