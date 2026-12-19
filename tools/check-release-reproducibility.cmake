cmake_minimum_required(VERSION 3.21)

# Fail closed unless a clean rebuild reproduces the pinned firmware, cartridge,
# glyph, tune and default-joystick identities, the recorded provenance keys and
# the version-free bundled README. Release acceptance depends on this gate.

if(NOT DEFINED REBUILD_DIR OR REBUILD_DIR STREQUAL "")
  message(FATAL_ERROR "Set REBUILD_DIR to a completed Collision clean build directory")
endif()
if(NOT DEFINED README OR README STREQUAL "")
  set(README "${CMAKE_CURRENT_LIST_DIR}/../docs/steam-deck.md")
endif()

get_filename_component(_project_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
get_filename_component(_rebuild_dir "${REBUILD_DIR}" ABSOLUTE)
# A relative README resolves against the current working directory, which is the
# CMake script-mode source directory.
get_filename_component(_readme "${README}" ABSOLUTE)

function(release_reproducibility_fail message_text)
  message(FATAL_ERROR "release reproducibility: ${message_text}")
endfunction()

function(release_check_identity file expected_extent expected_sha output_sha)
  if(NOT EXISTS "${file}")
    release_reproducibility_fail("missing required artifact ${file}")
  endif()
  file(SIZE "${file}" actual_extent)
  if(NOT actual_extent EQUAL expected_extent)
    release_reproducibility_fail(
      "extent mismatch for ${file}: ${actual_extent} != ${expected_extent}")
  endif()
  file(SHA256 "${file}" actual_sha)
  if(NOT actual_sha STREQUAL expected_sha)
    release_reproducibility_fail(
      "digest mismatch for ${file}: ${actual_sha} != ${expected_sha}")
  endif()
  set(${output_sha} "${actual_sha}" PARENT_SCOPE)
endfunction()

foreach(_required_file IN ITEMS
    collision-complete.txt
    collision-provenance.txt
    collision.rom
    collision-firmware.bin
    collision-glyphs.bin)
  if(NOT EXISTS "${_rebuild_dir}/${_required_file}")
    release_reproducibility_fail(
      "missing required rebuild artifact ${_rebuild_dir}/${_required_file}")
  endif()
endforeach()

release_check_identity(
  "${_rebuild_dir}/collision.rom" 2048
  "dda8e9be736b86d446f5ecd53b7972b50b05395d7a696392eb95186d3e9d21af"
  _rom_sha)
release_check_identity(
  "${_rebuild_dir}/collision-firmware.bin" 1024
  "3b3caf70b3d06543a79b7d44dc59d1333912a5135b6ec5c2f4aec07e4cf50296"
  _firmware_sha)
release_check_identity(
  "${_rebuild_dir}/collision-glyphs.bin" 512
  "ab8e9da70ab7401565c948ed2a65ca37ad5800598d76e08e0813bcafdfe113f6"
  _glyph_sha)

set(_tune_source "${_project_root}/tools/firmware/collision-tune.a48")
if(NOT EXISTS "${_tune_source}")
  release_reproducibility_fail("missing tune source ${_tune_source}")
endif()
file(SHA256 "${_tune_source}" _tune_sha)
if(NOT _tune_sha STREQUAL "0313e401cb5c7c40f00f6f209d638c01abaf3bbb234a46c2f6164b086cb73b32")
  release_reproducibility_fail(
    "digest mismatch for ${_tune_source}: ${_tune_sha} != 0313e401cb5c7c40f00f6f209d638c01abaf3bbb234a46c2f6164b086cb73b32")
endif()

if(NOT DEFINED JOYSTICK_BUILD_DIR OR JOYSTICK_BUILD_DIR STREQUAL "")
  release_reproducibility_fail(
    "Set JOYSTICK_BUILD_DIR to a completed joystick build directory")
endif()
get_filename_component(_joystick_dir "${JOYSTICK_BUILD_DIR}" ABSOLUTE)
release_check_identity(
  "${_joystick_dir}/joystick-firmware.bin" 1024
  "6e2634617fd2d8f22c015e938f1a747ede0bab6441e832319b6d7d778985f47d"
  _joystick_sha)
set(_joystick_identity "${_joystick_sha}")

set(_provenance "${_rebuild_dir}/collision-provenance.txt")
foreach(_record IN ITEMS
    "^tune_origin=original$"
    "^tune_license=Apache-2.0$"
    "^tune_source_sha256=0313e401cb5c7c40f00f6f209d638c01abaf3bbb234a46c2f6164b086cb73b32$"
    "^tune_bytes=32$"
    "^bios_tune_bytes=none$"
    "^firmware_extent=1024$"
    "^firmware_sha256=3b3caf70b3d06543a79b7d44dc59d1333912a5135b6ec5c2f4aec07e4cf50296$"
    "^firmware_layout=no-overlap$"
    "^firmware_entry_playsound=0x1a2$"
    "^firmware_entry_soundirq=0x44$"
    "^firmware_sound_tune_table=0x77$"
    "^firmware_sound_parser=0x97$"
    "^independent_assemblies=match$")
  file(STRINGS "${_provenance}" _record_match REGEX "${_record}")
  if(NOT _record_match)
    release_reproducibility_fail(
      "provenance record is missing or differs: ${_record}")
  endif()
endforeach()

execute_process(
  COMMAND sh "${_project_root}/tools/check-bundled-readme.sh" "${_readme}"
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
  TIMEOUT 30
  RESULT_VARIABLE _readme_result
  OUTPUT_VARIABLE _readme_output
  ERROR_VARIABLE _readme_error)
if(NOT _readme_result EQUAL 0)
  release_reproducibility_fail(
    "bundled README check: ${_readme_output}${_readme_error}")
endif()

message(STATUS
  "release_reproducibility: PASS firmware=${_firmware_sha} tune=${_tune_sha} joystick=${_joystick_identity} readme=version-free")
