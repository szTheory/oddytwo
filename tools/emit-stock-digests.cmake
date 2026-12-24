if(NOT DEFINED FIXTURE_DIR OR FIXTURE_DIR STREQUAL "" OR
   NOT DEFINED OUTPUT OR OUTPUT STREQUAL "")
  message(FATAL_ERROR "FIXTURE_DIR and OUTPUT are required")
endif()

set(_bios "${FIXTURE_DIR}/o2rom.bin")
set(_charset "${FIXTURE_DIR}/charset_i8244.bin")
foreach(_media_path IN ITEMS "${_bios}" "${_charset}")
  if(NOT EXISTS "${_media_path}" OR IS_DIRECTORY "${_media_path}")
    message(FATAL_ERROR "missing stock fixture input: ${_media_path}")
  endif()
endforeach()

file(SIZE "${_bios}" _bios_size)
file(SIZE "${_charset}" _charset_size)
if(NOT _bios_size EQUAL 1024)
  message(FATAL_ERROR "stock BIOS fixture extent is ${_bios_size}, expected 1024")
endif()
if(NOT _charset_size EQUAL 512)
  message(FATAL_ERROR "stock charset fixture extent is ${_charset_size}, expected 512")
endif()

file(SHA256 "${_bios}" _bios_digest)
file(SHA256 "${_charset}" _charset_digest)
string(REGEX REPLACE "(..)" "0x\\1," _bios_digest "${_bios_digest}")
string(REGEX REPLACE "(..)" "0x\\1," _charset_digest "${_charset_digest}")

file(WRITE "${OUTPUT}"
  "#ifndef ODDYTWO_STOCK_TEST_DIGESTS_H\n"
  "#define ODDYTWO_STOCK_TEST_DIGESTS_H\n"
  "/* Generated at build time from the synthetic stock fixtures. Test-only. */\n"
  "#define ODDYTWO_STOCK_BIOS_DIGEST {${_bios_digest}}\n"
  "#define ODDYTWO_STOCK_CHARSET_DIGEST {${_charset_digest}}\n"
  "#endif\n")
