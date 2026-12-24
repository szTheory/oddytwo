cmake_minimum_required(VERSION 3.21)

get_filename_component(_oddytwo_source_default "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
if(NOT DEFINED SOURCE_DIR)
  set(SOURCE_DIR "${_oddytwo_source_default}")
endif()
if(NOT DEFINED BUILD_DIR)
  if(SANITIZERS)
    set(BUILD_DIR "${SOURCE_DIR}/build/check-sanitized")
  else()
    set(BUILD_DIR "${SOURCE_DIR}/build/check")
  endif()
endif()
get_filename_component(SOURCE_DIR "${SOURCE_DIR}" ABSOLUTE)
get_filename_component(BUILD_DIR "${BUILD_DIR}" ABSOLUTE)
set(_oddytwo_check_script "${CMAKE_CURRENT_LIST_FILE}")
set(_oddytwo_report "${BUILD_DIR}/check-report.txt")
include("${SOURCE_DIR}/tools/check-inventory.cmake")

function(check_native_stage_guard stage_dir)
  file(GLOB_RECURSE installed_test_assets LIST_DIRECTORIES FALSE
    "${stage_dir}/character-cartridge.bin"
    "${stage_dir}/character-table.bin"
    "${stage_dir}/oddytwo_emit_character_cartridge"
    "${stage_dir}/oddytwo_emit_character_cartridge.exe"
    "${stage_dir}/hello.rom"
    "${stage_dir}/hello-*.bin"
    "${stage_dir}/oddytwo_emit_hello_firmware*"
    "${stage_dir}/joystick.rom"
    "${stage_dir}/joystick-firmware.bin"
    "${stage_dir}/collision.rom"
    "${stage_dir}/collision-firmware.bin"
    "${stage_dir}/collision-glyphs.bin"
    "${stage_dir}/stock-cartridge.bin"
    "${stage_dir}/trap-cartridge.bin"
    "${stage_dir}/o2rom.bin"
    "${stage_dir}/charset_i8244.bin"
    "${stage_dir}/oddytwo_emit_stock_fixture*"
    "${stage_dir}/docking-beacon.bin"
    "${stage_dir}/docking-beacon-shim.bin"
    "${stage_dir}/oddytwo_emit_docking_beacon*")
  if(installed_test_assets)
    message(FATAL_ERROR "native package staging contains test inputs or their emitters")
  endif()
endfunction()

if(DEFINED CHECK_STAGE_GUARD_DIR AND NOT CHECK_STAGE_GUARD_DIR STREQUAL "")
  get_filename_component(_check_stage_guard_dir "${CHECK_STAGE_GUARD_DIR}" ABSOLUTE)
  check_native_stage_guard("${_check_stage_guard_dir}")
  message(STATUS "native_stage_guard: PASS")
  return()
endif()

function(oddytwo_count_proof_marker output marker transport count_variable)
  # Compare complete records; only CTest/CMake's known output prefixes are
  # transport decoration. Preserve semicolons while splitting into lines.
  string(REPLACE "\r\n" "\n" lines "${output}")
  string(REPLACE ";" "\\;" lines "${lines}")
  string(REPLACE "\n" ";" lines "${lines}")
  set(count 0)
  foreach(line IN LISTS lines)
    if(transport STREQUAL "ctest")
      if(line MATCHES "^[0-9]+: ")
        string(LENGTH "${CMAKE_MATCH_0}" prefix_length)
        string(SUBSTRING "${line}" ${prefix_length} -1 line)
      endif()
    elseif(transport STREQUAL "cmake")
      if(line MATCHES "^-- ")
        string(SUBSTRING "${line}" 3 -1 line)
      endif()
    else()
      message(FATAL_ERROR "unknown proof-marker transport")
    endif()
    if(line STREQUAL marker)
      math(EXPR count "${count} + 1")
    endif()
  endforeach()
  set(${count_variable} "${count}" PARENT_SCOPE)
endfunction()

function(oddytwo_extract_benchmark_json output json_variable count_variable)
  string(REPLACE "\r\n" "\n" lines "${output}")
  string(REPLACE ";" "\\;" lines "${lines}")
  string(REPLACE "\n" ";" lines "${lines}")
  set(count 0)
  set(json "")
  foreach(line IN LISTS lines)
    if(line MATCHES "^-- ")
      string(SUBSTRING "${line}" 3 -1 line)
    endif()
    if(line MATCHES "^consumer_benchmark_json: (\\{.*\\})$")
      math(EXPR count "${count} + 1")
      set(json "${CMAKE_MATCH_1}")
    endif()
  endforeach()
  set(${json_variable} "${json}" PARENT_SCOPE)
  set(${count_variable} "${count}" PARENT_SCOPE)
endfunction()

set(_oddytwo_required_consumer_markers
  "consumer_save_replay: PASS" "consumer_positive_route: PASS"
  "consumer_refusal_input: PASS"
  "consumer_refusal_past_target: PASS"
  "consumer_refusal_video: PASS"
  "consumer_refusal_media: PASS"
  "consumer_refusal_profile: PASS"
  "consumer_refusal_continuation: PASS"
  "consumer_character_route: PASS"
)
if(DEFINED ODDYTWO_COLLISION_FIXTURE_DIR AND ODDYTWO_COLLISION_FIXTURE_DIR STREQUAL "")
  message(FATAL_ERROR "ODDYTWO_COLLISION_FIXTURE_DIR was configured but is empty")
endif()
if(ODDYTWO_HELLO_CARTRIDGE_PATH)
  list(APPEND _oddytwo_required_consumer_markers "consumer_hello_route: PASS")
elseif(QUALIFICATION_RUN_ID)
  message(FATAL_ERROR "full qualification requires the rebuilt Hello cartridge input")
endif()
if(ODDYTWO_JOYSTICK_CARTRIDGE_PATH AND ODDYTWO_JOYSTICK_FIRMWARE_PATH)
  list(APPEND _oddytwo_required_consumer_markers "consumer_joystick_route: PASS")
elseif(QUALIFICATION_RUN_ID OR ODDYTWO_JOYSTICK_CARTRIDGE_PATH OR ODDYTWO_JOYSTICK_FIRMWARE_PATH)
  message(FATAL_ERROR "joystick qualification requires both rebuilt cartridge and firmware")
endif()
if(DEFINED ODDYTWO_COLLISION_FIXTURE_DIR)
  list(APPEND _oddytwo_required_consumer_markers
    "consumer_collision_route: PASS"
    "consumer_collision_fire_partition: PASS samples=1315"
    "consumer_collision_invariants: PASS frames=3-20 keyframes=7"
    "consumer_collision_control: no-fire outcome=silent"
    "consumer_collision_control: sound-disabled outcome=silent"
    "consumer_collision_control: wrong-tune outcome=first-difference-340"
    "consumer_collision_control: held-fire outcome=repeat-1052")
elseif(QUALIFICATION_RUN_ID)
  message(FATAL_ERROR "full qualification requires the rebuilt Collision firmware, cartridge and glyph inputs")
endif()
set(_oddytwo_required_package_markers
  "package_source_denied: PASS"
  "package_missing_config: PASS"
  "package_missing_header: PASS"
  "package_missing_library: PASS"
  "package_noop_rejected: PASS"
  "package_wrong_marker_rejected: PASS"
  "package_unenforced_policy_rejected: PASS"
)


function(run_timed label)
  execute_process(
    COMMAND "${CMAKE_COMMAND}" -E time ${ARGN}
    WORKING_DIRECTORY "${SOURCE_DIR}"
    TIMEOUT 60
    RESULT_VARIABLE result
    OUTPUT_VARIABLE stdout
    ERROR_VARIABLE stderr
  )
  message(STATUS "${label} output:\n${stdout}${stderr}")
  if(NOT result EQUAL 0)
    message(FATAL_ERROR "${label} failed with exit ${result}")
  endif()
  set(timing_text "${stdout}${stderr}")
  if(timing_text MATCHES "Elapsed time \\(seconds\\): ([0-9]+(\\.[0-9]+)?)")
    file(APPEND "${_oddytwo_report}" "${label}: ${CMAKE_MATCH_1} seconds\n")
  else()
    file(APPEND "${_oddytwo_report}" "${label}: duration unavailable\n")
  endif()
  set(run_timed_output "${timing_text}" PARENT_SCOPE)
endfunction()

function(append_external_timing label output_text error_text)
  set(timing_text "${output_text}${error_text}")
  if(timing_text MATCHES "Elapsed time \\(seconds\\): ([0-9]+(\\.[0-9]+)?)")
    file(APPEND "${_oddytwo_report}" "${label}: ${CMAKE_MATCH_1} seconds\n")
  else()
    file(APPEND "${_oddytwo_report}" "${label}: duration unavailable\n")
  endif()
endfunction()

function(find_av_test_executable output_variable)
  file(GLOB candidates LIST_DIRECTORIES false
    "${BUILD_DIR}/oddytwo_av_tests" "${BUILD_DIR}/Release/oddytwo_av_tests"
    "${BUILD_DIR}/oddytwo_av_tests.exe" "${BUILD_DIR}/Release/oddytwo_av_tests.exe")
  list(REMOVE_DUPLICATES candidates)
  list(LENGTH candidates candidate_count)
  if(NOT candidate_count EQUAL 1)
    message(FATAL_ERROR
      "expected one built A/V test executable for classified controls; found [${candidates}]")
  endif()
  list(GET candidates 0 executable)
  set(${output_variable} "${executable}" PARENT_SCOPE)
endfunction()

function(find_tracer_test_executable output_variable)
  file(GLOB candidates LIST_DIRECTORIES false
    "${BUILD_DIR}/oddytwo_tracer" "${BUILD_DIR}/Release/oddytwo_tracer"
    "${BUILD_DIR}/oddytwo_tracer.exe" "${BUILD_DIR}/Release/oddytwo_tracer.exe")
  list(REMOVE_DUPLICATES candidates)
  list(LENGTH candidates candidate_count)
  if(NOT candidate_count EQUAL 1)
    message(FATAL_ERROR
      "expected one built tracer executable for guest controls; found [${candidates}]")
  endif()
  list(GET candidates 0 executable)
  set(${output_variable} "${executable}" PARENT_SCOPE)
endfunction()

function(ensure_built)
  if(NOT EXISTS "${BUILD_DIR}/CTestTestfile.cmake")
    set(configure_args -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release)
    if(SANITIZERS)
      list(APPEND configure_args -DODDYTWO_SANITIZERS=ON)
    endif()
    run_timed("configure" "${CMAKE_COMMAND}" -S "${SOURCE_DIR}" -B "${BUILD_DIR}" ${configure_args})
  endif()
  run_timed("build" "${CMAKE_COMMAND}" --build "${BUILD_DIR}" --config Release)
endfunction()

function(discover_cases output_variable)
  execute_process(
    COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${BUILD_DIR}" -N
    WORKING_DIRECTORY "${SOURCE_DIR}"
    TIMEOUT 20
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
  )
  if(NOT result EQUAL 0)
    message(FATAL_ERROR "CTest inventory discovery failed: ${error}${output}")
  endif()
  string(REPLACE "\r\n" "\n" output "${output}")
  string(REGEX MATCHALL "Test +#[0-9]+: [^\n]+" entries "${output}")
  set(cases)
  foreach(entry IN LISTS entries)
    if(entry MATCHES "\\(Disabled\\)")
      message(FATAL_ERROR "disabled CTest entry cannot satisfy required evidence: ${entry}")
    endif()
    if(NOT entry MATCHES "^Test +#[0-9]+: ([A-Za-z0-9_]+)$")
      message(FATAL_ERROR "unrecognized CTest inventory entry: ${entry}")
    endif()
    set(case_name "${CMAKE_MATCH_1}")
    list(APPEND cases "${case_name}")
  endforeach()
  set(${output_variable} "${cases}" PARENT_SCOPE)
endfunction()

function(assert_executed_inventory junit_path)
  if(NOT EXISTS "${junit_path}")
    message(FATAL_ERROR "CTest execution result file is missing: ${junit_path}")
  endif()
  file(READ "${junit_path}" junit_contents)
  if(junit_contents STREQUAL "")
    message(FATAL_ERROR "CTest execution result file is empty: ${junit_path}")
  endif()
  if(junit_contents MATCHES "<(skipped|failure|error)([ />])")
    message(FATAL_ERROR "CTest result contains skipped or failed evidence")
  endif()
  string(REGEX MATCH "<testsuite[^>]*>" suite_record "${junit_contents}")
  if(NOT suite_record)
    message(FATAL_ERROR "CTest result has no testsuite summary record")
  endif()
  foreach(counter IN ITEMS disabled skipped failures errors)
    if(suite_record MATCHES "${counter}=\"([0-9]+)\"")
      set(counter_value "${CMAKE_MATCH_1}")
      if(counter_value GREATER 0)
        message(FATAL_ERROR "CTest result reports ${counter_value} ${counter} cases")
      endif()
    endif()
  endforeach()
  string(REGEX MATCHALL "<testcase[^>]*>" records "${junit_contents}")
  set(actual)
  foreach(record IN LISTS records)
    if(NOT record MATCHES "name=\"([A-Za-z0-9_]+)\"")
      message(FATAL_ERROR "CTest result has a testcase without a recognized name: ${record}")
    endif()
    set(case_name "${CMAKE_MATCH_1}")
    if(record MATCHES "status=\"([^\"]+)\"")
      set(case_status "${CMAKE_MATCH_1}")
      if(NOT case_status STREQUAL "run")
        message(FATAL_ERROR "CTest required testcase was not executed: ${record}")
      endif()
    endif()
    list(APPEND actual "${case_name}")
  endforeach()
  if(NOT actual)
    message(FATAL_ERROR "CTest result recorded zero executed testcases")
  endif()
  set(unique_actual "${actual}")
  list(REMOVE_DUPLICATES unique_actual)
  list(LENGTH actual actual_count)
  list(LENGTH unique_actual unique_count)
  if(NOT actual_count EQUAL unique_count)
    message(FATAL_ERROR "CTest result contains duplicate required testcase records: [${actual}]")
  endif()
  set(expected "${_oddytwo_required_cases}")
  if(suite_record MATCHES "tests=\"([0-9]+)\"")
    set(summary_count "${CMAKE_MATCH_1}")
    if(NOT summary_count EQUAL actual_count)
      message(FATAL_ERROR "CTest summary recorded ${summary_count} tests but testcase records contain ${actual_count}")
    endif()
  endif()
  list(SORT actual)
  list(SORT expected)
  if(NOT "${actual}" STREQUAL "${expected}")
    message(FATAL_ERROR "executed CTest results differ from required cases; found=[${actual}], required=[${expected}]")
  endif()
  file(APPEND "${_oddytwo_report}" "executed required cases (${actual_count}): ${actual}\n")
  set(ODDYTWO_EXECUTED_CASES "${actual}" PARENT_SCOPE)
  set(ODDYTWO_EXECUTED_CASE_COUNT "${actual_count}" PARENT_SCOPE)
endfunction()

function(assert_cpu_case_registry)
  execute_process(
    COMMAND "${BUILD_DIR}/oddytwo_cpu_tests" --list-cases
    WORKING_DIRECTORY "${SOURCE_DIR}"
    TIMEOUT 10
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
  )
  if(NOT result EQUAL 0)
    message(FATAL_ERROR "CPU case registry failed: ${error}${output}")
  endif()
  string(STRIP "${output}" output)
  string(REPLACE "\r\n" "\n" output "${output}")
  string(REPLACE "\n" ";" actual "${output}")
  set(expected "${_oddytwo_expected_cpu_cases}")
  if(NOT actual)
    message(FATAL_ERROR "CPU executable reported an empty --list-cases inventory")
  endif()
  list(SORT actual)
  list(SORT expected)
  if(NOT "${actual}" STREQUAL "${expected}")
    message(FATAL_ERROR "CPU executable case inventory differs from registered required cases; found=[${actual}], required=[${expected}]")
  endif()
endfunction()

function(assert_api_case_registry)
  execute_process(
    COMMAND "${BUILD_DIR}/oddytwo_api_tests" --list-cases
    WORKING_DIRECTORY "${SOURCE_DIR}"
    TIMEOUT 10
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
  )
  if(NOT result EQUAL 0)
    message(FATAL_ERROR "API case registry failed: ${error}${output}")
  endif()
  string(STRIP "${output}" output)
  string(REPLACE "\r\n" "\n" output "${output}")
  string(REPLACE "\n" ";" actual "${output}")
  set(expected "${_oddytwo_expected_api_cases}")
  if(NOT actual)
    message(FATAL_ERROR "API executable reported an empty --list-cases inventory")
  endif()
  list(SORT actual)
  list(SORT expected)
  if(NOT "${actual}" STREQUAL "${expected}")
    message(FATAL_ERROR "API executable case inventory differs from registered required cases; found=[${actual}], required=[${expected}]")
  endif()
endfunction()

function(assert_av_case_registry)
  execute_process(
    COMMAND "${BUILD_DIR}/oddytwo_av_tests" --list-cases
    WORKING_DIRECTORY "${SOURCE_DIR}"
    TIMEOUT 10
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
  )
  if(NOT result EQUAL 0)
    message(FATAL_ERROR "A/V case registry failed: ${error}${output}")
  endif()
  string(STRIP "${output}" output)
  string(REPLACE "\r\n" "\n" output "${output}")
  string(REPLACE "\n" ";" actual "${output}")
  set(expected "${_oddytwo_expected_av_cases}")
  if(NOT actual)
    message(FATAL_ERROR "A/V executable reported an empty --list-cases inventory")
  endif()
  list(SORT actual)
  list(SORT expected)
  if(NOT "${actual}" STREQUAL "${expected}")
    message(FATAL_ERROR "A/V executable case inventory differs from required cases; found=[${actual}], required=[${expected}]")
  endif()
endfunction()

function(assert_exact_inventory)
  set(actual "${ARGN}")
  if(NOT actual)
    message(FATAL_ERROR "CTest discovered zero named cases")
  endif()
  foreach(required_case IN LISTS _oddytwo_required_cases)
    if(NOT required_case IN_LIST actual)
      message(FATAL_ERROR "missing required CTest case: ${required_case}")
    endif()
  endforeach()
  list(SORT actual)
  set(expected "${_oddytwo_required_cases}")
  list(SORT expected)
  if(NOT "${actual}" STREQUAL "${expected}")
    message(FATAL_ERROR "CTest inventory differs from required set; found=[${actual}], required=[${expected}]")
  endif()
endfunction()

function(run_fixture_executable case_name)
  execute_process(
    COMMAND "${FIXTURE_TEST_EXECUTABLE}" ${ARGN}
    WORKING_DIRECTORY "${SOURCE_DIR}"
    TIMEOUT 20
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
  )
  message(STATUS "${case_name} output:\n${output}${error}")
  if(NOT result EQUAL 0)
    message(FATAL_ERROR "${case_name} fixture assertion failed with exit ${result}")
  endif()
endfunction()

function(run_route_controls output_variable)
  set(controls "{}")
  set(control_causes "{}")
  find_tracer_test_executable(tracer_executable)
  set(control_root "${BUILD_DIR}/qualification-controls")
  if(DEFINED QUALIFICATION_RUN_ID AND NOT QUALIFICATION_RUN_ID STREQUAL "")
    set(control_root "${control_root}/${QUALIFICATION_RUN_ID}")
  else()
    string(RANDOM LENGTH 12 ALPHABET 0123456789abcdef control_nonce)
    set(control_root "${control_root}/${control_nonce}")
  endif()
  file(MAKE_DIRECTORY "${control_root}")

  execute_process(
    COMMAND "${CMAKE_COMMAND}" -E sleep 2
    WORKING_DIRECTORY "${SOURCE_DIR}"
    TIMEOUT 0.05
    RESULT_VARIABLE timeout_result
    OUTPUT_VARIABLE timeout_output
    ERROR_VARIABLE timeout_error
  )
  if(NOT timeout_result MATCHES "[Tt]imeout")
    message(FATAL_ERROR "timeout control did not produce a timeout result string: ${timeout_result}")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" -E false
    WORKING_DIRECTORY "${SOURCE_DIR}"
    TIMEOUT 5
    RESULT_VARIABLE ordinary_failure_result
    OUTPUT_VARIABLE ordinary_failure_output
    ERROR_VARIABLE ordinary_failure_error
  )
  if(ordinary_failure_result EQUAL 0 OR ordinary_failure_result MATCHES "[Tt]imeout")
    message(FATAL_ERROR "timeout classifier accepted an ordinary nonzero child result")
  endif()
  string(JSON controls SET "${controls}" timeout "\"rejected\"")
  oddytwo_json_string(timeout_cause "${timeout_result}")
  string(JSON control_causes SET "${control_causes}" timeout "${timeout_cause}")
  message(STATUS "control_timeout: rejected actual timed-out child; ordinary exit not classified as timeout")

  foreach(guest_mode IN ITEMS budget trap)
    execute_process(
      COMMAND "${CMAKE_COMMAND}" -E env "ODDYTWO_GUEST_CONTROL=${guest_mode}"
        "${tracer_executable}" guest_ram_progress
      WORKING_DIRECTORY "${SOURCE_DIR}"
      TIMEOUT 10
      RESULT_VARIABLE guest_result
      OUTPUT_VARIABLE guest_output
      ERROR_VARIABLE guest_error
    )
    set(guest_evidence "${guest_output}${guest_error}")
    if(NOT guest_result STREQUAL "1" OR
       NOT guest_evidence MATCHES "guest_control_rejected: ${guest_mode};")
      message(FATAL_ERROR
        "guest ${guest_mode} control did not reject the intended executed result: ${guest_result}; ${guest_evidence}")
    endif()
    if(guest_mode STREQUAL "budget" AND
       NOT guest_evidence MATCHES "stop=WORK_LIMIT ticks=5 work=5")
      message(FATAL_ERROR "guest budget control did not prove a real pre-target work stop: ${guest_evidence}")
    elseif(guest_mode STREQUAL "trap" AND
           NOT guest_evidence MATCHES "stop=UNSUPPORTED_OPCODE pc=400h opcode=06h ticks=2 work=2")
      message(FATAL_ERROR "guest trap control lacks actual PC/opcode/progress evidence: ${guest_evidence}")
    endif()
    if(guest_mode STREQUAL "trap")
      set(guest_control_name guest_failure)
      set(guest_cause "UNSUPPORTED_OPCODE at PC 0400h with opcode 06h after two guest ticks")
    else()
      set(guest_control_name guest_budget)
      set(guest_cause "WORK_LIMIT after five guest ticks before target tick seven")
    endif()
    string(JSON controls SET "${controls}" "${guest_control_name}" "\"rejected\"")
    oddytwo_json_string(guest_cause_json "${guest_cause}")
    string(JSON control_causes SET "${control_causes}" "${guest_control_name}" "${guest_cause_json}")
    message(STATUS "control_guest_${guest_mode}: rejected with exact guest stop evidence")
  endforeach()

  execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env ODDYTWO_GUEST_CONTROL=unexpected
      "${tracer_executable}" guest_ram_progress
    WORKING_DIRECTORY "${SOURCE_DIR}"
    TIMEOUT 10
    RESULT_VARIABLE guest_noop_result
    OUTPUT_VARIABLE guest_noop_output
    ERROR_VARIABLE guest_noop_error
  )
  set(guest_noop_evidence "${guest_noop_output}${guest_noop_error}")
  if(NOT guest_noop_result STREQUAL "2" OR
     guest_noop_evidence MATCHES "guest_control_rejected:")
    message(FATAL_ERROR "guest control classifier accepted an unrelated error/no-op: ${guest_noop_evidence}")
  endif()
  string(JSON controls SET "${controls}" guest_unrelated_error "\"rejected\"")
  oddytwo_json_string(guest_noop_cause "unrelated injected guest-control error did not classify as expected rejection")
  string(JSON control_causes SET "${control_causes}" guest_unrelated_error "${guest_noop_cause}")

  set(evidence_modes missing empty skipped)
  foreach(evidence_mode IN LISTS evidence_modes)
    set(evidence_dir "${control_root}/evidence-${evidence_mode}")
    file(MAKE_DIRECTORY "${evidence_dir}")
    set(evidence_path "${evidence_dir}/ctest-results.xml")
    if(evidence_mode STREQUAL "empty")
      file(WRITE "${evidence_path}" "")
      set(expected_diagnostic "CTest execution result file is empty")
    elseif(evidence_mode STREQUAL "skipped")
      file(WRITE "${evidence_path}"
        "<testsuites><testsuite tests=\"1\" skipped=\"1\"><testcase name=\"guest_ram_progress\" status=\"notrun\"><skipped/></testcase></testsuite></testsuites>\n")
      set(expected_diagnostic "CTest result contains skipped or failed evidence")
    else()
      set(expected_diagnostic "CTest execution result file is missing")
    endif()
    execute_process(
      COMMAND "${CMAKE_COMMAND}"
        "-DSOURCE_DIR=${SOURCE_DIR}"
        "-DBUILD_DIR=${evidence_dir}"
        "-DFIXTURE_TEST_MODE=inventory_evidence_probe"
        "-DEVIDENCE_PATH=${evidence_path}"
        -P "${_oddytwo_check_script}"
      WORKING_DIRECTORY "${SOURCE_DIR}"
      TIMEOUT 10
      RESULT_VARIABLE evidence_result
      OUTPUT_VARIABLE evidence_output
      ERROR_VARIABLE evidence_error
    )
    set(evidence_log "${evidence_output}${evidence_error}")
    if(evidence_result EQUAL 0 OR NOT evidence_log MATCHES "${expected_diagnostic}")
      message(FATAL_ERROR
        "${evidence_mode} execution evidence control was not rejected by the same inventory parser: ${evidence_log}")
    endif()
    string(JSON controls SET "${controls}" "evidence_${evidence_mode}" "\"rejected\"")
    string(JSON control_causes SET "${control_causes}" "evidence_${evidence_mode}" "\"${evidence_mode} execution evidence\"")
    message(STATUS "control_evidence_${evidence_mode}: rejected by executed-inventory parser")
  endforeach()
  set(${output_variable} "${controls}" PARENT_SCOPE)
  set(ODDYTWO_CONTROL_CAUSES_JSON "${control_causes}" PARENT_SCOPE)
