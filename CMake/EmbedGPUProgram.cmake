# Embed validated SPIR-V words so deployment needs no shader paths.
file(READ "${BINARY}" code HEX)
string(REGEX REPLACE "(..)(..)(..)(..)" "0x\\4\\3\\2\\1,\n" words "${code}")
file(WRITE "${HEADER}" "${words}")
