# The desktop entry point: the application with the desktop's hardware layer.
add_executable(biblionaut-desktop main.cpp)
target_include_directories(biblionaut-desktop PRIVATE ${PROJECT_SOURCE_DIR}/app/include)
target_link_libraries(biblionaut-desktop PRIVATE bn_checks bn_app bn_hw_window bn_hw bn_core_runtime bn_options)
