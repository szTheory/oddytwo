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
   NOT DEFINED DIAGNOSTIC_SHIM OR DIAGNOSTIC_SHIM STREQUAL "" OR
   NOT DEFINED DIAGNOSTIC_CARTRIDGE OR DIAGNOSTIC_CARTRIDGE STREQUAL "" OR
   NOT DEFINED WORK_DIR OR WORK_DIR STREQUAL "")
  message(FATAL_ERROR "CENSUS_EXECUTABLE, RUN_CENSUS, CENSUS_FIRMWARE, CENSUS_CARTRIDGE, CHARACTER_TABLE, DIAGNOSTIC_SHIM, DIAGNOSTIC_CARTRIDGE and WORK_DIR are required")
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

# reject_fragment(<label> <file> <forbidden fragment>)
function(reject_fragment label file fragment)
  file(READ "${file}" text)
  string(FIND "${text}" "${fragment}" position)
  if(NOT position EQUAL -1)
    message(FATAL_ERROR "census ${label}: unexpected fragment '${fragment}':\n${text}")
  endif()
endfunction()

# 1. The synthetic guest writes and reads VDC 40h, then traps at 0400h. The
#    40h write is now a mapped quad register, so the write observer is null;
#    the 40h read remains the positive unhandled-read control.
set(report_a "${WORK_DIR}/report-a.json")
run_report(synthetic "${report_a}")
expect_fragment(synthetic "${report_a}" "\"status\": \"run\"")
expect_fragment(synthetic "${report_a}" "\"stop_reason\": \"unsupported-opcode\"")
expect_fragment(synthetic "${report_a}" "\"first_trap\": {\"pc\": 1024, \"opcode\": 6}")
expect_fragment(synthetic "${report_a}" "\"unhandled_vdc_write\": null")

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

# 5. The unhandled read is recorded independently of the write.
expect_fragment(synthetic "${report_a}" "\"unhandled_vdc_read\": 64")

# 6. A one-unit cap stops before the trap and charges at most one unit.
set(report_cap "${WORK_DIR}/report-cap.json")
run_report(work-cap "${report_cap}" --work-limit 1 --frames 600)
expect_fragment(work-cap "${report_cap}" "\"stop_reason\": \"work-limit\"")
expect_fragment(work-cap "${report_cap}" "\"first_trap\": null")
expect_fragment(work-cap "${report_cap}" "\"work_units\": 1,")

# 7. The bounded loop drains completed frames instead of stalling on output
#    pressure. The original diagnostic route reaches the target under the cap.
file(SHA256 "${DIAGNOSTIC_SHIM}" diag_shim_hash)
file(SHA256 "${DIAGNOSTIC_CARTRIDGE}" diag_cartridge_hash)
set(report_drain "${WORK_DIR}/report-drain.json")
execute_process(
  COMMAND "${CENSUS_EXECUTABLE}"
    --bios "${DIAGNOSTIC_SHIM}"
    --cart "${DIAGNOSTIC_CARTRIDGE}"
    --charset "${CHARACTER_TABLE}"
    --bios-digest "${diag_shim_hash}"
    --cart-digest "${diag_cartridge_hash}"
    --charset-digest "${charset_hash}"
    --frames 4
    --output "${report_drain}"
  RESULT_VARIABLE result
  OUTPUT_VARIABLE stdout
  ERROR_VARIABLE stderr
)
if(NOT result EQUAL 0)
  message(FATAL_ERROR "census drain: expected success, got ${result}:\n${stdout}${stderr}")
endif()
expect_fragment(drain "${report_drain}" "\"stop_reason\": \"target-reached\"")
expect_fragment(drain "${report_drain}" "\"video_frames\": 4,")
reject_fragment(drain "${report_drain}" "output-pressure")

