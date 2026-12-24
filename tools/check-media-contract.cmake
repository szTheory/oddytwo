if(NOT DEFINED API_EXECUTABLE OR API_EXECUTABLE STREQUAL "" OR
   NOT DEFINED SHIM OR SHIM STREQUAL "" OR
   NOT DEFINED CARTRIDGE OR CARTRIDGE STREQUAL "" OR
   NOT DEFINED CHARACTER OR CHARACTER STREQUAL "")
  message(FATAL_ERROR "API_EXECUTABLE, SHIM, CARTRIDGE and CHARACTER are required")
endif()

foreach(_media_path IN ITEMS
    "${API_EXECUTABLE}" "${SHIM}" "${CARTRIDGE}" "${CHARACTER}")
  if(NOT EXISTS "${_media_path}" OR IS_DIRECTORY "${_media_path}")
    message(FATAL_ERROR "missing media_contract input: ${_media_path}")
  endif()
endforeach()

file(SIZE "${SHIM}" _shim_size)
file(SIZE "${CARTRIDGE}" _cartridge_size)
file(SIZE "${CHARACTER}" _character_size)
if(NOT _shim_size EQUAL 1024)
  message(FATAL_ERROR "shim fixture extent is ${_shim_size}, expected 1024")
endif()
if(NOT _cartridge_size EQUAL 2048)
  message(FATAL_ERROR "cartridge fixture extent is ${_cartridge_size}, expected 2048")
endif()
if(NOT _character_size EQUAL 512)
  message(FATAL_ERROR "character fixture extent is ${_character_size}, expected 512")
endif()

file(SHA256 "${SHIM}" _shim_digest)
file(SHA256 "${CARTRIDGE}" _cartridge_digest)
file(SHA256 "${CHARACTER}" _character_digest)

execute_process(
  COMMAND "${API_EXECUTABLE}" media_contract
          "${SHIM}" "${CARTRIDGE}" "${CHARACTER}"
          "${_shim_digest}" "${_cartridge_digest}" "${_character_digest}"
  RESULT_VARIABLE _media_result
  OUTPUT_VARIABLE _media_output
  ERROR_VARIABLE _media_error)
if(NOT _media_result EQUAL 0)
  message(FATAL_ERROR
    "media_contract failed (${_media_result}): ${_media_output}${_media_error}")
endif()