endfunction()

if(DEFINED FIXTURE_TEST_MODE AND NOT FIXTURE_TEST_MODE STREQUAL "")
  if(FIXTURE_TEST_MODE STREQUAL "fixture_rebuild_digest")
    set(primary_shim "${FIXTURE_PRIMARY_DIR}/shim.bin")
    set(primary_cartridge "${FIXTURE_PRIMARY_DIR}/cartridge.bin")
    set(rebuilt_shim "${FIXTURE_REBUILT_DIR}/shim.bin")
    set(rebuilt_cartridge "${FIXTURE_REBUILT_DIR}/cartridge.bin")
    foreach(path IN ITEMS "${primary_shim}" "${primary_cartridge}" "${rebuilt_shim}" "${rebuilt_cartridge}")
      if(NOT EXISTS "${path}")
        message(FATAL_ERROR "generated fixture is missing: ${path}")
      endif()
    endforeach()
    file(SIZE "${primary_shim}" primary_shim_size)
    file(SIZE "${primary_cartridge}" primary_cartridge_size)
    file(SIZE "${rebuilt_shim}" rebuilt_shim_size)
    file(SIZE "${rebuilt_cartridge}" rebuilt_cartridge_size)
    if(NOT primary_shim_size EQUAL 1024 OR NOT rebuilt_shim_size EQUAL 1024)
      message(FATAL_ERROR "fixture shim extent must be 1024 bytes; primary=${primary_shim_size}, rebuilt=${rebuilt_shim_size}")
    endif()
    if(NOT primary_cartridge_size EQUAL 2048 OR NOT rebuilt_cartridge_size EQUAL 2048)
      message(FATAL_ERROR "fixture cartridge extent must be 2048 bytes; primary=${primary_cartridge_size}, rebuilt=${rebuilt_cartridge_size}")
    endif()
    file(SHA256 "${primary_shim}" primary_shim_sha256)
    file(SHA256 "${primary_cartridge}" primary_cartridge_sha256)
    file(SHA256 "${rebuilt_shim}" rebuilt_shim_sha256)
    file(SHA256 "${rebuilt_cartridge}" rebuilt_cartridge_sha256)
    if(NOT primary_shim_sha256 STREQUAL rebuilt_shim_sha256 OR
       NOT primary_cartridge_sha256 STREQUAL rebuilt_cartridge_sha256)
      message(FATAL_ERROR "independent fixture SHA-256 values differ")
    endif()
    run_fixture_executable(fixture_rebuild_digest fixture_rebuild_digest
      "${primary_shim}" "${primary_cartridge}"
      "${rebuilt_shim}" "${rebuilt_cartridge}")
    message(STATUS "Fixture SHA-256: shim=${primary_shim_sha256}; cartridge=${primary_cartridge_sha256}")
  elseif(FIXTURE_TEST_MODE STREQUAL "fixture_extent_listing")
    set(primary_shim "${FIXTURE_PRIMARY_DIR}/shim.bin")
    set(primary_cartridge "${FIXTURE_PRIMARY_DIR}/cartridge.bin")
    run_fixture_executable(fixture_extent_listing fixture_extent_listing
      "${primary_shim}" "${primary_cartridge}")
    foreach(asset IN ITEMS shim cartridge)
      execute_process(
        COMMAND "${FIXTURE_EMITTER_EXECUTABLE}" --probe-overrun "${asset}"
        WORKING_DIRECTORY "${SOURCE_DIR}"
        TIMEOUT 20
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
      )
      if(NOT result EQUAL 0)
        message(FATAL_ERROR "${asset} adjacent/empty write boundary probe failed: ${output}${error}")
      endif()
      message(STATUS "${asset} extent rejects empty and cross-boundary writes")
    endforeach()
  elseif(FIXTURE_TEST_MODE STREQUAL "inventory_evidence_probe")
    if(NOT DEFINED EVIDENCE_PATH OR EVIDENCE_PATH STREQUAL "")
      message(FATAL_ERROR "inventory evidence probe is missing EVIDENCE_PATH")
    endif()
    assert_executed_inventory("${EVIDENCE_PATH}")
    message(FATAL_ERROR "inventory evidence probe unexpectedly accepted invalid records")
  elseif(FIXTURE_TEST_MODE STREQUAL "installed_consumer_smoke")
    set(stage_dir "${BUILD_DIR}/stage")
    set(package_dir "${stage_dir}/lib/cmake/OddyTwo")
    foreach(path IN ITEMS
        "${stage_dir}/include/oddytwo/machine.h"
        "${stage_dir}/lib/cmake/OddyTwo/OddyTwoTargets.cmake"
        "${package_dir}/OddyTwoConfig.cmake"
        "${package_dir}/OddyTwoConfigVersion.cmake")
      if(NOT EXISTS "${path}")
        message(FATAL_ERROR "installed consumer package input is missing: ${path}")
      endif()
    endforeach()
    file(GLOB staged_library "${stage_dir}/lib/liboddytwo.*" "${stage_dir}/lib/oddytwo.*")
    if(NOT staged_library)
      message(FATAL_ERROR "installed consumer library is missing")
    endif()
    foreach(path IN ITEMS
        "${package_dir}/OddyTwoTargets.cmake"
        "${package_dir}/OddyTwoTargets-release.cmake"
        "${package_dir}/OddyTwoConfig.cmake"
        "${package_dir}/OddyTwoConfigVersion.cmake")
      if(EXISTS "${path}")
        file(READ "${path}" package_contents)
        string(FIND "${package_contents}" "${SOURCE_DIR}" source_path_position)
        string(FIND "${package_contents}" "${BUILD_DIR}" build_path_position)
        if(NOT source_path_position EQUAL -1 OR NOT build_path_position EQUAL -1)
          message(FATAL_ERROR "installed package metadata contains a source/build path: ${path}")
        endif()
      endif()
    endforeach()
    set(consumer_sanitizer_status "disabled")
    if(EXISTS "${BUILD_DIR}/sanitizer-status.txt")
      file(STRINGS "${BUILD_DIR}/sanitizer-status.txt" sanitizer_status_lines)
      if("status=supported" IN_LIST sanitizer_status_lines)
        set(consumer_sanitizer_status "supported")
      elseif("status=unavailable" IN_LIST sanitizer_status_lines)
        set(consumer_sanitizer_status "unavailable")
      endif()
    endif()
    set(collision_consumer_argument)
    if(DEFINED ODDYTWO_COLLISION_FIXTURE_DIR)
      list(APPEND collision_consumer_argument
        "-DODDYTWO_COLLISION_FIXTURE_DIR=${ODDYTWO_COLLISION_FIXTURE_DIR}")
    endif()
    run_timed("installed consumer qualification"
      "${CMAKE_COMMAND}"
      "-DSOURCE_DIR=${SOURCE_DIR}"
      "-DBUILD_DIR=${BUILD_DIR}"
      "-DODDYTWO_STAGE_DIR=${stage_dir}"
      "-DODDYTWO_CTEST_COMMAND=${CMAKE_CTEST_COMMAND}"
      "-DODDYTWO_SANITIZER_STATUS=${consumer_sanitizer_status}"
      "-DODDYTWO_HELLO_CARTRIDGE_PATH=${ODDYTWO_HELLO_CARTRIDGE_PATH}"
      "-DODDYTWO_JOYSTICK_CARTRIDGE_PATH=${ODDYTWO_JOYSTICK_CARTRIDGE_PATH}"
      "-DODDYTWO_JOYSTICK_FIRMWARE_PATH=${ODDYTWO_JOYSTICK_FIRMWARE_PATH}"
      ${collision_consumer_argument}
      "-DSANITIZERS=${SANITIZERS}"
      -P "${SOURCE_DIR}/tools/check-installed-consumer.cmake")
    foreach(marker IN LISTS _oddytwo_required_consumer_markers _oddytwo_required_package_markers)
      oddytwo_count_proof_marker("${marker}_EXTRA\nNOT ${marker}\n" "${marker}" "cmake" bad_count)
      oddytwo_count_proof_marker("-- ${marker}\n-- ${marker}\n" "${marker}" "cmake" duplicate_count)
      oddytwo_count_proof_marker("-- 1: ${marker}\n1: ${marker}\n-- -- ${marker}\n" "${marker}" "cmake" cross_prefix_count)
      if(NOT bad_count EQUAL 0 OR NOT duplicate_count EQUAL 2 OR NOT cross_prefix_count EQUAL 0)
        message(FATAL_ERROR "outer proof-record classifier accepted decorated or lost duplicate records")
      endif()
      oddytwo_count_proof_marker("${run_timed_output}" "${marker}" "cmake" marker_count)
      if(NOT marker_count EQUAL 1)
        message(FATAL_ERROR
          "installed consumer qualification marker '${marker}' occurred ${marker_count} times in executed test output")
      endif()
    endforeach()
    set(installed_consumer_report "${BUILD_DIR}/installed-consumer-report.txt")
    if(NOT EXISTS "${installed_consumer_report}")
      message(FATAL_ERROR "installed consumer qualification report is missing")
    endif()
    file(READ "${installed_consumer_report}" installed_consumer_evidence)
    if(NOT installed_consumer_evidence MATCHES "result=passed" OR
       NOT installed_consumer_evidence MATCHES "source_denial=verified")
      message(FATAL_ERROR "installed consumer qualification report does not record a successful source-denied route")
    endif()
    if(consumer_sanitizer_status STREQUAL "supported")
      set(expected_benchmark_mode semantic)
    else()
      set(expected_benchmark_mode timed)
    endif()
    oddytwo_count_proof_marker("${run_timed_output}" "consumer_benchmark_semantics: PASS" "cmake" benchmark_semantics_count)
    oddytwo_extract_benchmark_json("${run_timed_output}" benchmark_json benchmark_json_count)
    if(NOT benchmark_semantics_count EQUAL 1 OR NOT benchmark_json_count EQUAL 1 OR
       benchmark_json STREQUAL "")
      message(FATAL_ERROR "installed benchmark semantics or JSON record is absent or duplicated")
    endif()
    string(JSON benchmark_schema ERROR_VARIABLE benchmark_json_error GET "${benchmark_json}" schema)
    if(NOT benchmark_json_error STREQUAL "NOTFOUND" OR
       NOT benchmark_schema STREQUAL "oddytwo-installed-benchmark-v1")
      message(FATAL_ERROR "installed benchmark JSON is invalid or truncated")
    endif()
    string(JSON benchmark_mode ERROR_VARIABLE benchmark_json_error GET "${benchmark_json}" mode)
    string(JSON benchmark_performance ERROR_VARIABLE benchmark_json_error GET "${benchmark_json}" performance)
    string(JSON benchmark_clock_backend ERROR_VARIABLE benchmark_json_error GET "${benchmark_json}" monotonic_backend)
    string(JSON benchmark_rss_backend ERROR_VARIABLE benchmark_json_error GET "${benchmark_json}" rss_backend)
    if(NOT benchmark_json_error STREQUAL "NOTFOUND" OR
       NOT benchmark_mode STREQUAL expected_benchmark_mode)
      message(FATAL_ERROR "installed benchmark JSON mode does not match sanitizer-status evidence")
    endif()
    set(benchmark_pass_count 0)
    set(benchmark_unavailable_count 0)
    set(benchmark_instrumented_count 0)
    oddytwo_count_proof_marker("${run_timed_output}" "consumer_benchmark_measurement: PASS" "cmake" benchmark_pass_count)
    oddytwo_count_proof_marker("${run_timed_output}" "consumer_benchmark_measurement: UNAVAILABLE" "cmake" benchmark_unavailable_count)
    oddytwo_count_proof_marker("${run_timed_output}" "consumer_benchmark_measurement: NOT_MEASURED_INSTRUMENTED" "cmake" benchmark_instrumented_count)
    if(expected_benchmark_mode STREQUAL "semantic")
      if(NOT benchmark_performance STREQUAL "not-measured-instrumented" OR
         NOT benchmark_instrumented_count EQUAL 1 OR benchmark_pass_count GREATER 0 OR
         benchmark_unavailable_count GREATER 0 OR
         benchmark_json MATCHES "\"(throughput_trials|throughput_min|api_call_count|call_latency_count|call_latency_samples_sorted|driver_elapsed_trials|process_peak_rss|caller_output_buffer_bytes)\"")
        message(FATAL_ERROR "instrumented benchmark claimed or emitted numeric performance data")
      endif()
    elseif(benchmark_performance STREQUAL "measured")
      if(NOT benchmark_pass_count EQUAL 1 OR benchmark_unavailable_count GREATER 0 OR
         benchmark_instrumented_count GREATER 0)
        message(FATAL_ERROR "ordinary measured benchmark lacks exactly one measurement pass record")
      endif()
      foreach(numeric_field IN ITEMS throughput_min throughput_median throughput_max
          api_call_count pressure_count call_latency_count call_latency_min
          call_latency_median call_latency_p95_nearest_rank call_latency_max
          process_peak_rss caller_frame_buffer_bytes caller_frame_metadata_buffer_bytes
          caller_audio_buffer_bytes caller_output_buffer_bytes)
        string(JSON numeric_type ERROR_VARIABLE benchmark_json_error TYPE "${benchmark_json}" ${numeric_field})
        if(NOT benchmark_json_error STREQUAL "NOTFOUND" OR NOT numeric_type STREQUAL "NUMBER")
          message(FATAL_ERROR "measured benchmark JSON field '${numeric_field}' is missing or non-numeric")
        endif()
      endforeach()
      string(JSON throughput_trials_length ERROR_VARIABLE benchmark_json_error LENGTH "${benchmark_json}" throughput_trials)
      string(JSON driver_trials_length ERROR_VARIABLE benchmark_json_error LENGTH "${benchmark_json}" driver_elapsed_trials)
      if(NOT benchmark_json_error STREQUAL "NOTFOUND" OR NOT throughput_trials_length EQUAL 3 OR
         NOT driver_trials_length EQUAL 3)
        message(FATAL_ERROR "measured benchmark JSON does not contain three per-trial results")
      endif()
    elseif(benchmark_performance STREQUAL "unavailable")
      if(NOT benchmark_unavailable_count EQUAL 1 OR benchmark_pass_count GREATER 0 OR
         benchmark_instrumented_count GREATER 0 OR
         benchmark_json MATCHES "\"(throughput_trials|throughput_min|api_call_count|call_latency_count|call_latency_samples_sorted|driver_elapsed_trials|process_peak_rss|caller_output_buffer_bytes)\"")
        message(FATAL_ERROR "unavailable benchmark contains numeric success evidence")
      endif()
    else()
      message(FATAL_ERROR "ordinary benchmark JSON has unknown performance disposition '${benchmark_performance}'")
    endif()
    if(NOT EXISTS "${BUILD_DIR}/benchmark-report.json")
      message(FATAL_ERROR "validated installed benchmark-report.json is missing")
    endif()
    file(READ "${BUILD_DIR}/benchmark-report.json" benchmark_report_file)
    string(STRIP "${benchmark_report_file}" benchmark_report_value)
    if(NOT benchmark_report_value STREQUAL benchmark_json)
      message(FATAL_ERROR "benchmark report file differs from the single validated child JSON record")
    endif()
    foreach(private_path IN ITEMS "${SOURCE_DIR}" "${BUILD_DIR}")
      string(FIND "${benchmark_json}" "${private_path}" private_path_position)
      if(NOT private_path_position EQUAL -1)
        message(FATAL_ERROR "path-free benchmark JSON contains a private workspace path")
      endif()
    endforeach()
    set(darwin_benchmark_qualified FALSE)
    if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin" AND
       EXISTS "${BUILD_DIR}/compiler-identity.txt")
      file(STRINGS "${BUILD_DIR}/compiler-identity.txt" darwin_system_identity
        REGEX "^System: Darwin( |$)")
      if(darwin_system_identity)
        set(darwin_benchmark_qualified TRUE)
      endif()
    endif()
    set(expected_driver_controls noop drain-omitted)
    if(darwin_benchmark_qualified AND expected_benchmark_mode STREQUAL "timed")
      oddytwo_count_proof_marker("${installed_consumer_evidence}"
        "benchmark_clock_backend_compiled=1" "cmake" backend_compiled_count)
      if(NOT backend_compiled_count EQUAL 1)
        message(FATAL_ERROR "Darwin build is qualified but the consumer did not compile its monotonic backend")
      endif()
      list(APPEND expected_driver_controls clock-failed clock-unchanged clock-backward clock-overflow)
      if(benchmark_performance STREQUAL "measured" AND
         (NOT benchmark_clock_backend STREQUAL "clock_gettime/CLOCK_MONOTONIC" OR
          NOT benchmark_rss_backend STREQUAL "getrusage/RUSAGE_SELF/ru_maxrss"))
        message(FATAL_ERROR "measured Darwin evidence does not name its qualified clock and RSS backends")
      elseif(benchmark_performance STREQUAL "unavailable" AND
             (NOT benchmark_clock_backend STREQUAL "unavailable" OR
              NOT benchmark_rss_backend STREQUAL "unavailable"))
        message(FATAL_ERROR "unavailable Darwin evidence retains a misleading measurement backend")
      endif()
    elseif(darwin_benchmark_qualified AND expected_benchmark_mode STREQUAL "semantic")
      oddytwo_count_proof_marker("${installed_consumer_evidence}"
        "benchmark_clock_backend_compiled=1" "cmake" backend_compiled_count)
      if(NOT backend_compiled_count EQUAL 1 OR
         NOT benchmark_clock_backend STREQUAL "not-sampled" OR
         NOT benchmark_rss_backend STREQUAL "not-sampled")
        message(FATAL_ERROR "instrumented Darwin route did not preserve semantic-only benchmark mode")
      endif()
    elseif(expected_benchmark_mode STREQUAL "timed" AND
           benchmark_performance STREQUAL "unavailable" AND
           (NOT benchmark_clock_backend STREQUAL "unavailable" OR
            NOT benchmark_rss_backend STREQUAL "unavailable"))
      message(FATAL_ERROR "unqualified timed route reports a false clock or RSS backend")
    endif()
    foreach(control IN LISTS expected_driver_controls)
      if(control STREQUAL "noop")
        set(expected_cause "no-progress")
      elseif(control STREQUAL "clock-failed")
        set(expected_cause "clock-call-failed")
      elseif(control STREQUAL "clock-unchanged")
        set(expected_cause "clock-not-advancing")
      elseif(control STREQUAL "clock-backward")
        set(expected_cause "clock-backward")
      elseif(control STREQUAL "clock-overflow")
        set(expected_cause "clock-conversion-overflow")
      else()
        set(expected_cause "pressure-without-drain")
      endif()
      oddytwo_count_proof_marker("${installed_consumer_evidence}"
        "driver_control_${control}=rejected:${expected_cause}" "cmake" control_record_count)
      if(NOT control_record_count EQUAL 1)
        message(FATAL_ERROR "benchmark driver control '${control}' lacks exactly one cause-specific rejection")
      endif()
    endforeach()
    file(APPEND "${_oddytwo_report}"
      "\ninstalled consumer evidence:\n${installed_consumer_evidence}\n"
      "path-free benchmark JSON:\n${benchmark_json}\n")
  else()
    message(FATAL_ERROR "unknown FIXTURE_TEST_MODE=${FIXTURE_TEST_MODE}")
  endif()
  return()
