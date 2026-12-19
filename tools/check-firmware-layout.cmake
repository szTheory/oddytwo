# Prove the replacement firmware layout from the assembled listing.
#
# AS accepts overlapping `org` regions silently, and `p2bin -r 0-1023` filters
# out-of-range bytes while still producing a 1024-byte image. The listing is the
# only artifact that shows the second write and the dropped tail, so this checker
# parses the `-L` listing instead of trusting the binary extent. There is no
# warning or silent-skip path: a listing that cannot be parsed fails closed.
#
# Usage:
#   cmake -DLISTING=<joystick.lst> [-DFIRMWARE=<collision-firmware.bin>]
#         [-DRESULT=<firmware-layout.txt>] -P tools/check-firmware-layout.cmake

cmake_minimum_required(VERSION 3.21)

if(NOT DEFINED LISTING OR LISTING STREQUAL "")
  message(FATAL_ERROR "Set LISTING to the assembled Macroassembler AS .lst listing")
endif()
if(NOT EXISTS "${LISTING}" OR IS_DIRECTORY "${LISTING}")
  message(FATAL_ERROR "Set LISTING to an existing assembled .lst listing; missing: ${LISTING}")
endif()

set(_has_firmware FALSE)
if(DEFINED FIRMWARE AND NOT FIRMWARE STREQUAL "")
  if(NOT EXISTS "${FIRMWARE}" OR IS_DIRECTORY "${FIRMWARE}")
    message(FATAL_ERROR "Set FIRMWARE to an existing 1024-byte image; missing: ${FIRMWARE}")
  endif()
  file(SIZE "${FIRMWARE}" _firmware_extent)
  if(NOT _firmware_extent EQUAL 1024)
    message(FATAL_ERROR "Set FIRMWARE to a 1024-byte image; observed extent ${_firmware_extent}")
  endif()
  set(_has_firmware TRUE)
endif()

set(_has_result FALSE)
if(DEFINED RESULT AND NOT RESULT STREQUAL "")
  set(_has_result TRUE)
endif()
if(_has_result AND NOT _has_firmware)
  message(FATAL_ERROR "Set FIRMWARE to the image the RESULT record describes")
endif()

# Strip leading zeroes from a zero-padded decimal start so it can be compared
# numerically after the lexicographic sort.
function(firmware_strip_zeroes value out_value)
  string(REGEX REPLACE "^0+" "" _stripped "${value}")
  if(_stripped STREQUAL "")
    set(_stripped "0")
  endif()
  set(${out_value} "${_stripped}" PARENT_SCOPE)
endfunction()

# OUTPUT_FORMAT HEXADECIMAL already yields a lowercase 0x-prefixed string.
function(firmware_format_hex value out_value)
  math(EXPR _hex "${value}" OUTPUT_FORMAT HEXADECIMAL)
  set(${out_value} "${_hex}" PARENT_SCOPE)
endfunction()

function(firmware_hex_byte value out_value)
  math(EXPR _number "${value}")
  math(EXPR _hex "${_number}" OUTPUT_FORMAT HEXADECIMAL)
  string(REGEX REPLACE "^0x" "" _hex "${_hex}")
  string(LENGTH "${_hex}" _length)
  if(_length EQUAL 1)
    set(_hex "0${_hex}")
  endif()
  set(${out_value} "${_hex}" PARENT_SCOPE)
endfunction()

# Look up a symbol by exact name in the parsed two-column symbol table. AS packs
# two `NAME : VALUE` entries per line, so the second column is not at the line
# start; exact-name equality also keeps the body/table labels and every
# VDC_SOUND_* symbol out of the IRAM-map selection.
function(firmware_symbol_value name out_value)
  set(_found "")
  foreach(_entry IN LISTS _firmware_symbol_values)
    string(FIND "${_entry}" "${name}=" _position)
    if(_position EQUAL 0)
      string(LENGTH "${name}=" _prefix_length)
      string(SUBSTRING "${_entry}" ${_prefix_length} -1 _found)
      break()
    endif()
  endforeach()
  set(${out_value} "${_found}" PARENT_SCOPE)
endfunction()

function(firmware_symbol_number name out_value)
  firmware_symbol_value("${name}" _hex)
  if(_hex STREQUAL "")
    set(${out_value} "" PARENT_SCOPE)
    return()
  endif()
  math(EXPR _number "0x${_hex}")
  set(${out_value} "${_number}" PARENT_SCOPE)
