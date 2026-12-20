cmake_minimum_required(VERSION 3.21)

# Synthetic control for the stock-route census harness.
#
# The commercial census needs owner media and is never a required test. This
# script proves the harness with original emitted bytes only: the synthetic
# firmware traps on an unsupported opcode, writes and reads one unhandled VDC
# register, repeats byte-identically, and the owner-media runner reports
# not-run when the media directory is absent.

if(NOT DEFINED CENSUS_EXECUTABLE OR CENSUS_EXECUTABLE STREQUAL "" OR
   NOT DEFINED RUN_CENSUS OR RUN_CENSUS STREQUAL "" OR
   NOT DEFINED CENSUS_FIRMWARE OR CENSUS_FIRMWARE STREQUAL "" OR
   NOT DEFINED CENSUS_CARTRIDGE OR CENSUS_CARTRIDGE STREQUAL "" OR
   NOT DEFINED CHARACTER_TABLE OR CHARACTER_TABLE STREQUAL "" OR
   NOT DEFINED WORK_DIR OR WORK_DIR STREQUAL "")
  message(FATAL_ERROR "CENSUS_EXECUTABLE, RUN_CENSUS, CENSUS_FIRMWARE, CENSUS_CARTRIDGE, CHARACTER_TABLE and WORK_DIR are required")
endif()
get_filename_component(WORK_DIR "${WORK_DIR}" ABSOLUTE)
file(MAKE_DIRECTORY "${WORK_DIR}")

# Compute the expected digests independently of the in-tree SHA-256.
file(SHA256 "${CENSUS_FIRMWARE}" firmware_hash)
file(SHA256 "${CENSUS_CARTRIDGE}" cartridge_hash)
file(SHA256 "${CHARACTER_TABLE}" charset_hash)

# run_report(<label> <output> [extra census args...])
function(run_report label output)
  execute_process(
    COMMAND "${CENSUS_EXECUTABLE}"
      --bios "${CENSUS_FIRMWARE}"
      --cart "${CENSUS_CARTRIDGE}"
      --charset "${CHARACTER_TABLE}"
      --bios-digest "${firmware_hash}"
      --cart-digest "${cartridge_hash}"
      --charset-digest "${charset_hash}"
      --output "${output}"
      ${ARGN}
    RESULT_VARIABLE result
    OUTPUT_VARIABLE stdout
    ERROR_VARIABLE stderr
  )
  if(NOT result EQUAL 0)
    message(FATAL_ERROR "census ${label}: expected success, got ${result}:\n${stdout}${stderr}")
  endif()
endfunction()

# expect_fragment(<label> <file> <exact fragment>)
function(expect_fragment label file fragment)
  file(READ "${file}" text)
  string(FIND "${text}" "${fragment}" position)
  if(position EQUAL -1)
    message(FATAL_ERROR "census ${label}: missing fragment '${fragment}':\n${text}")
  endif()
endfunction()

# 1. The synthetic guest writes and reads VDC 40h, then traps at 0400h.
set(report_a "${WORK_DIR}/report-a.json")
run_report(synthetic "${report_a}")
expect_fragment(synthetic "${report_a}" "\"status\": \"run\"")
expect_fragment(synthetic "${report_a}" "\"stop_reason\": \"unsupported-opcode\"")
expect_fragment(synthetic "${report_a}" "\"first_trap\": {\"pc\": 1024, \"opcode\": 6}")
expect_fragment(synthetic "${report_a}" "\"unhandled_vdc_write\": 64")

# 2. Two runs over the same media and limits are byte-identical.
set(report_b "${WORK_DIR}/report-b.json")
run_report(repeat "${report_b}")
file(SHA256 "${report_a}" hash_a)
file(SHA256 "${report_b}" hash_b)
if(NOT hash_a STREQUAL hash_b)
  message(FATAL_ERROR "census repeat runs produced different reports")
endif()

# 3. Absent owner media reports not-run and exits 0.
set(empty_media "${WORK_DIR}/empty-media")
file(REMOVE_RECURSE "${empty_media}")
file(MAKE_DIRECTORY "${empty_media}")
set(notrun "${WORK_DIR}/notrun.json")
file(REMOVE "${notrun}")
execute_process(
  COMMAND sh "${RUN_CENSUS}" --media "${empty_media}" --output "${notrun}"
          --binary "${CENSUS_EXECUTABLE}"
  RESULT_VARIABLE result
  OUTPUT_VARIABLE stdout
  ERROR_VARIABLE stderr
)
if(NOT result EQUAL 0)
  message(FATAL_ERROR "census absence: expected exit 0, got ${result}:\n${stdout}${stderr}")
endif()
file(READ "${notrun}" notrun_text)
string(FIND "${notrun_text}" "not run — owner media absent" position)
if(position EQUAL -1)
  message(FATAL_ERROR "census absence: missing not-run report:\n${notrun_text}")
endif()

# 4. Present media runs through the owner-media runner and creates a nested
#    output directory.
set(media_dir "${WORK_DIR}/synthetic-media")
file(REMOVE_RECURSE "${media_dir}")
file(MAKE_DIRECTORY "${media_dir}")
file(COPY "${CENSUS_FIRMWARE}" DESTINATION "${media_dir}")
file(RENAME "${media_dir}/census-firmware.bin" "${media_dir}/o2rom.bin")
file(COPY "${CENSUS_CARTRIDGE}" DESTINATION "${media_dir}")
file(RENAME "${media_dir}/census-cartridge.bin" "${media_dir}/o2_30.bin")
file(COPY "${CHARACTER_TABLE}" DESTINATION "${media_dir}")
file(RENAME "${media_dir}/character-table.bin" "${media_dir}/charset_i8244.bin")
file(WRITE "${media_dir}/SHA256SUMS"
  "${firmware_hash}  o2rom.bin\n${cartridge_hash}  o2_30.bin\n${charset_hash}  charset_i8244.bin\n")

set(nested "${WORK_DIR}/nested/deeper/report.json")
file(REMOVE_RECURSE "${WORK_DIR}/nested")
execute_process(
  COMMAND sh "${RUN_CENSUS}" --media "${media_dir}" --output "${nested}"
          --binary "${CENSUS_EXECUTABLE}"
  RESULT_VARIABLE result
  OUTPUT_VARIABLE stdout
  ERROR_VARIABLE stderr
)
if(NOT result EQUAL 0)
  message(FATAL_ERROR "census present-media: expected exit 0, got ${result}:\n${stdout}${stderr}")
endif()
if(NOT EXISTS "${nested}")
  message(FATAL_ERROR "census present-media: nested output directory or report was not created")
endif()
expect_fragment(present-media "${nested}" "\"status\": \"run\"")

message(STATUS "census self-test passed")