endif()

# Fingerprint the actual working-tree build inputs, including untracked files.
# HEAD is only a base revision: local edits are intentionally supported.
function(source_snapshot digest_variable inputs_variable)
  file(GLOB_RECURSE source_inputs LIST_DIRECTORIES false RELATIVE "${SOURCE_DIR}"
    "${SOURCE_DIR}/include/*" "${SOURCE_DIR}/src/*"
    "${SOURCE_DIR}/tests/*" "${SOURCE_DIR}/tools/*")
  list(APPEND source_inputs CMakeLists.txt)
  list(SORT source_inputs)
  set(records "")
  set(input_json "")
  set(separator "")
  foreach(input IN LISTS source_inputs)
    file(SHA256 "${SOURCE_DIR}/${input}" input_sha256)
    string(APPEND records "${input_sha256}  ${input}\n")
    string(REPLACE "\\" "\\\\" escaped_input "${input}")
    string(REPLACE "\"" "\\\"" escaped_input "${escaped_input}")
    string(REPLACE "\n" "\\n" escaped_input "${escaped_input}")
    string(REPLACE "\r" "\\r" escaped_input "${escaped_input}")
    string(REPLACE "\t" "\\t" escaped_input "${escaped_input}")
    string(APPEND input_json "${separator}{\"file\": \"${escaped_input}\", \"sha256\": \"${input_sha256}\"}")
    set(separator ", ")
  endforeach()
  string(SHA256 source_digest "${records}")
  set(${digest_variable} "${source_digest}" PARENT_SCOPE)
  set(${inputs_variable} "${input_json}" PARENT_SCOPE)
