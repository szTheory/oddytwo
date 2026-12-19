cmake_minimum_required(VERSION 3.21)

# Planted-failure self-test for check-firmware-layout.cmake.
#
# The layout checker must reject overlapping emitted-byte ranges and ranges past
# the 1024-byte extent, and it must not miss the bytes AS wraps onto continuation
# lines. Each case below assembles a throwaway `cpu 8048` source with the pinned
# AS and asserts the checker's verdict, including that it fails for the intended
# reason rather than by accident.
#
# Usage:
#   cmake -DWORK_DIR=<build dir> -DHELLO_BUILD_DIR=<hello build dir>
#         -P tools/check-firmware-layout-selftest.cmake

if(NOT DEFINED WORK_DIR OR WORK_DIR STREQUAL "")
  message(FATAL_ERROR "WORK_DIR is required")
endif()
if(NOT DEFINED HELLO_BUILD_DIR OR HELLO_BUILD_DIR STREQUAL "")
  message(FATAL_ERROR "HELLO_BUILD_DIR is required")
endif()
get_filename_component(_checker "${CMAKE_CURRENT_LIST_FILE}" DIRECTORY)
set(_checker "${_checker}/check-firmware-layout.cmake")
get_filename_component(WORK_DIR "${WORK_DIR}" ABSOLUTE)
file(MAKE_DIRECTORY "${WORK_DIR}")
get_filename_component(_hello_build_dir "${HELLO_BUILD_DIR}" ABSOLUTE)
set(_asl "${_hello_build_dir}/work/asl-releases/asl")
if(NOT EXISTS "${_asl}")
  message(FATAL_ERROR "HELLO_BUILD_DIR must contain the pinned asl: ${_asl}")
endif()

function(assemble_case label source)
  file(MAKE_DIRECTORY "${WORK_DIR}/${label}")
  file(WRITE "${WORK_DIR}/${label}/${label}.a48" "${source}")
  execute_process(
    COMMAND "${_asl}" -q -L "${label}.a48"
    WORKING_DIRECTORY "${WORK_DIR}/${label}"
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _output
    ERROR_VARIABLE _error
  )
  if(NOT _result EQUAL 0)
    message(FATAL_ERROR "self-test ${label}: assembly failed:\n${_output}${_error}")
  endif()
endfunction()

# run_case(<label> <expect pass|fail> <expected message fragment or empty>)
function(run_case label expect fragment)
  execute_process(
    COMMAND "${CMAKE_COMMAND}"
      "-DLISTING=${WORK_DIR}/${label}/${label}.lst"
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
    if(NOT fragment STREQUAL "")
      string(FIND "${text}" "${fragment}" position)
      if(position EQUAL -1)
        message(FATAL_ERROR "self-test ${label}: accepted but did not report '${fragment}':\n${text}")
      endif()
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

# Two disjoint org regions: the checker must accept the layout.
assemble_case(valid "\tcpu\t8048\n\torg\t0\n\tdb\t01h,02h,03h,04h\n\torg\t10h\n\tdb\t05h,06h\n")
run_case(valid pass "")

# The second region starts inside the first: AS accepts it silently, so the
# checker must name the overlap.
assemble_case(overlap "\tcpu\t8048\n\torg\t0\n\tdb\t01h,02h,03h,04h\n\torg\t2\n\tdb\t05h,06h\n")
run_case(overlap fail "overlap")

# Code placed at 0400h is filtered out by p2bin while the image still measures
# 1024 bytes; the listing is the only place the checker can see the extent.
assemble_case(extent "\tcpu\t8048\n\torg\t0400h\n\tdb\t01h\n")
run_case(extent fail "extent")

# A 100-byte db wraps onto continuation lines with no NN/ prefix. Missing those
# bytes would hide an overlap, so the checker must count all 100 and pass. Assert
# the reported maximum address (0x63) so a parser that dropped continuation
# lines -- which would still pass the no-overlap and extent checks -- cannot
# satisfy this case vacuously.
set(_wrapped_bytes "")
foreach(index RANGE 0 99)
  math(EXPR _value "${index}" OUTPUT_FORMAT HEXADECIMAL)
  string(REGEX REPLACE "^0x" "" _value "${_value}")
  string(LENGTH "${_value}" _length)
  if(_length EQUAL 1)
    set(_value "0${_value}")
  endif()
  if(_wrapped_bytes STREQUAL "")
    set(_wrapped_bytes "${_value}h")
  else()
    string(APPEND _wrapped_bytes ",${_value}h")
  endif()
endforeach()
assemble_case(wrapped "\tcpu\t8048\n\torg\t0\n\tdb\t${_wrapped_bytes}\n")
run_case(wrapped pass "maximum address 0x63")

# A listing with no emitted bytes must fail closed, not pass vacuously.
assemble_case(empty "\tcpu\t8048\n\t; no emitted bytes\n")
run_case(empty fail "no emitted-byte ranges")

message(STATUS "firmware layout checker self-test passed")
