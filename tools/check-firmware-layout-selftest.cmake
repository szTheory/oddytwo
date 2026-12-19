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
set(_p2bin "${_hello_build_dir}/work/asl-releases/p2bin")
if(NOT EXISTS "${_p2bin}")
  message(FATAL_ERROR "HELLO_BUILD_DIR must contain the pinned p2bin: ${_p2bin}")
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

# assemble_firmware_case(<label> <source>): assemble a synthetic firmware source
# and extract its 1024-byte image so the FIRMWARE-dependent checker section can
# be exercised.
function(assemble_firmware_case label source)
  assemble_case("${label}" "${source}")
  execute_process(
    COMMAND "${_p2bin}" "${label}.p" "${label}.bin" -r 0-1023
    WORKING_DIRECTORY "${WORK_DIR}/${label}"
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _output
    ERROR_VARIABLE _error
  )
  if(NOT _result EQUAL 0)
    message(FATAL_ERROR "self-test ${label}: image extraction failed:\n${_output}${_error}")
  endif()
endfunction()

# run_case(<label> <expect pass|fail> <expected message fragment or empty>
#          [<firmware image>])
function(run_case label expect fragment)
  set(_firmware_argument "")
  if(ARGC GREATER 3)
    set(_firmware_argument "-DFIRMWARE=${ARGV3}")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}"
      "-DLISTING=${WORK_DIR}/${label}/${label}.lst"
      ${_firmware_argument}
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

# The FIRMWARE-dependent section proves the entry encodings, symbol ranges,
# occurrence counts, IRAM map and MOVP boundaries. Assemble a synthetic image
# that satisfies every check, then flip one entry operand and require rejection,
# so a regression that turns that section into a no-op cannot pass this test.
string(CONCAT _firmware_case_source
  "\tcpu\t8048\n"
  "\torg\t044h\n\tdb\t04h,97h\n"
  "\torg\t096h\n\tdb\t00h\n"
  "\torg\t0E5h\n\tdb\t83h\n"
  "\torg\t0F0h\n\tdb\t0B9h,96h,04h,0CFh\n"
  "\torg\t100h\n\tdb\t0B8h,0A7h,0B8h,0AAh,0B8h,0AAh\n"
  "\torg\t1A2h\n\tdb\t04h,46h\n"
  "\torg\t20Bh\n\tdb\t0B8h,0A1h,80h\n"
  "\torg\t217h\n\tdb\t0B8h,0A2h,80h,0B8h,3Dh,0A0h\n"
  "\torg\t300h\n\tdb\t0D3h,2Eh,94h,0Ah,23h,08h,23h,28h,0B9h,0AAh\n"
  "\torg\t3EAh\n\tdb\t24h,0A4h\n"
  "\n"
  "SOUND_STEP\tequ\t024h\n"
  "SOUND_REMAINING\tequ\t025h\n"
  "SOUND_DURATION\tequ\t026h\n"
  "SOUND_TONE0\tequ\t027h\n"
  "SOUND_TONE1\tequ\t028h\n"
  "SOUND_TONE2\tequ\t029h\n"
  "SOUND_CONTROL\tequ\t02Ah\n"
  "SOUND_DISPATCH_COUNT\tequ\t02Bh\n"
  "SOUND_SELECTOR\tequ\t02Ch\n"
  "SOUND_SAVED_A\tequ\t02Dh\n"
  "SOUND_PLAYSOUND_BODY\tequ\t046h\n"
  "SOUND_IRQ_BODY\tequ\t097h\n"
  "SOUND_TUNE_TABLE\tequ\t077h\n"
  "COLLISION_PRINTCHAR_BODY\tequ\t01A4h\n"
  "FRAME_IRQ_SOUND_CHECK\tequ\t0300h\n"
  "COLLISION_SNAPSHOT_STORE\tequ\t0217h\n"
)
assemble_firmware_case(firmware_match "${_firmware_case_source}")
run_case(firmware_match pass "" "${WORK_DIR}/firmware_match/firmware_match.bin")