endfunction()

function(write_fixture_manifest)
  source_snapshot(final_source_digest final_source_inputs)
  if(NOT final_source_digest STREQUAL initial_source_digest)
    message(FATAL_ERROR "source inputs changed during the check; no fixture manifest written")
  endif()
  set(shim_path "${BUILD_DIR}/fixture/shim.bin")
  set(cartridge_path "${BUILD_DIR}/fixture/cartridge.bin")
  foreach(path IN ITEMS "${shim_path}" "${cartridge_path}")
    if(NOT EXISTS "${path}")
      message(FATAL_ERROR "cannot write fixture manifest; missing ${path}")
    endif()
  endforeach()
  file(SIZE "${shim_path}" shim_extent)
  file(SIZE "${cartridge_path}" cartridge_extent)
  file(SHA256 "${shim_path}" shim_sha256)
  file(SHA256 "${cartridge_path}" cartridge_sha256)
  file(SHA256 "${SOURCE_DIR}/tools/emit_diagnostic.c" emitter_sha256)
  file(SHA256 "${SOURCE_DIR}/tests/fixture.c" listing_sha256)
  file(STRINGS "${BUILD_DIR}/compiler-identity.txt" compiler_identity_lines)
  foreach(line IN LISTS compiler_identity_lines)
    if(line MATCHES "^Compiler ID: (.+)$")
      set(compiler_id "${CMAKE_MATCH_1}")
    elseif(line MATCHES "^Compiler version: (.+)$")
      set(compiler_version "${CMAKE_MATCH_1}")
    elseif(line MATCHES "^CMake version: (.+)$")
      set(cmake_version "${CMAKE_MATCH_1}")
    endif()
  endforeach()
  if(NOT DEFINED compiler_id OR NOT DEFINED compiler_version OR NOT DEFINED cmake_version)
    message(FATAL_ERROR "compiler/CMake identity record is incomplete")
  endif()
  execute_process(
    COMMAND git -C "${SOURCE_DIR}" rev-parse HEAD
    TIMEOUT 10
    RESULT_VARIABLE revision_result
    OUTPUT_VARIABLE source_revision
    ERROR_VARIABLE revision_error
    OUTPUT_STRIP_TRAILING_WHITESPACE
  )
  if(NOT revision_result EQUAL 0)
    message(FATAL_ERROR "could not record source revision: ${revision_error}")
  endif()
  if(DEFINED QUALIFICATION_RUN_ID)
    if(sanitizer_option)
      set(manifest_build_root "build/qualification/sanitized")
    else()
      set(manifest_build_root "build/qualification/ordinary")
    endif()
    set(manifest_command
      "cmake -DSOURCE_DIR=. -DBUILD_DIR=${manifest_build_root} -DSANITIZERS=${sanitizer_option} -P tools/check.cmake")
  else()
    set(manifest_command "cmake -P tools/check.cmake")
  endif()
  set(manifest "{\n")
  string(APPEND manifest "  \"schema\": \"oddytwo-diagnostic-fixture-v2\",\n")
  string(APPEND manifest "  \"source_base_revision\": \"${source_revision}\",\n")
  string(APPEND manifest "  \"source_snapshot\": {\"algorithm\": \"sha256 of sorted sha256-two-spaces-relative-path-newline records\", \"sha256\": \"${final_source_digest}\", \"inputs\": [${final_source_inputs}]},\n")
  string(APPEND manifest "  \"sanitizers_requested\": ${sanitizer_manifest_boolean},\n")
  string(APPEND manifest "  \"toolchain\": {\"language\": \"C17\", \"cmake_version\": \"${cmake_version}\", \"compiler_id\": \"${compiler_id}\", \"compiler_version\": \"${compiler_version}\"},\n")
  string(APPEND manifest "  \"reproduction\": {\"command\": \"${manifest_command}\", \"emitter_sha256\": \"${emitter_sha256}\", \"listing_sha256\": \"${listing_sha256}\"},\n")
  string(APPEND manifest "  \"profile_id\": \"synthetic_ntsc_8244\",\n")
  string(APPEND manifest "  \"board_id\": \"unbanked_2k\",\n")
  string(APPEND manifest "  \"guest_route\": {\"internal_shim_entry\": \"0100h\", \"scheduled_snapshot\": {\"guest_tick\": 17, \"keyboard_rows\": [1, 0, 0, 0, 0, 0, 0, 0], \"joystick_ports\": [21, 18]}, \"release_snapshot_tick\": 32, \"literal_ram_at_tick_7_and_88\": {\"20h\": \"5Ah\", \"23h\": \"E8h\", \"24h\": \"EAh\", \"25h\": \"EDh\", \"26h\": \"5Ah\", \"27h\": \"5Ah\"}, \"tick_88_retired_instructions\": 47, \"bounded_call\": {\"target_tick\": 200, \"work_limit\": 32, \"guest_ticks\": 32, \"work_units\": 32}, \"av_dispatch_ledger\": {\"tone_a9_write\": 111, \"color_a3_write\": 126, \"sprite_attributes_write\": 145, \"display_enable_write\": 169, \"interrupt_enable\": 171}, \"pixels\": {\"correct\": {\"sprite_x26_y40\": \"0Dh\", \"grid_x28_y40\": \"0Ch\"}, \"no_input\": {\"sprite_x26_y40\": \"0Fh\", \"grid_x28_y40\": \"0Eh\"}, \"wrong_key_column\": {\"sprite_x26_y40\": \"09h\", \"grid_x28_y40\": \"0Ch\"}, \"wrong_time\": {\"sprite_x26_y40\": \"0Fh\", \"grid_x28_y40\": \"0Ch\"}, \"ports_swapped\": {\"sprite_x26_y40\": \"0Dh\", \"grid_x28_y40\": \"0Bh\"}}, \"audio\": {\"period_ticks\": 91, \"records_through_23933\": 263, \"valid_silence_tick\": 91, \"correct_tone_a9\": \"EAh\", \"no_input_tone_a9\": \"FFh\", \"swapped_port_tone_a9\": \"EDh\"}, \"frames\": [5984, 11967, 17950, 23933], \"first_frame_irq_count\": 2, \"vblank_marker\": \"5Ah\", \"collision_marker\": \"5Ah\"},\n")
  string(APPEND manifest "  \"expected_result_ancestry\": {\"description\": \"Intel instruction bytes/costs support the reset and A/V guest instruction ledger, RAM[20h]=5Ah at tick 7, and 47 retired instructions through tick 88. Keyboard/joystick literals and the later pixel/sample tables are maintained separately from the emitter and production helpers. The route checks input-driven sprite/grid pixels, LSB-first circular tone samples, repeated A1 service acknowledgement, VBlank/collision markers, and bounded frame/audio output. Highest-column encoding, selected display timing, A7/overlap/open-bus behavior, and indexed color conversion are explicit synthetic source-model conventions. Hash agreement establishes repeatability only.\", \"sources\": [\"https://bitsavers.trailing-edge.com/components/intel/8048/9800270D_MCS-48_Family_Users_Manual_Jul78.pdf\", \"https://atarihq.com/danb/files/o2doc.pdf\", \"https://www.videogameconsolelibrary.com/images/Manuals/78_Magnavox_Odyssey_2-Service_Manual.pdf\", \"https://github.com/mamedev/mame/blob/6791b703df25abfee13d3c4973a98a148584d066/src/mame/philips/odyssey2.cpp\"], \"hardware_equivalence\": \"not claimed\"},\n")
  string(APPEND manifest "  \"assets\": [\n")
  string(APPEND manifest "    {\"id\": \"original_reset_shim\", \"file\": \"shim.bin\", \"extent_bytes\": ${shim_extent}, \"sha256\": \"${shim_sha256}\", \"source_rights\": \"project-authored test source licensed Apache-2.0\", \"generated_bytes_rights\": \"generated for local and CI tests; excluded from release assets\"},\n")
  string(APPEND manifest "    {\"id\": \"original_cartridge\", \"file\": \"cartridge.bin\", \"extent_bytes\": ${cartridge_extent}, \"sha256\": \"${cartridge_sha256}\", \"source_rights\": \"project-authored test source licensed Apache-2.0\", \"generated_bytes_rights\": \"generated for local and CI tests; excluded from release assets\"}\n")
  string(APPEND manifest "  ],\n")
  string(APPEND manifest "  \"not_included\": [\"BIOS\", \"character ROM\", \"voice data\", \"game data\"]\n")
  string(APPEND manifest "}\n")
  file(WRITE "${BUILD_DIR}/fixture/manifest.json" "${manifest}")