# 8. The report never carries guest bytes and stays small regardless of frames.
reject_fragment(drain "${report_drain}" "\"ram\"")
reject_fragment(drain "${report_drain}" "\"pixels\"")
reject_fragment(drain "${report_drain}" "\"score_bytes\"")
reject_fragment(drain "${report_drain}" "\"register_values\"")
file(SIZE "${report_drain}" drain_size)
if(drain_size GREATER_EQUAL 4096)
  message(FATAL_ERROR "census drain: report is ${drain_size} bytes, expected under 4096")
endif()

# 9. A one-frame, one-unit run terminates with a named stop reason.
set(report_no_progress "${WORK_DIR}/report-no-progress.json")
run_report(no-progress "${report_no_progress}" --frames 1 --work-limit 1)
expect_fragment(no-progress "${report_no_progress}" "\"stop_reason\": \"work-limit\"")

# 10. The checkpoints object is present and every field is null for the
#     synthetic guest, which never reaches a named PC. The repeatability check
#     above already proves the object is byte-stable across runs.
expect_fragment(synthetic "${report_a}" "\"checkpoints\": {")
expect_fragment(synthetic "${report_a}" "\"waitvsync_tick\": null")
expect_fragment(synthetic "${report_a}" "\"getkeystroke_tick\": null")
expect_fragment(synthetic "${report_a}" "\"select_game_tick\": null")
expect_fragment(synthetic "${report_a}" "\"cart_entry_tick\": null")
expect_fragment(synthetic "${report_a}" "\"cart_start_tick\": null")
expect_fragment(synthetic "${report_a}" "\"clock_da_tick\": null")
expect_fragment(synthetic "${report_a}" "\"select_game_frame\": null")
expect_fragment(synthetic "${report_a}" "\"cart_entry_accumulator\": null")

# 11. A deterministic schedule applies at absolute guest ticks with no
#     defaults. Press Space (row 1, mask 10h) at tick 8 and release at tick 64
#     on the long-running diagnostic route: exactly two snapshots are applied.
set(schedule_file "${WORK_DIR}/schedule.txt")
file(WRITE "${schedule_file}"
  "# press then release Space (row 1, mask 10h)\n8 key 1 0x10\n64 key 1 0x00\n")
set(report_schedule "${WORK_DIR}/report-schedule.json")
execute_process(
  COMMAND "${CENSUS_EXECUTABLE}"
    --bios "${DIAGNOSTIC_SHIM}"
    --cart "${DIAGNOSTIC_CARTRIDGE}"
    --charset "${CHARACTER_TABLE}"
    --bios-digest "${diag_shim_hash}"
    --cart-digest "${diag_cartridge_hash}"
    --charset-digest "${charset_hash}"
    --frames 4
    --schedule "${schedule_file}"
    --output "${report_schedule}"
  RESULT_VARIABLE result
  OUTPUT_VARIABLE stdout
  ERROR_VARIABLE stderr
)
if(NOT result EQUAL 0)
  message(FATAL_ERROR "census schedule: expected success, got ${result}:\n${stdout}${stderr}")
endif()
expect_fragment(schedule "${report_schedule}" "\"input_events_applied\": 2,")

# 12. The scheduled run repeats byte-identically.
set(report_schedule_b "${WORK_DIR}/report-schedule-b.json")
execute_process(
  COMMAND "${CENSUS_EXECUTABLE}"
    --bios "${DIAGNOSTIC_SHIM}"
    --cart "${DIAGNOSTIC_CARTRIDGE}"
    --charset "${CHARACTER_TABLE}"
    --bios-digest "${diag_shim_hash}"
    --cart-digest "${diag_cartridge_hash}"
    --charset-digest "${charset_hash}"
    --frames 4
    --schedule "${schedule_file}"
    --output "${report_schedule_b}"
  RESULT_VARIABLE result
  OUTPUT_VARIABLE stdout
  ERROR_VARIABLE stderr
)
if(NOT result EQUAL 0)
  message(FATAL_ERROR "census schedule repeat: expected success, got ${result}:\n${stdout}${stderr}")