# The playsound entry at 01A2h must load the body's low byte. Change only that
# operand and require the checker to reject it, proving the FIRMWARE path runs.
string(REPLACE "\tdb\t04h,46h" "\tdb\t04h,47h"
  _firmware_wrong_source "${_firmware_case_source}")
assemble_firmware_case(firmware_wrong_entry "${_firmware_wrong_source}")
run_case(firmware_wrong_entry fail "playsound entry operand"
  "${WORK_DIR}/firmware_wrong_entry/firmware_wrong_entry.bin")

# The record terminator at 0x96 must be 00h. Change only that byte and require
# the Phase 15 terminator check to reject it.
string(REPLACE "\tdb\t00h\n" "\tdb\t01h\n"
  _firmware_wrong_terminator_source "${_firmware_case_source}")
assemble_firmware_case(firmware_wrong_terminator "${_firmware_wrong_terminator_source}")
run_case(firmware_wrong_terminator fail "tune record terminator"
  "${WORK_DIR}/firmware_wrong_terminator/firmware_wrong_terminator.bin")

# The parser range 0x97-0xE5 may contain no RETR. Emit 93h at 0x97 and require
# the range-scoped check to reject it.
string(REPLACE "\torg\t096h\n\tdb\t00h\n"
  "\torg\t096h\n\tdb\t00h\n\torg\t097h\n\tdb\t93h\n"
  _firmware_wrong_retr_source "${_firmware_case_source}")
assemble_firmware_case(firmware_wrong_retr "${_firmware_wrong_retr_source}")
run_case(firmware_wrong_retr fail "no RETR in the sound parser"
  "${WORK_DIR}/firmware_wrong_retr/firmware_wrong_retr.bin")

# The 24-shift guard must reject every plausible bit-2 immediate, not only the
# current literals. Plant 23 14 and require the broadened MOV path to name it.
string(REPLACE "\torg\t3EAh" "\torg\t390h\n\tdb\t23h,14h\n\torg\t3EAh"
  _firmware_wrong_mov_shift_source "${_firmware_case_source}")
assemble_firmware_case(firmware_wrong_mov_shift "${_firmware_wrong_mov_shift_source}")
run_case(firmware_wrong_mov_shift fail "no MOV A 24-shift enable"
  "${WORK_DIR}/firmware_wrong_mov_shift/firmware_wrong_mov_shift.bin")

# The ORL A form is checked independently. Plant 43 1C at a spare offset.
string(REPLACE "\torg\t3EAh" "\torg\t390h\n\tdb\t43h,1Ch\n\torg\t3EAh"
  _firmware_wrong_orl_shift_source "${_firmware_case_source}")
assemble_firmware_case(firmware_wrong_orl_shift "${_firmware_wrong_orl_shift_source}")
run_case(firmware_wrong_orl_shift fail "no ORL A 24-shift enable"
  "${WORK_DIR}/firmware_wrong_orl_shift/firmware_wrong_orl_shift.bin")

# Byte-aligned occurrence checks must ignore a half-byte-shifted lookalike.
# Plant 09h,30h so "93" appears at an odd character offset inside the parser
# range, and 0Bh,8Ah,7Fh so "b8a7" appears at an odd offset elsewhere. Both
# checks must still pass because neither lookalike starts on a byte boundary.
string(REPLACE "\torg\t0E5h\n\tdb\t83h\n"
  "\torg\t097h\n\tdb\t09h,30h\n\torg\t380h\n\tdb\t0Bh,8Ah,7Fh\n\torg\t0E5h\n\tdb\t83h\n"
  _firmware_odd_offset_source "${_firmware_case_source}")
assemble_firmware_case(firmware_odd_offset "${_firmware_odd_offset_source}")
run_case(firmware_odd_offset pass ""
  "${WORK_DIR}/firmware_odd_offset/firmware_odd_offset.bin")

message(STATUS "firmware layout checker self-test passed")