endfunction()

function(oddytwo_json_string output_variable value)
  string(REPLACE "\\" "\\\\" escaped "${value}")
  string(REPLACE "\"" "\\\"" escaped "${escaped}")
  string(REPLACE "\n" "\\n" escaped "${escaped}")
  string(REPLACE "\r" "\\r" escaped "${escaped}")
  string(REPLACE "\t" "\\t" escaped "${escaped}")
  set(${output_variable} "\"${escaped}\"" PARENT_SCOPE)
endfunction()

function(oddytwo_json_array output_variable)
  set(json "[")
  set(separator "")
  foreach(value IN LISTS ARGN)
    oddytwo_json_string(quoted "${value}")
    string(APPEND json "${separator}${quoted}")
    set(separator ",")
  endforeach()
  string(APPEND json "]")
  set(${output_variable} "${json}" PARENT_SCOPE)
endfunction()

function(write_lane_report lane_status)
  source_snapshot(final_source_digest final_source_inputs)
  if(NOT final_source_digest STREQUAL initial_source_digest)
    message(FATAL_ERROR "source inputs changed during qualification; no lane report written")
  endif()
  if(DEFINED QUALIFICATION_RUN_ID AND NOT QUALIFICATION_RUN_ID STREQUAL "")
    set(run_id "${QUALIFICATION_RUN_ID}")
  else()
    string(RANDOM LENGTH 32 ALPHABET 0123456789abcdef run_id)
  endif()
  if(SANITIZERS)
    set(mode sanitized)
    set(sanitizer_requested true)
    file(STRINGS "${BUILD_DIR}/sanitizer-status.txt" status_lines)
    file(READ "${BUILD_DIR}/sanitizer-status.txt" status_text)
    if("status=supported" IN_LIST status_lines)
      set(sanitizer_available true)
      set(sanitizer_executed true)
      set(sanitizer_status supported)
    else()
      set(sanitizer_available false)
      set(sanitizer_executed false)
      set(sanitizer_status unavailable)
    endif()
  else()
    set(mode ordinary)
    set(sanitizer_requested false)
    set(sanitizer_available false)
    set(sanitizer_executed false)
    set(sanitizer_status not-requested)
    set(status_text "sanitizers were not requested")
  endif()

  file(STRINGS "${BUILD_DIR}/compiler-identity.txt" identity_lines)
  foreach(line IN LISTS identity_lines)
    if(line MATCHES "^Compiler ID: (.+)$")
      set(compiler_id "${CMAKE_MATCH_1}")
    elseif(line MATCHES "^Compiler version: (.+)$")
      set(compiler_version "${CMAKE_MATCH_1}")
    elseif(line MATCHES "^CMake version: (.+)$")
      set(cmake_version "${CMAKE_MATCH_1}")
    elseif(line MATCHES "^System: (.+)$")
      set(system_name "${CMAKE_MATCH_1}")
    elseif(line MATCHES "^System version: (.*)$")
      set(system_version "${CMAKE_MATCH_1}")
    elseif(line MATCHES "^Architecture: (.*)$")
      set(architecture "${CMAKE_MATCH_1}")
    elseif(line MATCHES "^Generator: (.+)$")
      set(generator "${CMAKE_MATCH_1}")
    elseif(line MATCHES "^Build type: (.*)$")
      set(build_type "${CMAKE_MATCH_1}")
    endif()
  endforeach()
  foreach(field IN ITEMS compiler_id compiler_version cmake_version system_name architecture generator build_type)
    if(NOT DEFINED ${field} OR "${${field}}" STREQUAL "")
      message(FATAL_ERROR "actual path-free toolchain metadata field ${field} is missing")
    endif()
  endforeach()

  execute_process(
    COMMAND git -C "${SOURCE_DIR}" rev-parse HEAD
    TIMEOUT 10
    RESULT_VARIABLE revision_result
    OUTPUT_VARIABLE source_revision
    ERROR_VARIABLE revision_error
    OUTPUT_STRIP_TRAILING_WHITESPACE
  )
  if(NOT revision_result EQUAL 0)
    message(FATAL_ERROR "could not bind lane report to source base revision: ${revision_error}")
  endif()

  set(report "{}")
  oddytwo_json_string(quoted "oddytwo-qualification-lane-v1")
  string(JSON report SET "${report}" schema "${quoted}")
  oddytwo_json_string(quoted "${run_id}")
  string(JSON report SET "${report}" run_id "${quoted}")
  oddytwo_json_string(quoted "${mode}")
  string(JSON report SET "${report}" mode "${quoted}")
  oddytwo_json_string(quoted "${lane_status}")
  string(JSON report SET "${report}" result "${quoted}")
  oddytwo_json_string(quoted "${source_revision}")
  string(JSON report SET "${report}" source_base_revision "${quoted}")
  set(source_snapshot_object "{}")
  oddytwo_json_string(quoted "${final_source_digest}")
  string(JSON source_snapshot_object SET "${source_snapshot_object}" sha256 "${quoted}")
  oddytwo_json_string(quoted "sha256 of sorted sha256-two-spaces-relative-path-newline records")
  string(JSON source_snapshot_object SET "${source_snapshot_object}" algorithm "${quoted}")
  string(JSON source_snapshot_object SET "${source_snapshot_object}" inputs "[${final_source_inputs}]")
  string(JSON report SET "${report}" source_snapshot "${source_snapshot_object}")

  set(toolchain_object "{}")
  oddytwo_json_string(quoted "${compiler_id}")
  oddytwo_json_string(language_json "C17")
  string(JSON toolchain_object SET "${toolchain_object}" language "${language_json}")
  string(JSON toolchain_object SET "${toolchain_object}" compiler_id "${quoted}")
  oddytwo_json_string(quoted "${compiler_version}")
  string(JSON toolchain_object SET "${toolchain_object}" compiler_version "${quoted}")
  oddytwo_json_string(quoted "${cmake_version}")
  string(JSON toolchain_object SET "${toolchain_object}" cmake_version "${quoted}")
  oddytwo_json_string(quoted "${generator}")
  string(JSON toolchain_object SET "${toolchain_object}" generator "${quoted}")
  oddytwo_json_string(quoted "${build_type}")
  string(JSON toolchain_object SET "${toolchain_object}" build_type "${quoted}")
  oddytwo_json_string(quoted "${system_name}")
  string(JSON toolchain_object SET "${toolchain_object}" system "${quoted}")
  oddytwo_json_string(quoted "${system_version}")
  string(JSON toolchain_object SET "${toolchain_object}" system_version "${quoted}")
  oddytwo_json_string(quoted "${architecture}")
  string(JSON toolchain_object SET "${toolchain_object}" architecture "${quoted}")
  string(JSON report SET "${report}" toolchain "${toolchain_object}")

  set(sanitizers_object "{}")
  string(JSON sanitizers_object SET "${sanitizers_object}" requested "${sanitizer_requested}")
  string(JSON sanitizers_object SET "${sanitizers_object}" available "${sanitizer_available}")
  string(JSON sanitizers_object SET "${sanitizers_object}" executed "${sanitizer_executed}")
  oddytwo_json_string(quoted "${sanitizer_status}")
  string(JSON sanitizers_object SET "${sanitizers_object}" status "${quoted}")
  string(REGEX REPLACE "^status=[^\n]*\n" "" sanitizer_reason "${status_text}")
  string(REGEX REPLACE "^reason=" "" sanitizer_reason "${sanitizer_reason}")
  string(REGEX REPLACE "\n.*$" "" sanitizer_reason "${sanitizer_reason}")
  oddytwo_json_string(quoted "${sanitizer_reason}")
  string(JSON sanitizers_object SET "${sanitizers_object}" reason "${quoted}")
  string(JSON report SET "${report}" sanitizers "${sanitizers_object}")

  if(lane_status STREQUAL "unavailable")
    file(WRITE "${BUILD_DIR}/lane-report.json" "${report}\n")
    return()
  endif()

  if(NOT EXISTS "${BUILD_DIR}/fixture/manifest.json" OR
     NOT EXISTS "${BUILD_DIR}/benchmark-report.json" OR
     NOT EXISTS "${BUILD_DIR}/character-route-report.json" OR
     NOT EXISTS "${BUILD_DIR}/installed-consumer-report.txt")
    message(FATAL_ERROR "completed lane lacks fixture, benchmark, character, or installed-consumer evidence")
  endif()
  file(READ "${BUILD_DIR}/fixture/manifest.json" manifest_json)
  file(READ "${BUILD_DIR}/benchmark-report.json" benchmark_json)
  string(STRIP "${benchmark_json}" benchmark_json)
  file(READ "${BUILD_DIR}/installed-consumer-report.txt" consumer_report)
  file(READ "${BUILD_DIR}/character-route-report.json" character_report)
  string(JSON manifest_schema ERROR_VARIABLE manifest_error GET "${manifest_json}" schema)
  if(NOT manifest_error STREQUAL "NOTFOUND" OR
     NOT manifest_schema STREQUAL "oddytwo-diagnostic-fixture-v2")
    message(FATAL_ERROR "fixture manifest has invalid schema")
  endif()
  string(JSON asset_shim GET "${manifest_json}" assets 0)
  string(JSON asset_cartridge GET "${manifest_json}" assets 1)
  string(JSON route_profile GET "${manifest_json}" profile_id)
  string(JSON route_board GET "${manifest_json}" board_id)
  string(JSON reproduction GET "${manifest_json}" reproduction)
  file(GLOB staged_libraries LIST_DIRECTORIES FALSE
    "${BUILD_DIR}/stage/lib/liboddytwo.*" "${BUILD_DIR}/stage/lib/oddytwo.*")
  list(REMOVE_DUPLICATES staged_libraries)
  list(LENGTH staged_libraries staged_library_count)
  if(NOT staged_library_count EQUAL 1)
    message(FATAL_ERROR "completed lane has ambiguous relocated library artifact")
  endif()
  list(GET staged_libraries 0 staged_library)
  file(SHA256 "${staged_library}" staged_library_sha256)
  oddytwo_json_string(benchmark_run_id "${run_id}")
  oddytwo_json_string(benchmark_library_digest "${staged_library_sha256}")
  string(JSON benchmark_json SET "${benchmark_json}" lane_run_id "${benchmark_run_id}")
  string(JSON benchmark_json SET "${benchmark_json}" installed_library_sha256 "${benchmark_library_digest}")
  string(REGEX MATCH "(^|\n)backend=([^\n]+)" backend_record "${consumer_report}")
  if(NOT backend_record)
    message(FATAL_ERROR "installed consumer report does not identify the actual source-denial backend")
  endif()
  set(source_denial_backend "${CMAKE_MATCH_2}")
  string(FIND "${consumer_report}" "source_denial=verified" source_denial_position)
  if(source_denial_position EQUAL -1)
    message(FATAL_ERROR "installed consumer source-denial proof is absent")
  endif()

  oddytwo_json_string(quoted "${staged_library_sha256}")
  set(installed_library_object "{}")
  string(JSON installed_library_object SET "${installed_library_object}" sha256 "${quoted}")
  string(JSON report SET "${report}" installed_library "${installed_library_object}")
  set(source_denial_object "{}")
  oddytwo_json_string(quoted "${source_denial_backend}")
  string(JSON source_denial_object SET "${source_denial_object}" backend "${quoted}")
  oddytwo_json_string(quoted "verified")
  string(JSON source_denial_object SET "${source_denial_object}" result "${quoted}")
  string(JSON report SET "${report}" source_denial "${source_denial_object}")
  set(route_object "{}")
  oddytwo_json_string(quoted "${route_profile}")
  string(JSON route_object SET "${route_object}" profile_id "${quoted}")
  oddytwo_json_string(quoted "${route_board}")
  string(JSON route_object SET "${route_object}" board_id "${quoted}")
  oddytwo_json_string(quoted "original_reset_shim")
  string(JSON route_object SET "${route_object}" shim_route_id "${quoted}")
  oddytwo_json_string(quoted "original_cartridge")
  string(JSON route_object SET "${route_object}" cartridge_route_id "${quoted}")
  string(JSON report SET "${report}" route "${route_object}")
  set(fixtures_object "{}")
  string(JSON fixtures_object SET "${fixtures_object}" shim "${asset_shim}")
  string(JSON fixtures_object SET "${fixtures_object}" cartridge "${asset_cartridge}")
  string(JSON fixtures_object SET "${fixtures_object}" recipe "${reproduction}")
  string(JSON report SET "${report}" fixtures "${fixtures_object}")
  string(JSON report SET "${report}" character_fixture "${character_report}")
  if(ODDYTWO_JOYSTICK_CARTRIDGE_PATH)
    if(NOT EXISTS "${BUILD_DIR}/joystick-route-report.json")
      message(FATAL_ERROR "completed lane lacks installed joystick execution evidence")
    endif()
    file(READ "${BUILD_DIR}/joystick-route-report.json" joystick_report)
    string(JSON report SET "${report}" joystick_fixture "${joystick_report}")
  endif()
  if(ODDYTWO_HELLO_CARTRIDGE_PATH)
    if(NOT EXISTS "${BUILD_DIR}/hello-route-report.json")
      message(FATAL_ERROR "completed lane lacks installed Hello execution evidence")
    endif()
    file(READ "${BUILD_DIR}/hello-route-report.json" hello_report)
    string(JSON report SET "${report}" hello_fixture "${hello_report}")
  endif()
  if(DEFINED ODDYTWO_COLLISION_FIXTURE_DIR)
    if(NOT EXISTS "${BUILD_DIR}/collision-route-report.json")
      message(FATAL_ERROR "completed lane lacks installed Collision execution evidence")
    endif()
    file(READ "${BUILD_DIR}/collision-route-report.json" collision_report)
    string(JSON report SET "${report}" collision_fixture "${collision_report}")
  endif()

  list(LENGTH _oddytwo_required_cases required_case_count)
  list(LENGTH discovered_cases discovered_case_count)
  if(NOT DEFINED ODDYTWO_EXECUTED_CASE_COUNT OR NOT DEFINED ODDYTWO_EXECUTED_CASES)
    message(FATAL_ERROR "complete lane report requested before executed case inventory was validated")
  endif()
  oddytwo_json_array(required_cases_json ${_oddytwo_required_cases})
  oddytwo_json_array(discovered_cases_json ${discovered_cases})
  oddytwo_json_array(executed_cases_json ${ODDYTWO_EXECUTED_CASES})
  set(inventory_object "{}")
  string(JSON inventory_object SET "${inventory_object}" required_count "${required_case_count}")
  string(JSON inventory_object SET "${inventory_object}" discovered_count "${discovered_case_count}")
  string(JSON inventory_object SET "${inventory_object}" executed_count "${ODDYTWO_EXECUTED_CASE_COUNT}")
  string(JSON inventory_object SET "${inventory_object}" skipped_count "0")
  string(JSON inventory_object SET "${inventory_object}" required_cases "${required_cases_json}")
  string(JSON inventory_object SET "${inventory_object}" discovered_cases "${discovered_cases_json}")
  string(JSON inventory_object SET "${inventory_object}" executed_cases "${executed_cases_json}")
  string(JSON report SET "${report}" inventory "${inventory_object}")
  string(JSON report SET "${report}" controls "${_oddytwo_control_json}")
  string(JSON report SET "${report}" control_causes "${_oddytwo_control_causes_json}")
  string(JSON report SET "${report}" benchmark "${benchmark_json}")
  string(JSON report SET "${report}" benchmark_controls "${_oddytwo_benchmark_controls_json}")
  set(stage_timings_json "[")
  set(stage_separator "")
  file(STRINGS "${BUILD_DIR}/check-report.txt" stage_timing_lines REGEX " seconds$")
  foreach(stage_line IN LISTS stage_timing_lines)
    if(stage_line MATCHES "^(.+): ([0-9]+(\\.[0-9]+)?) seconds$")
      set(stage_name "${CMAKE_MATCH_1}")
      set(stage_seconds "${CMAKE_MATCH_2}")
      set(stage_record "{}")
      oddytwo_json_string(stage_name_json "${stage_name}")
      string(JSON stage_record SET "${stage_record}" name "${stage_name_json}")
      string(JSON stage_record SET "${stage_record}" seconds "${stage_seconds}")
      if(stage_name STREQUAL "installed consumer qualification")
        oddytwo_json_string(stage_scope_json "nested-in-ctest")
      else()
        oddytwo_json_string(stage_scope_json "lane-stage")
      endif()
      string(JSON stage_record SET "${stage_record}" scope "${stage_scope_json}")
      string(APPEND stage_timings_json "${stage_separator}${stage_record}")
      set(stage_separator ",")
    endif()
  endforeach()
  string(APPEND stage_timings_json "]")
  string(JSON report SET "${report}" nested_stage_timings "${stage_timings_json}")
  oddytwo_json_array(consumer_markers_json ${_oddytwo_required_consumer_markers})
  oddytwo_json_array(package_markers_json ${_oddytwo_required_package_markers})
  set(all_markers ${_oddytwo_required_consumer_markers} ${_oddytwo_required_package_markers})
  oddytwo_json_array(all_markers_json ${all_markers})
  string(JSON report SET "${report}" consumer_markers "${consumer_markers_json}")
  string(JSON report SET "${report}" package_markers "${package_markers_json}")
  string(JSON report SET "${report}" qualification_markers "${all_markers_json}")
  file(WRITE "${BUILD_DIR}/lane-report.json" "${report}\n")