endfunction()

function(firmware_require_symbol name minimum maximum out_value)
  firmware_symbol_number("${name}" _value)
  if(_value STREQUAL "")
    message(FATAL_ERROR "firmware layout: required symbol ${name} is missing from the listing symbol table")
  endif()
  if(_value LESS minimum OR _value GREATER maximum)
    firmware_format_hex("${_value}" _value_hex)
    message(FATAL_ERROR
      "firmware layout: symbol ${name} is at ${_value_hex}, outside the required range")
  endif()
  set(${out_value} "${_value}" PARENT_SCOPE)
endfunction()

function(firmware_expect_byte offset expected label)
  math(EXPR _character_offset "${offset} * 2")
  string(SUBSTRING "${_firmware_hex}" ${_character_offset} 2 _observed)
  if(NOT _observed STREQUAL expected)
    firmware_format_hex("${offset}" _offset_hex)
    message(FATAL_ERROR
      "firmware layout: ${label} at ${_offset_hex}: expected ${expected}, observed ${_observed}")
  endif()
endfunction()

function(firmware_forbid_byte offset forbidden label)
  math(EXPR _character_offset "${offset} * 2")
  string(SUBSTRING "${_firmware_hex}" ${_character_offset} 2 _observed)
  if(_observed STREQUAL forbidden)
    firmware_format_hex("${offset}" _offset_hex)
    message(FATAL_ERROR
      "firmware layout: ${label}: forbidden opcode ${forbidden} at ${_offset_hex}")
  endif()
endfunction()

# Count byte-aligned matches in a lowercase hex image. A regex over the
# continuous hex string can match a half-byte-shifted lookalike, so scan only
# even character offsets. The first-character filter keeps the scan cheap for
# the literal-leading patterns this checker uses.
function(firmware_count_aligned_hex hex pattern out_count out_first)
  string(LENGTH "${hex}" _hex_length)
  string(SUBSTRING "${pattern}" 0 1 _pattern_first)
  set(_filter_first FALSE)
  if(_pattern_first MATCHES "^[0-9a-f]$")
    set(_filter_first TRUE)
  endif()
  set(_count 0)
  set(_first -1)
  set(_offset 0)
  while(_offset LESS _hex_length)
    set(_try TRUE)
    if(_filter_first)
      string(SUBSTRING "${hex}" ${_offset} 1 _hex_first)
      if(NOT _hex_first STREQUAL _pattern_first)
        set(_try FALSE)
      endif()
    endif()
    if(_try)
      string(SUBSTRING "${hex}" ${_offset} -1 _suffix)
      if(_suffix MATCHES "^(${pattern})")
        math(EXPR _count "${_count} + 1")
        if(_first EQUAL -1)
          set(_first "${_offset}")
        endif()
      endif()
    endif()
    math(EXPR _offset "${_offset} + 2")
  endwhile()
  set(${out_count} "${_count}" PARENT_SCOPE)
  set(${out_first} "${_first}" PARENT_SCOPE)
endfunction()

function(firmware_count_aligned pattern out_count out_first)
  firmware_count_aligned_hex("${_firmware_hex}" "${pattern}" _count _first)
  set(${out_count} "${_count}" PARENT_SCOPE)
  set(${out_first} "${_first}" PARENT_SCOPE)
endfunction()

function(firmware_expect_occurrences pattern expected label)
  firmware_count_aligned("${pattern}" _count _first)
  if(NOT _count EQUAL expected)
    message(FATAL_ERROR
      "firmware layout: ${label}: expected ${expected} occurrence(s) of ${pattern}, observed ${_count}")
  endif()
endfunction()

function(firmware_expect_at_least pattern minimum label)
  firmware_count_aligned("${pattern}" _count _first)
  if(_count LESS minimum)
    message(FATAL_ERROR
      "firmware layout: ${label}: expected at least ${minimum} occurrence(s) of ${pattern}, observed ${_count}")
  endif()
endfunction()

function(firmware_expect_single_at pattern offset label)
  firmware_count_aligned("${pattern}" _count _character_offset)
  if(NOT _count EQUAL 1)
    message(FATAL_ERROR
      "firmware layout: ${label}: expected 1 occurrence(s) of ${pattern}, observed ${_count}")
  endif()
  math(EXPR _observed_offset "${_character_offset} / 2")
  if(NOT _observed_offset EQUAL offset)
    firmware_format_hex("${offset}" _expected_hex)
    firmware_format_hex("${_observed_offset}" _observed_hex)
    message(FATAL_ERROR
      "firmware layout: ${label}: expected at ${_expected_hex}, observed at ${_observed_hex}")
  endif()
