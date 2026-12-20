# Writes a table and its identifier as C++ constants.
#
#   cmake -DIN=table.bnhy -DOUT=table_bytes.inc -P bytes.cmake
file(READ "${IN}" hex HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1, " bytes "${hex}")
# CMake's regular expressions have no repetition count, so the script
# writes out the pattern for one byte sixteen times.
string(REPEAT "0x[0-9a-f][0-9a-f], " 16 line)
string(REGEX REPLACE "(${line})" "\\1\n" bytes "${bytes}")
string(REPLACE " \n" "\n" bytes "${bytes}")
string(STRIP "${bytes}" bytes)
get_filename_component(name "${IN}" NAME)
file(SHA256 "${IN}" hash)
string(SUBSTRING "${hash}" 0 8 id)
file(WRITE "${OUT}" "// ${name}, written by bytes.cmake. Not to be edited.\n"
     "constexpr std::uint32_t kTableId = 0x${id}U;\n"
     "constexpr std::uint8_t kTable[] = {\n${bytes}\n};\n")