endfunction()

if(DEFINED NEGATIVE_CONTROL AND NOT NEGATIVE_CONTROL STREQUAL "")
  if(NOT ALREADY_BUILT)
    ensure_built()
  elseif(NOT EXISTS "${BUILD_DIR}/CTestTestfile.cmake")
    message(FATAL_ERROR "negative control was told the build is ready, but CTestTestfile.cmake is missing")
  endif()
  discover_cases(discovered_cases)
  assert_exact_inventory(${discovered_cases})
  assert_cpu_case_registry()
  assert_api_case_registry()
  assert_av_case_registry()

  if(NEGATIVE_CONTROL STREQUAL "wrong_literal")
    execute_process(
      COMMAND "${CMAKE_COMMAND}" -E env ODDYTWO_EXPECT_RAM=5B
        "${CMAKE_CTEST_COMMAND}" --test-dir "${BUILD_DIR}" --output-on-failure
        -R "^guest_ram_progress$"
      WORKING_DIRECTORY "${SOURCE_DIR}"
      TIMEOUT 20
      RESULT_VARIABLE result
      OUTPUT_VARIABLE output
      ERROR_VARIABLE error
    )
    if(result EQUAL 0)
      message(FATAL_ERROR "wrong_literal control unexpectedly accepted its injected expectation")
    endif()
    set(control_text "${output}${error}")
    string(FIND "${control_text}"
      "guest_ram_progress: expected RAM[20h]=5Bh, got 5Ah" mismatch_position)
    if(NOT result EQUAL 8 OR mismatch_position EQUAL -1)
      message(FATAL_ERROR "wrong_literal control failed for an unrelated reason:\n${control_text}")
    endif()
    message(FATAL_ERROR "ODDYTWO_CONTROL_EXPECTED_REJECTION:wrong_literal\n${control_text}")
  elseif(NEGATIVE_CONTROL STREQUAL "input_wrong" OR
         NEGATIVE_CONTROL STREQUAL "input_missing")
    if(NEGATIVE_CONTROL STREQUAL "input_wrong")
      set(input_mode wrong)
      set(expected_mismatch
        "keyboard_joystick_guest: input_literal_mismatch control=wrong vector=key-r0-c0 expected=E8h actual=08h")
    else()
      set(input_mode missing)
      set(expected_mismatch
        "keyboard_joystick_guest: input_literal_mismatch control=missing vector=key-r0-c0 expected=E8h actual=F8h")
    endif()
    execute_process(
      COMMAND "${CMAKE_COMMAND}" -E env "ODDYTWO_INPUT_CONTROL=${input_mode}"
        "${CMAKE_CTEST_COMMAND}" --test-dir "${BUILD_DIR}" --output-on-failure
        -R "^keyboard_joystick_guest$"
      WORKING_DIRECTORY "${SOURCE_DIR}"
      TIMEOUT 20
      RESULT_VARIABLE result
      OUTPUT_VARIABLE output
      ERROR_VARIABLE error
    )
    if(result EQUAL 0)
      message(FATAL_ERROR "${NEGATIVE_CONTROL} input control unexpectedly matched the correct literal")
    endif()
    set(control_text "${output}${error}")
    string(FIND "${control_text}" "${expected_mismatch}" mismatch_position)
    if(NOT result EQUAL 8 OR mismatch_position EQUAL -1)
      message(FATAL_ERROR "${NEGATIVE_CONTROL} input control failed for an unrelated reason:\n${control_text}")
    endif()
    message(FATAL_ERROR "ODDYTWO_CONTROL_EXPECTED_REJECTION:${NEGATIVE_CONTROL}\n${control_text}")
  elseif(NEGATIVE_CONTROL MATCHES "^(wrong_pixel|wrong_sample|missing_video|missing_audio)$")
    find_av_test_executable(av_test_executable)
    execute_process(
      COMMAND "${av_test_executable}" guest_av_tracer "${NEGATIVE_CONTROL}"
      WORKING_DIRECTORY "${SOURCE_DIR}"
      TIMEOUT 10
      RESULT_VARIABLE result
      OUTPUT_VARIABLE output
      ERROR_VARIABLE error
    )
    if(NOT "${result}" STREQUAL "1")
      message(FATAL_ERROR
        "A/V control ${NEGATIVE_CONTROL} must exit 1 at its intended assertion; got [${result}]:\n${output}${error}")
    endif()
    set(control_text "${output}${error}")
    if(NEGATIVE_CONTROL STREQUAL "wrong_pixel")
      set(expected_assertion
        "guest_av_tracer: literal_pixel_mismatch control=wrong_pixel expected=0Ah actual=09h")
    elseif(NEGATIVE_CONTROL STREQUAL "wrong_sample")
      set(expected_assertion
        "guest_av_tracer: literal_audio_mismatch control=wrong_sample expected=0 actual=32767")
    elseif(NEGATIVE_CONTROL STREQUAL "missing_video")
      set(expected_assertion
        "guest_av_tracer: required_video_missing control=missing_video")
    else()
      set(expected_assertion
        "guest_av_tracer: required_audio_missing control=missing_audio")
    endif()
    string(FIND "${control_text}" "${expected_assertion}" assertion_position)
    if(assertion_position EQUAL -1)
      message(FATAL_ERROR
        "A/V control ${NEGATIVE_CONTROL} failed for an unrelated reason:\n${control_text}")
    endif()
    message(FATAL_ERROR
      "ODDYTWO_CONTROL_EXPECTED_REJECTION:${NEGATIVE_CONTROL}\n${control_text}")
  elseif(NEGATIVE_CONTROL STREQUAL "omit_required")
    set(omitted_cases "${discovered_cases}")
    list(REMOVE_ITEM omitted_cases guest_ram_progress)
    assert_exact_inventory(${omitted_cases})
  else()
    message(FATAL_ERROR "unknown NEGATIVE_CONTROL=${NEGATIVE_CONTROL}")
  endif()