endfunction()

# Count a byte pattern inside an inclusive byte range. Byte offsets become
# character offsets because _firmware_hex is lowercase hexadecimal, and the
# slice is end - start + 1 whole bytes so a match cannot straddle the range.
function(firmware_expect_occurrences_in_range start end pattern expected label)
  math(EXPR _range_character_offset "${start} * 2")
  math(EXPR _range_byte_count "${end} - ${start} + 1")
  math(EXPR _range_character_count "${_range_byte_count} * 2")
  string(SUBSTRING "${_firmware_hex}" ${_range_character_offset} ${_range_character_count} _range_hex)
  firmware_count_aligned_hex("${_range_hex}" "${pattern}" _count _first)
  if(NOT _count EQUAL expected)
    firmware_format_hex("${start}" _start_hex)
    firmware_format_hex("${end}" _end_hex)
    message(FATAL_ERROR
      "firmware layout: ${label}: expected ${expected} occurrence(s) of ${pattern} in ${_start_hex}..${_end_hex}, observed ${_count}")
  endif()
endfunction()

# Parse the listing once: emitted-byte ranges before the symbol table, then the
# symbol table entries. A source or wrapped continuation line is
# `[NN/]ADDR : bytes`; the byte field ends at a tab (source text) or the line
# end, so split there and keep only a field that is a run of two-hex-digit bytes.
file(STRINGS "${LISTING}" _firmware_listing_lines)
set(_firmware_ranges)
set(_firmware_symbol_values)
set(_firmware_in_symbols FALSE)
foreach(_line IN LISTS _firmware_listing_lines)
  if(_firmware_in_symbols)
    string(REGEX MATCHALL "[*]? ?[A-Za-z_][A-Za-z0-9_]* *: *[0-9A-Fa-f]+" _pairs "${_line}")
    foreach(_pair IN LISTS _pairs)
      if(_pair MATCHES "^[*]? ?([A-Za-z_][A-Za-z0-9_]*) *: *([0-9A-Fa-f]+)$")
        list(APPEND _firmware_symbol_values "${CMAKE_MATCH_1}=${CMAKE_MATCH_2}")
      endif()
    endforeach()
    continue()
  endif()
  if(_line MATCHES "Symbol Table")
    set(_firmware_in_symbols TRUE)
    continue()
  endif()
  string(FIND "${_line}" "\t" _tab_position)
  if(_tab_position GREATER -1)
    string(SUBSTRING "${_line}" 0 ${_tab_position} _code)
  else()
    set(_code "${_line}")
  endif()
  if(NOT _code MATCHES "^ *(\\([0-9]+\\) +)?([0-9]+/)? *([0-9A-Fa-f]+) *: *(.*)$")
    continue()
  endif()
  set(_address "${CMAKE_MATCH_3}")
  set(_byte_field "${CMAKE_MATCH_4}")
  string(STRIP "${_byte_field}" _byte_field)
  if(_byte_field STREQUAL "")
    continue()
  endif()
  if(_byte_field MATCHES "^=")
    continue()
  endif()
  if(NOT _byte_field MATCHES "^([0-9A-Fa-f][0-9A-Fa-f] *)+$")
    continue()
  endif()
  string(REGEX MATCHALL "[0-9A-Fa-f][0-9A-Fa-f]" _byte_list "${_byte_field}")
  list(LENGTH _byte_list _byte_count)
  if(_byte_count LESS 1)
    continue()
  endif()
  math(EXPR _start "0x${_address}")
  math(EXPR _end "${_start} + ${_byte_count}")
  string(LENGTH "${_start}" _start_length)
  math(EXPR _padding "10 - ${_start_length}")
  string(REPEAT "0" ${_padding} _zeroes)
  list(APPEND _firmware_ranges "${_zeroes}${_start}:${_end}")
endforeach()

if(NOT _firmware_ranges)
  message(FATAL_ERROR "firmware layout: no emitted-byte ranges were parsed from ${LISTING}")
endif()

