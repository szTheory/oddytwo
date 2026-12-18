cmake_minimum_required(VERSION 3.21)

# Planted-failure self-test for check-character-fixture.cmake.
#
# The fixture checker compares two independently emitted images, so a broken
# comparison would accept everything silently. Each case below writes a
# throwaway pair into WORK_DIR and asserts the checker's verdict, including
# that it fails for the intended reason rather than by accident.
#
# Usage: cmake -DWORK_DIR=<build dir> -P tools/check-character-fixture-selftest.cmake

if(NOT DEFINED WORK_DIR OR WORK_DIR STREQUAL "")
  message(FATAL_ERROR "WORK_DIR is required")
endif()
get_filename_component(_checker "${CMAKE_CURRENT_LIST_FILE}" DIRECTORY)
set(_checker "${_checker}/check-character-fixture.cmake")
get_filename_component(WORK_DIR "${WORK_DIR}" ABSOLUTE)
file(MAKE_DIRECTORY "${WORK_DIR}")

set(_cartridge_size 2048)
set(_table_size 512)
string(REPEAT "A" ${_cartridge_size} _cartridge)
string(REPEAT "B" ${_table_size} _table)

# run_case(<label> <expect pass|fail> <expected message fragment or empty>)
function(run_case label expect fragment)
  execute_process(
    COMMAND "${CMAKE_COMMAND}"
      "-DCHARACTER_DIR=${WORK_DIR}/${label}"
      "-DREBUILT_DIR=${WORK_DIR}/${label}-rebuilt"
      -P "${_checker}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
  )
  set(text "${output}${error}")
  if(expect STREQUAL "pass")
    if(NOT result EQUAL 0)
      message(FATAL_ERROR "self-test ${label}: expected success, got:\n${text}")
    endif()
  else()
    if(result EQUAL 0)
      message(FATAL_ERROR "self-test ${label}: expected rejection, but the checker accepted it")
    endif()
    if(NOT fragment STREQUAL "")
      string(FIND "${text}" "${fragment}" position)
      if(position EQUAL -1)
        message(FATAL_ERROR "self-test ${label}: rejected for the wrong reason:\n${text}")
      endif()
    endif()
  endif()
  message(STATUS "self-test ${label}: ${expect} as intended")
endfunction()

function(write_pair label cartridge table rebuilt_cartridge rebuilt_table)
  foreach(suffix "" "-rebuilt")
    file(MAKE_DIRECTORY "${WORK_DIR}/${label}${suffix}")
  endforeach()
  file(WRITE "${WORK_DIR}/${label}/character-cartridge.bin" "${cartridge}")
  file(WRITE "${WORK_DIR}/${label}/character-table.bin" "${table}")
  file(WRITE "${WORK_DIR}/${label}-rebuilt/character-cartridge.bin" "${rebuilt_cartridge}")
  file(WRITE "${WORK_DIR}/${label}-rebuilt/character-table.bin" "${rebuilt_table}")
endfunction()

write_pair(identical "${_cartridge}" "${_table}" "${_cartridge}" "${_table}")
run_case(identical pass "")

# Same extent, one byte different: the comparison itself must notice.
string(SUBSTRING "${_cartridge}" 0 2047 _cartridge_short)
write_pair(different "${_cartridge}" "${_table}" "${_cartridge_short}C" "${_table}")
run_case(different fail "differ")

# A truncated image must fail on extent before any byte comparison.
write_pair(short "${_cartridge}" "${_table}" "${_cartridge_short}" "${_table}")
run_case(short fail "extents")

# A missing image must be named as missing, not compared as empty.
write_pair(missing "${_cartridge}" "${_table}" "${_cartridge}" "${_table}")
file(REMOVE "${WORK_DIR}/missing-rebuilt/character-table.bin")
run_case(missing fail "missing generated character fixture")

message(STATUS "character fixture checker self-test passed")
