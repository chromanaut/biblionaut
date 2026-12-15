# Desktop entry point: the application (reader::App) on the desktop hardware
# port, with the device checks that the environment requests (checks).
add_executable(biblionaut-desktop main.cpp)
# What both entry points share (app/include), included as "app/<file>.h".
target_include_directories(biblionaut-desktop PRIVATE ${PROJECT_SOURCE_DIR}/app/include)
target_link_libraries(biblionaut-desktop PRIVATE bn_checks bn_reader bn_hw_window bn_hw bn_core_runtime bn_options)