# Lexicographic sort on zero-padded decimal starts is numeric. Do not use
# COMPARE NATURAL on hex-leading strings: it sorts by the leading digits only.
list(SORT _firmware_ranges)
list(LENGTH _firmware_ranges _range_count)

set(_previous_end -1)
set(_maximum_end 0)
foreach(_range IN LISTS _firmware_ranges)
  string(REPLACE ":" ";" _range_parts "${_range}")
  list(GET _range_parts 0 _padded_start)
  list(GET _range_parts 1 _range_end)
  firmware_strip_zeroes("${_padded_start}" _range_start)
  if(_range_start LESS _previous_end)
    firmware_format_hex("${_range_start}" _start_hex)
    firmware_format_hex("${_previous_end}" _previous_hex)
    message(FATAL_ERROR
      "firmware layout overlap: emitted range at ${_start_hex} starts before the previous range ends at ${_previous_hex}")
  endif()
  if(_range_end GREATER 1024)
    firmware_format_hex("${_range_end}" _end_hex)
    message(FATAL_ERROR
      "firmware layout extent: emitted range ends at ${_end_hex}, past the 1024-byte (0x400) extent")
  endif()
  if(_range_end GREATER _maximum_end)
    set(_maximum_end "${_range_end}")
  endif()
  set(_previous_end "${_range_end}")
endforeach()
math(EXPR _maximum_address "${_maximum_end} - 1")
firmware_format_hex("${_maximum_address}" _maximum_address_hex)