endif()

if(NOT DEFINED NEGATIVE_CONTROL OR NEGATIVE_CONTROL STREQUAL "")
  source_snapshot(initial_source_digest initial_source_inputs)
  file(REMOVE "${BUILD_DIR}/fixture/manifest.json")
  if(SANITIZERS)
    set(sanitizer_manifest_boolean true)
    file(WRITE "${_oddytwo_report}" "OddyTwo canonical check\nmode=ASan+UBSan\n")
    set(sanitizer_option ON)
  else()
    set(sanitizer_manifest_boolean false)
    file(WRITE "${_oddytwo_report}" "OddyTwo canonical check\nmode=ordinary\n")
    set(sanitizer_option OFF)
  endif()
  file(APPEND "${_oddytwo_report}"
    "control builds: skipped after the canonical build; isolated controls reuse built targets\n"
    "API test build: compiles a private core copy so seeded guest-time hooks stay out of the installed library\n")
  set(collision_configure_argument)
  if(DEFINED ODDYTWO_COLLISION_FIXTURE_DIR)
    list(APPEND collision_configure_argument
      "-DODDYTWO_COLLISION_FIXTURE_DIR:PATH=${ODDYTWO_COLLISION_FIXTURE_DIR}")
  endif()
  run_timed("configure" "${CMAKE_COMMAND}" -S "${SOURCE_DIR}" -B "${BUILD_DIR}"
    -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
    "-DODDYTWO_HELLO_CARTRIDGE_PATH:FILEPATH=${ODDYTWO_HELLO_CARTRIDGE_PATH}"
    "-DODDYTWO_JOYSTICK_CARTRIDGE_PATH:FILEPATH=${ODDYTWO_JOYSTICK_CARTRIDGE_PATH}"
    "-DODDYTWO_JOYSTICK_FIRMWARE_PATH:FILEPATH=${ODDYTWO_JOYSTICK_FIRMWARE_PATH}"
    ${collision_configure_argument}
    "-DODDYTWO_SANITIZERS=${sanitizer_option}")
  if(SANITIZERS)
    if(NOT EXISTS "${BUILD_DIR}/sanitizer-status.txt")
      message(FATAL_ERROR "sanitizer configuration did not record its compile/link result")
    endif()
    file(STRINGS "${BUILD_DIR}/sanitizer-status.txt" sanitizer_status_lines)
    file(READ "${BUILD_DIR}/sanitizer-status.txt" sanitizer_status)
    if(NOT "status=supported" IN_LIST sanitizer_status_lines)
      if(EXISTS "${BUILD_DIR}/compiler-identity.txt")
        file(READ "${BUILD_DIR}/compiler-identity.txt" compiler_identity)
      else()
        set(compiler_identity "compiler identity: unavailable\n")
      endif()
      file(APPEND "${_oddytwo_report}" "sanitizer result: unavailable\n${sanitizer_status}${compiler_identity}")
      message(STATUS "ASan/UBSan unavailable; no sanitizer suite was executed. See ${_oddytwo_report}")
      write_lane_report(unavailable)
      return()
    endif()
  endif()
  run_timed("build" "${CMAKE_COMMAND}" --build "${BUILD_DIR}" --config Release)
  discover_cases(discovered_cases)
  assert_exact_inventory(${discovered_cases})
  assert_cpu_case_registry()
  assert_api_case_registry()
  assert_av_case_registry()
  run_route_controls(_oddytwo_control_json)
  set(_oddytwo_control_causes_json "${ODDYTWO_CONTROL_CAUSES_JSON}")

  # Keep the final CTest record tied to the genuine passing inventory.
  foreach(control IN ITEMS wrong_literal input_wrong input_missing wrong_pixel
                           wrong_sample missing_video missing_audio omit_required)
    execute_process(
      COMMAND "${CMAKE_COMMAND}" -E time "${CMAKE_COMMAND}" "-DNEGATIVE_CONTROL=${control}"
        "-DSOURCE_DIR=${SOURCE_DIR}" "-DBUILD_DIR=${BUILD_DIR}"
        "-DSANITIZERS=${SANITIZERS}" -DALREADY_BUILT=ON
        -P "${_oddytwo_check_script}"
      WORKING_DIRECTORY "${SOURCE_DIR}"
      TIMEOUT 70
      RESULT_VARIABLE control_result
      OUTPUT_VARIABLE control_output
      ERROR_VARIABLE control_error
    )
    append_external_timing("negative control ${control}" "${control_output}" "${control_error}")
    if(control_result EQUAL 0)
      message(FATAL_ERROR "negative control ${control} unexpectedly succeeded")
    endif()
    set(control_text "${control_output}${control_error}")
    if(control STREQUAL "wrong_literal")
      string(FIND "${control_text}"
        "ODDYTWO_CONTROL_EXPECTED_REJECTION:wrong_literal" diagnostic_position)
    elseif(control STREQUAL "input_wrong" OR control STREQUAL "input_missing")
      string(FIND "${control_text}"
        "ODDYTWO_CONTROL_EXPECTED_REJECTION:${control}" diagnostic_position)
    elseif(control MATCHES "^(wrong_pixel|wrong_sample|missing_video|missing_audio)$")
      string(FIND "${control_text}"
        "ODDYTWO_CONTROL_EXPECTED_REJECTION:${control}" diagnostic_position)
    else()
      string(FIND "${control_text}" "missing required CTest case: guest_ram_progress" diagnostic_position)
    endif()
    if(diagnostic_position EQUAL -1)
      message(FATAL_ERROR "negative control ${control} failed for the wrong reason:\n${control_text}")
    endif()
    string(JSON _oddytwo_control_json SET "${_oddytwo_control_json}" "${control}" "\"rejected\"")
    string(JSON _oddytwo_control_causes_json SET "${_oddytwo_control_causes_json}" "${control}" "\"exact intended assertion\"")
    message(STATUS "Negative control ${control} correctly rejected its invalid evidence")
  endforeach()

  set(stage_dir "${BUILD_DIR}/stage")
  run_timed("install" "${CMAKE_COMMAND}" --install "${BUILD_DIR}" --config Release --prefix "${stage_dir}")
  check_native_stage_guard("${stage_dir}")
  if(NOT EXISTS "${stage_dir}/include/oddytwo/machine.h")
    message(FATAL_ERROR "installed native header is missing")
  endif()
  if(NOT EXISTS "${stage_dir}/lib/cmake/OddyTwo/OddyTwoTargets.cmake")
    message(FATAL_ERROR "installed CMake target export is missing")
  endif()
  if(NOT EXISTS "${stage_dir}/lib/cmake/OddyTwo/OddyTwoConfig.cmake" OR
     NOT EXISTS "${stage_dir}/lib/cmake/OddyTwo/OddyTwoConfigVersion.cmake")
    message(FATAL_ERROR "installed CMake package config or version metadata is missing")
  endif()
  file(GLOB staged_library "${stage_dir}/lib/liboddytwo.*" "${stage_dir}/lib/oddytwo.*")
  if(NOT staged_library)
    message(FATAL_ERROR "installed native library is missing")
  endif()

  execute_process(
    COMMAND "${CMAKE_COMMAND}" -E time "${CMAKE_COMMAND}" -E env ODDYTWO_EXPECT_RAM=5A
      "${CMAKE_CTEST_COMMAND}" --test-dir "${BUILD_DIR}"
      --output-on-failure
      --output-junit "${BUILD_DIR}/ctest-results.xml"
    WORKING_DIRECTORY "${SOURCE_DIR}"
    TIMEOUT 120
    RESULT_VARIABLE test_result
    OUTPUT_VARIABLE test_output
    ERROR_VARIABLE test_error
  )
  append_external_timing("test" "${test_output}" "${test_error}")
  message(STATUS "CTest output:\n${test_output}${test_error}")
  assert_executed_inventory("${BUILD_DIR}/ctest-results.xml")
  if(NOT test_result EQUAL 0)
    message(FATAL_ERROR "required CTest suite failed with exit ${test_result}")
  endif()

  foreach(marker IN LISTS _oddytwo_required_package_markers)
    string(REGEX REPLACE ": PASS$" "" marker_name "${marker}")
    string(JSON _oddytwo_control_json SET "${_oddytwo_control_json}" "${marker_name}" "\"rejected\"")
    string(JSON _oddytwo_control_causes_json SET "${_oddytwo_control_causes_json}" "${marker_name}" "\"exact installed-package outcome\"")
  endforeach()
  file(STRINGS "${BUILD_DIR}/installed-consumer-report.txt" benchmark_control_lines
    REGEX "^driver_control_")
  set(_oddytwo_benchmark_controls_json "{}")
  set(_oddytwo_benchmark_control_count 0)
  foreach(control_line IN LISTS benchmark_control_lines)
    if(NOT control_line MATCHES "^driver_control_([^=]+)=rejected:([A-Za-z0-9-]+)$")
      message(FATAL_ERROR "malformed benchmark driver control record: ${control_line}")
    endif()
    set(benchmark_control_name "${CMAKE_MATCH_1}")
    set(benchmark_control_cause "${CMAKE_MATCH_2}")
    string(JSON _oddytwo_benchmark_controls_json SET "${_oddytwo_benchmark_controls_json}"
      "${benchmark_control_name}" "\"rejected:${benchmark_control_cause}\"")
    math(EXPR _oddytwo_benchmark_control_count "${_oddytwo_benchmark_control_count} + 1")
  endforeach()
  if(SANITIZERS)
    set(expected_benchmark_control_count 2)
  elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
    set(expected_benchmark_control_count 6)
  else()
    set(expected_benchmark_control_count 2)
  endif()
  if(NOT _oddytwo_benchmark_control_count EQUAL expected_benchmark_control_count)
    message(FATAL_ERROR
      "benchmark driver control inventory is incomplete: ${_oddytwo_benchmark_control_count}/${expected_benchmark_control_count}")
  endif()

  if(NOT EXISTS "${BUILD_DIR}/compiler-identity.txt")
    message(FATAL_ERROR "actual compiler identity record is missing")
  endif()
  write_fixture_manifest()
  if(NOT EXISTS "${BUILD_DIR}/fixture/manifest.json")
    message(FATAL_ERROR "build-tree fixture manifest is missing")
  endif()
  file(READ "${BUILD_DIR}/compiler-identity.txt" compiler_identity)
  file(READ "${BUILD_DIR}/sanitizer-status.txt" sanitizer_status)
  file(APPEND "${_oddytwo_report}" "\n${compiler_identity}${sanitizer_status}")
  message(STATUS "Compiler identity:\n${compiler_identity}")
  message(STATUS "Measured stage report: ${_oddytwo_report}")
  write_lane_report(passed)
  message(STATUS "Path-free lane report: ${BUILD_DIR}/lane-report.json")

endif()
