# bn-bundle: builds a book's bundle with the code the firmware uses, prints
# what a bundle holds, and prints a chapter of one as text or writes a
# chapter from that text. It also prints which characters a book's chapters
# use, and which of them a fonts image lacks, and where the book viewer keeps
# a book's bundle on a card.
add_executable(bn-bundle chapter.cpp characters.cpp import.cpp main.cpp)
# Sources include the tools' shared headers as "support/<file>.h".
target_include_directories(bn-bundle PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(bn-bundle PRIVATE bn_host_files bn_reader bn_layout bn_epub bn_draw bn_core bn_options)