if(_has_firmware)
  file(READ "${FIRMWARE}" _firmware_hex HEX)
  string(TOLOWER "${_firmware_hex}" _firmware_hex)

  # Entry encodings: a 2-byte JMP at each fixed BIOS address, with the operand
  # equal to the low byte of the named body.
  firmware_expect_byte(0x1A2 "04" "playsound entry opcode")
  firmware_expect_byte(0x44 "04" "soundirq entry opcode")
  firmware_expect_byte(0x3EA "24" "printchar entry opcode")
  firmware_expect_byte(0x3EB "a4" "printchar entry operand")

  firmware_require_symbol(SOUND_PLAYSOUND_BODY 0 0xFF _playsound_body)
  firmware_require_symbol(SOUND_IRQ_BODY 0x97 0xE5 _sound_irq_body)
  firmware_require_symbol(SOUND_TUNE_TABLE 0x77 0x96 _sound_tune_table)
  firmware_require_symbol(COLLISION_PRINTCHAR_BODY 0x1A4 0x1FF _printchar_body)
  math(EXPR _playsound_low "${_playsound_body} & 0xFF")
  math(EXPR _sound_irq_low "${_sound_irq_body} & 0xFF")
  math(EXPR _printchar_low "${_printchar_body} & 0xFF")
  firmware_hex_byte("${_playsound_low}" _playsound_low_hex)
  firmware_hex_byte("${_sound_irq_low}" _sound_irq_low_hex)
  firmware_hex_byte("${_printchar_low}" _printchar_low_hex)
  firmware_expect_byte(0x1A3 "${_playsound_low_hex}" "playsound entry operand")
  firmware_expect_byte(0x45 "${_sound_irq_low_hex}" "soundirq entry operand")
  firmware_expect_byte(0x3EB "${_printchar_low_hex}" "printchar entry operand")

  # Structural contracts: one A1h read, one 040Ah call, the 2Eh admission, no
  # 24-shift enable (A0h bit 2) and one AA stop write. The 24-shift and tone
  # checks are source-style proxies over the assembled bytes, not semantic
  # proofs: the consumer raster/audio evidence carries the semantic weight.
  firmware_expect_single_at("b8a180" 0x20B "single A1h read")
  firmware_expect_single_at("b8a280b83da0" 0x217 "A2 snapshot read/store sequence")
  firmware_expect_occurrences("d32e" 1 "exact 2Eh selector admission")
  firmware_expect_occurrences("940a" 1 "one 040Ah guest-vector call")
  # A0h bit 2 enables the 24-shift service. The firmware's A0h control writes
  # leave bit 1 (position-follow) clear, so every plausible 24-shift enable is
  # a MOV A or ORL A immediate with bit 2 set and bit 1 clear. Match every
  # such low nibble (4, 5, C or D), not only the current source literals.
  firmware_expect_occurrences("23[0-9a-f][45cd]" 0 "no MOV A 24-shift enable")
  firmware_expect_at_least("2308" 1 "A0h control write")
  firmware_expect_at_least("2328" 1 "A0h control write")
  firmware_expect_occurrences("43[0-9a-f][45cd]" 0 "no ORL A 24-shift enable")
  # Phase 15 tone writes: the parser loads the A7h base once and writes AA=0 on
  # both the silence and the stop path. The 24-shift service stays disabled.
  firmware_expect_occurrences("b8a7" 1 "tone-loop A7h base")
  firmware_expect_occurrences("b8aa" 2 "silence and stop AA=0 writes")
  # The authored record ends in its stop terminator at its last byte, and the
  # parser's last byte is the RET. The out-of-range handler at 00F0h-00F3h
  # clamps a record that advances past 0096h to the stop path. Neither range
  # may contain a RETR, so the frame IRQ keeps the only RETR.
  firmware_expect_byte(0x96 "00" "tune record terminator")
  firmware_expect_byte(0xE5 "83" "sound parser RET")
  firmware_expect_occurrences_in_range(0x97 0xE5 "93" 0 "no RETR in the sound parser")
  firmware_expect_occurrences_in_range(0xF0 0xF3 "93" 0 "no RETR in the sound parser bound handler")

  # The ten IRAM equ values, selected by exact name, must be pairwise distinct
  # and inside the locked 024h-02Fh map.
  set(_sound_symbol_names
    SOUND_STEP SOUND_REMAINING SOUND_DURATION SOUND_TONE0 SOUND_TONE1
    SOUND_TONE2 SOUND_CONTROL SOUND_DISPATCH_COUNT SOUND_SELECTOR SOUND_SAVED_A)
  set(_sound_symbol_values)
  foreach(_name IN LISTS _sound_symbol_names)
    firmware_require_symbol("${_name}" 0x24 0x2F _sound_value)
    list(APPEND _sound_symbol_values "${_sound_value}")
  endforeach()
  list(LENGTH _sound_symbol_values _sound_symbol_count)
  if(NOT _sound_symbol_count EQUAL 10)
    message(FATAL_ERROR
      "firmware layout: expected exactly ten SOUND_* IRAM equ values, observed ${_sound_symbol_count}")
  endif()
  set(_sound_symbol_unique "${_sound_symbol_values}")
  list(REMOVE_DUPLICATES _sound_symbol_unique)
  list(LENGTH _sound_symbol_unique _sound_symbol_unique_count)
  if(NOT _sound_symbol_unique_count EQUAL 10)
    message(FATAL_ERROR
      "firmware layout: the ten SOUND_* IRAM equ values are not pairwise distinct: ${_sound_symbol_values}")
  endif()

  # MOVP derives its page from the address after the opcode, so an a3 opcode at
  # an xxFFh address would read the wrong page. None may sit on a page boundary.
  foreach(_boundary IN ITEMS 0xFF 0x1FF 0x2FF 0x3FF)
    firmware_forbid_byte("${_boundary}" "a3" "MOVP must not sit on a page boundary")
  endforeach()

  # The countdown sits after the existing snapshot work.
  firmware_require_symbol(FRAME_IRQ_SOUND_CHECK 0 0x3FF _sound_check)
  firmware_require_symbol(COLLISION_SNAPSHOT_STORE 0 0x3FF _snapshot_store)
  if(NOT _sound_check GREATER _snapshot_store)
    firmware_format_hex("${_sound_check}" _sound_check_hex)
    firmware_format_hex("${_snapshot_store}" _snapshot_store_hex)
    message(FATAL_ERROR
      "firmware layout: FRAME_IRQ_SOUND_CHECK (${_sound_check_hex}) must follow COLLISION_SNAPSHOT_STORE (${_snapshot_store_hex})")
  endif()

  if(_has_result)
    firmware_format_hex("${_sound_check}" _sound_check_hex)
    file(WRITE "${RESULT}"
      "firmware_layout=no-overlap\n"
      "firmware_max_address=${_maximum_address_hex}\n"
      "firmware_entry_playsound=0x1a2\n"
      "firmware_entry_soundirq=0x44\n"
      "firmware_sound_tune_table=0x77\n"
      "firmware_sound_parser=0x97\n"
      "firmware_sound_check=${_sound_check_hex}\n")
  endif()
endif()

message(STATUS
  "firmware layout: no overlap; ${_range_count} emitted ranges, maximum address ${_maximum_address_hex}")