endif()
file(SHA256 "${report_schedule}" schedule_hash_a)
file(SHA256 "${report_schedule_b}" schedule_hash_b)
if(NOT schedule_hash_a STREQUAL schedule_hash_b)
  message(FATAL_ERROR "census schedule: repeat runs produced different reports")
endif()

# 13. A decreasing or malformed schedule is refused and writes no report.
set(bad_schedule "${WORK_DIR}/bad-schedule.txt")
file(WRITE "${bad_schedule}" "64 key 1 0x10\n8 key 1 0x00\n")
set(bad_report "${WORK_DIR}/report-bad-schedule.json")
file(REMOVE "${bad_report}")
execute_process(
  COMMAND "${CENSUS_EXECUTABLE}"
    --bios "${DIAGNOSTIC_SHIM}"
    --cart "${DIAGNOSTIC_CARTRIDGE}"
    --charset "${CHARACTER_TABLE}"
    --bios-digest "${diag_shim_hash}"
    --cart-digest "${diag_cartridge_hash}"
    --charset-digest "${charset_hash}"
    --frames 4
    --schedule "${bad_schedule}"
    --output "${bad_report}"
  RESULT_VARIABLE bad_result
  OUTPUT_VARIABLE bad_stdout
  ERROR_VARIABLE bad_stderr
)
if(bad_result EQUAL 0)
  message(FATAL_ERROR "census schedule: decreasing schedule was accepted:\n${bad_stdout}${bad_stderr}")
endif()
if(EXISTS "${bad_report}")
  message(FATAL_ERROR "census schedule: a refused schedule wrote a report")
endif()

set(malformed_schedule "${WORK_DIR}/malformed-schedule.txt")
file(WRITE "${malformed_schedule}" "8 key 1\n")
set(malformed_report "${WORK_DIR}/report-malformed-schedule.json")
file(REMOVE "${malformed_report}")
execute_process(
  COMMAND "${CENSUS_EXECUTABLE}"
    --bios "${DIAGNOSTIC_SHIM}"
    --cart "${DIAGNOSTIC_CARTRIDGE}"
    --charset "${CHARACTER_TABLE}"
    --bios-digest "${diag_shim_hash}"
    --cart-digest "${diag_cartridge_hash}"
    --charset-digest "${charset_hash}"
    --frames 4
    --schedule "${malformed_schedule}"
    --output "${malformed_report}"
  RESULT_VARIABLE malformed_result
  OUTPUT_VARIABLE malformed_stdout
  ERROR_VARIABLE malformed_stderr
)
if(malformed_result EQUAL 0)
  message(FATAL_ERROR "census schedule: malformed schedule was accepted:\n${malformed_stdout}${malformed_stderr}")
endif()
if(EXISTS "${malformed_report}")
  message(FATAL_ERROR "census schedule: a malformed schedule wrote a report")
endif()

# 14. The VDC counters classify the synthetic 40h write: one quad non-off
#     write, with no display- or grid-gated writes.
expect_fragment(synthetic "${report_a}" "\"quad_nonoff_writes\": 1,")
expect_fragment(synthetic "${report_a}" "\"object_writes_display_enabled\": 0,")
expect_fragment(synthetic "${report_a}" "\"grid_writes_grid_enabled\": 0,")

# 15. A one-byte packed-BCD score address yields integer fields (all zero on
#     the synthetic fixture's untouched external RAM).
set(report_score "${WORK_DIR}/report-score.json")
run_report(score "${report_score}" --score-address 0x00 --score-bytes 1
           --score-space external)
expect_fragment(score "${report_score}" "\"score_before\": 0,")
expect_fragment(score "${report_score}" "\"score_after\": 0,")
expect_fragment(score "${report_score}" "\"score_delta\": 0,")

message(STATUS "census self-test passed")
