cmake_minimum_required(VERSION 3.21)

function(oddytwo_fail detail)
  if(DEFINED _oddytwo_local_report AND EXISTS "${_oddytwo_local_report}")
    file(APPEND "${_oddytwo_local_report}" "result=failed\nfailure=${detail}\n")
  endif()
  if(DEFINED _oddytwo_workspace AND NOT _oddytwo_workspace STREQUAL "" AND
     DEFINED _oddytwo_temp_root AND EXISTS "${_oddytwo_workspace}/.oddytwo-owned-workspace")
    file(REAL_PATH "${_oddytwo_workspace}" cleanup_workspace)
    oddytwo_path_within("${cleanup_workspace}" "${_oddytwo_temp_root}" cleanup_workspace_in_temp)
    if(cleanup_workspace_in_temp)
      file(REMOVE_RECURSE "${cleanup_workspace}")
    endif()
  endif()
  message(FATAL_ERROR "installed consumer qualification: ${detail}")
endfunction()

function(oddytwo_path_within path root output_variable)
  if(path STREQUAL root)
    set(${output_variable} TRUE PARENT_SCOPE)
    return()
  endif()
  string(LENGTH "${root}" root_length)
  string(LENGTH "${path}" path_length)
  if(path_length LESS root_length OR root_length EQUAL 0)
    set(${output_variable} FALSE PARENT_SCOPE)
    return()
  endif()
  string(SUBSTRING "${path}" 0 ${root_length} prefix)
  if(prefix STREQUAL root)
    string(SUBSTRING "${path}" ${root_length} 1 separator)
    if(separator STREQUAL "/")
      set(${output_variable} TRUE PARENT_SCOPE)
      return()
    endif()
  endif()
  set(${output_variable} FALSE PARENT_SCOPE)
endfunction()

function(oddytwo_paths_overlap left right output_variable)
  oddytwo_path_within("${left}" "${right}" left_inside_right)
  oddytwo_path_within("${right}" "${left}" right_inside_left)
  if(left_inside_right OR right_inside_left)
    set(${output_variable} TRUE PARENT_SCOPE)
  else()
    set(${output_variable} FALSE PARENT_SCOPE)
  endif()
endfunction()

function(oddytwo_sandbox_quote input output_variable)
  if(input MATCHES "[\n\r]")
    oddytwo_fail("sandbox policy path contains an unsupported line break")
  endif()
  string(REPLACE "\\" "\\\\" escaped "${input}")
  string(REPLACE "\"" "\\\"" escaped "${escaped}")
  set(${output_variable} "\"${escaped}\"" PARENT_SCOPE)
endfunction()

function(oddytwo_run_sandbox profile label output_variable error_variable result_variable)
  execute_process(
    COMMAND "${CMAKE_COMMAND}" -E time
      "${_oddytwo_sandbox_exec}" -f "${profile}" ${ARGN}
    WORKING_DIRECTORY "${_oddytwo_workspace}"
    TIMEOUT 25
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
  )
  set(combined "${output}${error}")
  if(combined MATCHES "Elapsed time \\(seconds\\): ([0-9]+(\\.[0-9]+)?)")
    set(duration "${CMAKE_MATCH_1}")
  else()
    set(duration "unavailable")
  endif()
  string(REPLACE "${_oddytwo_workspace}/" "temp/" safe_label "${label}")
  file(APPEND "${_oddytwo_local_report}" "stage_${safe_label}_seconds=${duration}\n")
  set(${output_variable} "${output}" PARENT_SCOPE)
  set(${error_variable} "${error}" PARENT_SCOPE)
  set(${result_variable} "${result}" PARENT_SCOPE)
endfunction()

function(oddytwo_require_child_success label result output error)
  if(NOT "${result}" MATCHES "^[0-9]+$" OR NOT result EQUAL 0)
    oddytwo_fail("${label} did not complete successfully (result=${result}): ${output}${error}")
  endif()
endfunction()

function(oddytwo_require_expected_failure label result output error)
  if(NOT "${result}" MATCHES "^[0-9]+$" OR result EQUAL 0)
    oddytwo_fail("${label} did not produce an ordinary nonzero child exit (result=${result}): ${output}${error}")
  endif()
endfunction()

function(oddytwo_classify_denied_read result output error expected_path output_variable)
  set(combined "${output}${error}")
  string(TOLOWER "${combined}" lower)
  string(FIND "${combined}" "${expected_path}" denied_path_position)
  # cmake -E cat returns 1 and names the unreadable file. A sandbox
  # launch error can also say "Operation not permitted"; it proves no read.
  if("${result}" STREQUAL "1" AND NOT denied_path_position EQUAL -1 AND
     NOT lower MATCHES "sandbox_apply|sandbox_init|sandbox-exec:" AND
     (lower MATCHES "operation not permitted" OR lower MATCHES "permission denied"))
    set(${output_variable} TRUE PARENT_SCOPE)
  else()
    set(${output_variable} FALSE PARENT_SCOPE)
  endif()
endfunction()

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

function(oddytwo_marker_failure output reason_variable)
  foreach(marker IN LISTS _oddytwo_required_consumer_markers)
    oddytwo_count_proof_marker("${output}" "${marker}" "ctest" count)
    if(NOT count EQUAL 1)
      set(${reason_variable} "required marker '${marker}' occurred ${count} times" PARENT_SCOPE)
      return()
    endif()
  endforeach()
  set(${reason_variable} "" PARENT_SCOPE)
endfunction()

function(oddytwo_copy_prefix source_prefix destination_prefix)
  file(COPY "${source_prefix}/" DESTINATION "${destination_prefix}")
  file(REAL_PATH "${destination_prefix}" copied_real)
  oddytwo_path_within("${copied_real}" "${_oddytwo_workspace_real}" copied_in_workspace)
  if(NOT copied_in_workspace OR copied_real STREQUAL "${_oddytwo_source_real}" OR
     copied_real STREQUAL "${_oddytwo_build_real}")
    oddytwo_fail("a copied package path escaped its validated disposable workspace")
  endif()
  file(GLOB_RECURSE entries LIST_DIRECTORIES TRUE "${destination_prefix}/*")
  foreach(entry IN LISTS entries)
    if(IS_SYMLINK "${entry}")
      file(REAL_PATH "${entry}" resolved_entry)
      oddytwo_path_within("${resolved_entry}" "${copied_real}" link_is_internal)
      if(NOT link_is_internal)
        oddytwo_fail("copied package contains a symlink escaping its prefix")
      endif()
    endif()
  endforeach()
endfunction()

function(oddytwo_configure_consumer build_dir prefix consumer_source)
  set(configure_args
    "${CMAKE_COMMAND}" -S "${consumer_source}" -B "${build_dir}"
    "-DCMAKE_C_COMPILER:FILEPATH=${_oddytwo_c_compiler}"
    -DCMAKE_BUILD_TYPE=Release
    -DBUILD_TESTING=ON
    -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
    "-DODDYTWO_INSTALL_PREFIX:PATH=${prefix}"
    "-DODDYTWO_STOCK_FIXTURE_DIR:PATH=${_oddytwo_fixture_dir}/stock"
    "-DODDYTWO_SHIM_PATH:FILEPATH=${_oddytwo_detached_shim}"
    "-DODDYTWO_CARTRIDGE_PATH:FILEPATH=${_oddytwo_detached_cartridge}"
    "-DODDYTWO_CHARACTER_CARTRIDGE_PATH:FILEPATH=${_oddytwo_detached_character_cartridge}"
    "-DODDYTWO_CHARACTER_TABLE_PATH:FILEPATH=${_oddytwo_detached_character_table}"
    "-DODDYTWO_CONSUMER_BENCHMARK:STRING=${_oddytwo_consumer_benchmark}"
    -DOddyTwo_DIR:PATH=
    -DOddyTwo_ROOT:PATH=
    -DODDYTWO_ROOT:PATH=
    -DCMAKE_PREFIX_PATH:PATH=
    -DCMAKE_FIND_ROOT_PATH:PATH=
    -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE:STRING=NEVER
    -DCMAKE_FIND_USE_PACKAGE_ROOT_PATH:BOOL=OFF
    -DCMAKE_FIND_USE_CMAKE_ENVIRONMENT_PATH:BOOL=OFF
    -DCMAKE_FIND_USE_CMAKE_SYSTEM_PATH:BOOL=OFF
    -DCMAKE_FIND_USE_PACKAGE_REGISTRY:BOOL=OFF
    -DCMAKE_FIND_PACKAGE_NO_PACKAGE_REGISTRY:BOOL=ON
  )
  if(ODDYTWO_HELLO_CARTRIDGE_PATH)
    list(APPEND configure_args
      "-DODDYTWO_HELLO_FIRMWARE_PATH:FILEPATH=${_oddytwo_detached_hello_firmware}"
      "-DODDYTWO_HELLO_CARTRIDGE_PATH:FILEPATH=${_oddytwo_detached_hello_cartridge}"
      "-DODDYTWO_HELLO_GLYPHS_PATH:FILEPATH=${_oddytwo_detached_hello_glyphs}")
  endif()
  if(ODDYTWO_JOYSTICK_CARTRIDGE_PATH)
    list(APPEND configure_args
      "-DODDYTWO_JOYSTICK_FIRMWARE_PATH:FILEPATH=${_oddytwo_detached_joystick_firmware}"
      "-DODDYTWO_JOYSTICK_CARTRIDGE_PATH:FILEPATH=${_oddytwo_detached_joystick_cartridge}")
  endif()
  if(DEFINED ODDYTWO_COLLISION_FIXTURE_DIR)
    list(APPEND configure_args
      "-DODDYTWO_COLLISION_FIXTURE_DIR:PATH=${_oddytwo_detached_collision_fixture_dir}")
  endif()
  if(_oddytwo_sanitizers_supported)
    list(APPEND configure_args
      "-DCMAKE_C_FLAGS:STRING=-fsanitize=address,undefined -fno-omit-frame-pointer"
      "-DCMAKE_EXE_LINKER_FLAGS:STRING=-fsanitize=address,undefined")
  endif()
  oddytwo_run_sandbox("${_oddytwo_policy}" "configure_${build_dir}" output error result
    "${CMAKE_COMMAND}" -E env
      --unset=CMAKE_PREFIX_PATH
      --unset=CMAKE_MODULE_PATH
      --unset=OddyTwo_DIR
      --unset=ODDYTWO_DIR
      --unset=OddyTwo_ROOT
      --unset=ODDYTWO_ROOT
      ${configure_args})
  oddytwo_require_child_success("configure ${build_dir}" "${result}" "${output}" "${error}")
endfunction()

function(oddytwo_extract_benchmark_json output json_variable count_variable)
  string(REPLACE "\r\n" "\n" lines "${output}")
  string(REPLACE ";" "\\;" lines "${lines}")
  string(REPLACE "\n" ";" lines "${lines}")
  set(count 0)
  set(json "")
  foreach(line IN LISTS lines)
    if(line MATCHES "^[0-9]+: ")
      string(LENGTH "${CMAKE_MATCH_0}" prefix_length)
      string(SUBSTRING "${line}" ${prefix_length} -1 line)
    endif()
    if(line MATCHES "^consumer_benchmark_json: (\\{.*\\})$")
      math(EXPR count "${count} + 1")
      set(json "${CMAKE_MATCH_1}")
    endif()
  endforeach()
  set(${json_variable} "${json}" PARENT_SCOPE)
  set(${count_variable} "${count}" PARENT_SCOPE)
endfunction()

function(oddytwo_extract_collision_fire_record output
    first_sequence_variable first_tick_variable first_value_variable
    last_sequence_variable last_tick_variable last_value_variable
    nonzero_variable sample_count_variable count_variable)
  string(REPLACE "\r\n" "\n" lines "${output}")
  string(REPLACE ";" "\\;" lines "${lines}")
  string(REPLACE "\n" ";" lines "${lines}")
  set(count 0)
  set(first_sequence "")
  set(first_tick "")
  set(first_value "")
  set(last_sequence "")
  set(last_tick "")
  set(last_value "")
  set(nonzero "")
  set(sample_count "")
  foreach(line IN LISTS lines)
    if(line MATCHES "^[0-9]+: ")
      string(LENGTH "${CMAKE_MATCH_0}" prefix_length)
      string(SUBSTRING "${line}" ${prefix_length} -1 line)
    endif()
    if(line MATCHES "^consumer_collision_fire: PASS first_audible=([0-9]+)/([0-9]+)/(-?[0-9]+) last_audible=([0-9]+)/([0-9]+)/(-?[0-9]+) nonzero=([0-9]+) samples=([0-9]+)$")
      math(EXPR count "${count} + 1")
      set(first_sequence "${CMAKE_MATCH_1}")
      set(first_tick "${CMAKE_MATCH_2}")
      set(first_value "${CMAKE_MATCH_3}")
      set(last_sequence "${CMAKE_MATCH_4}")
      set(last_tick "${CMAKE_MATCH_5}")
      set(last_value "${CMAKE_MATCH_6}")
      set(nonzero "${CMAKE_MATCH_7}")
      set(sample_count "${CMAKE_MATCH_8}")
    endif()
  endforeach()
  set(${first_sequence_variable} "${first_sequence}" PARENT_SCOPE)
  set(${first_tick_variable} "${first_tick}" PARENT_SCOPE)
  set(${first_value_variable} "${first_value}" PARENT_SCOPE)
  set(${last_sequence_variable} "${last_sequence}" PARENT_SCOPE)
  set(${last_tick_variable} "${last_tick}" PARENT_SCOPE)
  set(${last_value_variable} "${last_value}" PARENT_SCOPE)
  set(${nonzero_variable} "${nonzero}" PARENT_SCOPE)
  set(${sample_count_variable} "${sample_count}" PARENT_SCOPE)
  set(${count_variable} "${count}" PARENT_SCOPE)
endfunction()

function(oddytwo_extract_collision_control_record output control_name outcome_variable count_variable)
  string(REPLACE "\r\n" "\n" lines "${output}")
  string(REPLACE ";" "\\;" lines "${lines}")
  string(REPLACE "\n" ";" lines "${lines}")
  set(count 0)
  set(outcome "")
  foreach(line IN LISTS lines)
    if(line MATCHES "^[0-9]+: ")
      string(LENGTH "${CMAKE_MATCH_0}" prefix_length)
      string(SUBSTRING "${line}" ${prefix_length} -1 line)
    endif()
    if(line MATCHES "^consumer_collision_control: ${control_name} outcome=([A-Za-z0-9-]+)$")
      math(EXPR count "${count} + 1")
      set(outcome "${CMAKE_MATCH_1}")
    endif()
  endforeach()
  set(${outcome_variable} "${outcome}" PARENT_SCOPE)
  set(${count_variable} "${count}" PARENT_SCOPE)
endfunction()

function(oddytwo_classify_control result output error expected_record accepted_variable reason_variable)
  set(accepted FALSE)
  set(reason "child exit was not exactly 1")
  if("${result}" STREQUAL "1")
    string(REPLACE "\r\n" "\n" lines "${output}${error}")
    string(REPLACE ";" "\\;" lines "${lines}")
    string(REPLACE "\n" ";" lines "${lines}")
    set(record_count 0)
    set(unexpected_line FALSE)
    foreach(line IN LISTS lines)
      if(line STREQUAL "" OR line MATCHES "^Elapsed time \\(seconds\\): [0-9]+(\\.[0-9]+)?$")
        continue()
      endif()
      if(line STREQUAL expected_record)
        math(EXPR record_count "${record_count} + 1")
      else()
        set(unexpected_line TRUE)
      endif()
    endforeach()
    if(record_count EQUAL 1 AND NOT unexpected_line)
      set(accepted TRUE)
      set(reason "exact cause record observed")
    elseif(record_count GREATER 1)
      set(reason "duplicate cause records")
    elseif(unexpected_line)
      set(reason "unrelated child output or error")
    else()
      set(reason "exact cause record missing")
    endif()
  endif()
  set(${accepted_variable} "${accepted}" PARENT_SCOPE)
  set(${reason_variable} "${reason}" PARENT_SCOPE)
endfunction()

function(oddytwo_build_consumer build_dir output_variable error_variable)
  oddytwo_run_sandbox("${_oddytwo_policy}" "build_${build_dir}" output error result
    "${CMAKE_COMMAND}" --build "${build_dir}" --config Release --verbose)
  oddytwo_require_child_success("build ${build_dir}" "${result}" "${output}" "${error}")
  set(${output_variable} "${output}" PARENT_SCOPE)
  set(${error_variable} "${error}" PARENT_SCOPE)
endfunction()

function(oddytwo_test_consumer build_dir output_variable error_variable)
  oddytwo_run_sandbox("${_oddytwo_policy}" "test_${build_dir}" output error result
    "${_oddytwo_ctest_command}" --test-dir "${build_dir}"
      --output-on-failure --verbose --output-junit "${build_dir}/ctest-results.xml")
  oddytwo_require_child_success("test ${build_dir}" "${result}" "${output}" "${error}")
  set(${output_variable} "${output}" PARENT_SCOPE)
  set(${error_variable} "${error}" PARENT_SCOPE)
endfunction()

function(oddytwo_assert_installed_test junit_path test_name marker)
  if(NOT EXISTS "${junit_path}")
    oddytwo_fail("the installed consumer JUnit record is missing")
  endif()
  file(READ "${junit_path}" junit)
  string(REGEX MATCHALL "<testcase[^>]*[ \t\r\n]name=\"${test_name}\"[^>]*>"
    test_records "${junit}")
  list(LENGTH test_records record_count)
  if(NOT record_count EQUAL 1 OR NOT test_records MATCHES "[ \t\r\n]status=\"run\"")
    oddytwo_fail("expected exactly one executed ${test_name} test")
  endif()
  string(FIND "${junit}" "${test_records}" record_start)
  string(SUBSTRING "${junit}" ${record_start} -1 remaining)
  string(FIND "${remaining}" "</testcase>" record_length)
  if(record_length LESS 0)
    oddytwo_fail("the ${test_name} record is incomplete")
  endif()
  string(SUBSTRING "${remaining}" 0 ${record_length} record)
  string(REGEX MATCHALL "<testcase([ \t\r\n]|>)" openings "${record}")
  list(LENGTH openings opening_count)
  if(NOT opening_count EQUAL 1 OR record MATCHES "<(skipped|failure|error)([ />])")
    oddytwo_fail("the ${test_name} record is malformed or did not pass")
  endif()
  string(REGEX MATCH "<system-out>([^<]*)</system-out>" output_record "${record}")
  if(NOT output_record)
    oddytwo_fail("the ${test_name} testcase produced no output record")
  endif()
  oddytwo_count_proof_marker("${CMAKE_MATCH_1}" "${marker}" "ctest" marker_count)
  if(NOT marker_count EQUAL 1)
    oddytwo_fail("the ${test_name} testcase did not emit exactly one proof record")
  endif()
endfunction()

function(oddytwo_require_missing_reason label result output error required_name required_phrase)
  oddytwo_require_expected_failure("${label}" "${result}" "${output}" "${error}")
  set(combined "${output}${error}")
  string(TOLOWER "${combined}" lower)
  string(TOLOWER "${required_name}" lower_name)
  string(TOLOWER "${required_phrase}" lower_phrase)
  string(FIND "${lower}" "${lower_name}" name_index)
  string(FIND "${lower}" "${lower_phrase}" phrase_index)
  if(name_index EQUAL -1 OR phrase_index EQUAL -1)
    oddytwo_fail("${label} failed for an unrelated reason; expected '${required_name}' and '${required_phrase}': ${combined}")
  endif()
endfunction()

function(oddytwo_run_installed_consumer)
  foreach(required IN ITEMS SOURCE_DIR BUILD_DIR ODDYTWO_STAGE_DIR ODDYTWO_CTEST_COMMAND)
    if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
      oddytwo_fail("required input ${required} is missing")
    endif()
  endforeach()
  if(DEFINED ODDYTWO_COLLISION_FIXTURE_DIR AND ODDYTWO_COLLISION_FIXTURE_DIR STREQUAL "")
    oddytwo_fail("Collision fixture directory was configured but is empty")
  endif()
  if(DEFINED BUILD_DIR AND NOT BUILD_DIR STREQUAL "")
    set(collision_report "${BUILD_DIR}/collision-route-report.json")
    file(REMOVE "${collision_report}")
  endif()
  if(NOT CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
    oddytwo_fail("source-read denial backend is unsupported on ${CMAKE_HOST_SYSTEM_NAME}")
  endif()
  find_program(_oddytwo_sandbox_exec NAMES sandbox-exec)
  if(NOT _oddytwo_sandbox_exec)
    oddytwo_fail("sandbox-exec is unavailable; source-read denial was not qualified")
  endif()

  file(REAL_PATH "${SOURCE_DIR}" _oddytwo_source_real)
  file(REAL_PATH "${BUILD_DIR}" _oddytwo_build_real)
  file(REAL_PATH "${ODDYTWO_STAGE_DIR}" _oddytwo_stage_real)
  if(NOT IS_DIRECTORY "${_oddytwo_source_real}" OR NOT IS_DIRECTORY "${_oddytwo_build_real}" OR
     NOT IS_DIRECTORY "${_oddytwo_stage_real}")
    oddytwo_fail("source, provider build, and staged package roots must already exist")
  endif()
  oddytwo_path_within("${_oddytwo_stage_real}" "${_oddytwo_build_real}" stage_in_build)
  if(NOT stage_in_build)
    oddytwo_fail("canonical staged package is outside the provider build root")
  endif()

  if(DEFINED ODDYTWO_TMP_ROOT AND NOT ODDYTWO_TMP_ROOT STREQUAL "")
    set(_oddytwo_temp_candidate "${ODDYTWO_TMP_ROOT}")
  elseif(DEFINED ENV{TMPDIR} AND NOT "$ENV{TMPDIR}" STREQUAL "")
    set(_oddytwo_temp_candidate "$ENV{TMPDIR}")
  else()
    set(_oddytwo_temp_candidate "/tmp")
  endif()
  if(NOT IS_DIRECTORY "${_oddytwo_temp_candidate}")
    oddytwo_fail("system temporary directory is not an existing directory")
  endif()
  file(REAL_PATH "${_oddytwo_temp_candidate}" _oddytwo_temp_root)
  oddytwo_paths_overlap("${_oddytwo_temp_root}" "${_oddytwo_source_real}" temp_source_overlap)
  oddytwo_paths_overlap("${_oddytwo_temp_root}" "${_oddytwo_build_real}" temp_build_overlap)
  if(temp_source_overlap OR temp_build_overlap)
    oddytwo_fail("system temporary root overlaps a protected provider root")
  endif()

  set(_oddytwo_local_report "${BUILD_DIR}/installed-consumer-report.txt")
  set(character_report "${BUILD_DIR}/character-route-report.json")
  set(hello_report "${BUILD_DIR}/hello-route-report.json")
  set(joystick_report "${BUILD_DIR}/joystick-route-report.json")
  file(REMOVE "${character_report}" "${hello_report}" "${joystick_report}")
  if((ODDYTWO_JOYSTICK_CARTRIDGE_PATH AND NOT ODDYTWO_JOYSTICK_FIRMWARE_PATH) OR
     (ODDYTWO_JOYSTICK_FIRMWARE_PATH AND NOT ODDYTWO_JOYSTICK_CARTRIDGE_PATH))
    oddytwo_fail("joystick consumer needs both cartridge and firmware")
  endif()
  if(DEFINED ODDYTWO_COLLISION_FIXTURE_DIR)
    foreach(asset IN ITEMS collision-firmware.bin collision.rom collision-glyphs.bin)
      set(asset_path "${ODDYTWO_COLLISION_FIXTURE_DIR}/${asset}")
      if(NOT EXISTS "${asset_path}" OR IS_DIRECTORY "${asset_path}")
        oddytwo_fail("Collision fixture input is missing: ${asset}")
      endif()
    endforeach()
  endif()
  file(WRITE "${_oddytwo_local_report}"
    "schema=oddytwo-installed-consumer-v1\nbackend=Darwin sandbox-exec\nresult=running\n")
  set(_oddytwo_workspace "")
  foreach(attempt RANGE 1 10)
    string(RANDOM LENGTH 16 ALPHABET 0123456789abcdef nonce)
    set(candidate "${_oddytwo_temp_root}/oddytwo-installed-consumer-${nonce}")
    if(NOT EXISTS "${candidate}")
      file(MAKE_DIRECTORY "${candidate}")
      if(IS_DIRECTORY "${candidate}")
        file(REAL_PATH "${candidate}" candidate_real)
        oddytwo_path_within("${candidate_real}" "${_oddytwo_temp_root}" candidate_in_temp)
        oddytwo_paths_overlap("${candidate_real}" "${_oddytwo_source_real}" candidate_source_overlap)
        oddytwo_paths_overlap("${candidate_real}" "${_oddytwo_build_real}" candidate_build_overlap)
        if(candidate_in_temp AND NOT candidate_source_overlap AND NOT candidate_build_overlap)
          set(_oddytwo_workspace "${candidate}")
          set(_oddytwo_workspace_real "${candidate_real}")
          break()
        endif()
      endif()
    endif()
  endforeach()
  if(_oddytwo_workspace STREQUAL "")
    oddytwo_fail("could not create a unique temporary workspace outside protected roots")
  endif()
  file(WRITE "${_oddytwo_workspace}/.oddytwo-owned-workspace" "oddytwo-installed-consumer-v1\n")

  set(_oddytwo_policy "${_oddytwo_workspace}/deny-provider-read.sb")
  oddytwo_sandbox_quote("${_oddytwo_source_real}" source_policy_path)
  set(policy_text "(version 1)\n(allow default)\n(deny file-read* (subpath ${source_policy_path}))\n")
  if(NOT _oddytwo_build_real STREQUAL _oddytwo_source_real)
    oddytwo_sandbox_quote("${_oddytwo_build_real}" build_policy_path)
    string(APPEND policy_text "(deny file-read* (subpath ${build_policy_path}))\n")
  endif()
  file(WRITE "${_oddytwo_policy}" "${policy_text}")

  set(_oddytwo_unenforced_policy "${_oddytwo_workspace}/allow-all.sb")
  file(WRITE "${_oddytwo_unenforced_policy}" "(version 1)\n(allow default)\n")
  set(_oddytwo_canary_source "${_oddytwo_source_real}/include/oddytwo/machine.h")
  if(NOT EXISTS "${_oddytwo_canary_source}")
    oddytwo_fail("known source-read canary file is missing")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" -E cat "${_oddytwo_canary_source}"
    TIMEOUT 5
    RESULT_VARIABLE canary_baseline_result
    OUTPUT_VARIABLE canary_baseline_output
    ERROR_VARIABLE canary_baseline_error
  )
  if(NOT canary_baseline_result EQUAL 0 OR NOT canary_baseline_output MATCHES "ODDYTWO_")
    oddytwo_fail("source canary was not proven readable before sandboxing: ${canary_baseline_error}")
  endif()

  oddytwo_run_sandbox("${_oddytwo_policy}" launch output error result
    "${CMAKE_COMMAND}" -E echo ODDYTWO_SANDBOX_LAUNCH_OK)
  oddytwo_require_child_success("sandbox launch probe" "${result}" "${output}" "${error}")
  if(NOT output MATCHES "ODDYTWO_SANDBOX_LAUNCH_OK")
    oddytwo_fail("sandbox launch probe returned no launch marker")
  endif()

  oddytwo_run_sandbox("${_oddytwo_policy}" source_canary output error result
    "${CMAKE_COMMAND}" -E cat "${_oddytwo_canary_source}")
  oddytwo_classify_denied_read("${result}" "${output}" "${error}"
    "${_oddytwo_canary_source}" source_denied)
  if(NOT source_denied)
    oddytwo_fail("source canary was not classified as a permission-denied read (result=${result}): ${output}${error}")
  endif()
  file(APPEND "${_oddytwo_local_report}" "source_read_baseline=readable\nsource_read_canary=permission-denied\n")

  set(build_canary "${_oddytwo_build_real}/CMakeCache.txt")
  execute_process(COMMAND "${CMAKE_COMMAND}" -E cat "${build_canary}"
    TIMEOUT 5 RESULT_VARIABLE build_baseline_result
    OUTPUT_VARIABLE build_baseline_output ERROR_VARIABLE build_baseline_error)
  if(NOT build_baseline_result EQUAL 0 OR NOT build_baseline_output MATCHES "CMAKE_")
    oddytwo_fail("provider-build canary was not proven readable before sandboxing")
  endif()
  oddytwo_run_sandbox("${_oddytwo_policy}" build_canary output error result
    "${CMAKE_COMMAND}" -E cat "${build_canary}")
  oddytwo_classify_denied_read("${result}" "${output}" "${error}"
    "${build_canary}" build_denied)
  if(NOT build_denied)
    oddytwo_fail("provider-build canary was not a file-specific denied read: ${output}${error}")
  endif()
  file(APPEND "${_oddytwo_local_report}" "build_read_baseline=readable\nbuild_read_canary=permission-denied\n")

  oddytwo_classify_denied_read(71 ""
    "sandbox-exec: sandbox_apply: Operation not permitted" "${_oddytwo_canary_source}" launch_misclassified)
  oddytwo_classify_denied_read(1 "" "unrelated file: permission denied"
    "${_oddytwo_canary_source}" unrelated_misclassified)
  if(launch_misclassified OR unrelated_misclassified)
    oddytwo_fail("denied-read classifier accepted a launch or unrelated-file failure")
  endif()
  file(APPEND "${_oddytwo_local_report}" "denial_classifier_launch_and_unrelated_errors=rejected\n")

  oddytwo_run_sandbox("${_oddytwo_unenforced_policy}" unenforced_canary output error result
    "${CMAKE_COMMAND}" -E cat "${_oddytwo_canary_source}")
  if(NOT result EQUAL 0 OR NOT output MATCHES "ODDYTWO_")
    oddytwo_fail("unenforced-policy canary did not demonstrate a successful source read")
  endif()
  oddytwo_classify_denied_read("${result}" "${output}" "${error}"
    "${_oddytwo_canary_source}" incorrectly_classified_denied)
  if(incorrectly_classified_denied)
    oddytwo_fail("successful source read was incorrectly classified as denied")
  endif()
  file(APPEND "${_oddytwo_local_report}" "unenforced_policy_canary=successful-read-rejected-as-denial\n")

  set(_oddytwo_copied_prefix "${_oddytwo_workspace}/copied-prefix")
  set(_oddytwo_relocated_prefix "${_oddytwo_workspace}/relocated-prefix")
  oddytwo_copy_prefix("${_oddytwo_stage_real}" "${_oddytwo_copied_prefix}")
  file(GLOB _oddytwo_original_libraries LIST_DIRECTORIES FALSE
    "${_oddytwo_stage_real}/lib/liboddytwo.*" "${_oddytwo_stage_real}/lib/oddytwo.*")
  if(NOT _oddytwo_original_libraries)
    oddytwo_fail("canonical installed package contains no library artifact")
  endif()
  set(_oddytwo_library_manifest "")
  foreach(original_library IN LISTS _oddytwo_original_libraries)
    get_filename_component(library_name "${original_library}" NAME)
    file(SHA256 "${original_library}" original_digest)
    file(SHA256 "${_oddytwo_copied_prefix}/lib/${library_name}" copied_digest)
    if(NOT original_digest STREQUAL copied_digest)
      oddytwo_fail("copied library bytes changed before relocation")
    endif()
    string(APPEND _oddytwo_library_manifest "${library_name}=${original_digest};")
  endforeach()
  if(EXISTS "${_oddytwo_relocated_prefix}")
    oddytwo_fail("unique relocated package path already exists")
  endif()
  file(RENAME "${_oddytwo_copied_prefix}" "${_oddytwo_relocated_prefix}")
  if(EXISTS "${_oddytwo_copied_prefix}" OR NOT IS_DIRECTORY "${_oddytwo_relocated_prefix}")
    oddytwo_fail("copied package prefix did not relocate cleanly")
  endif()
  file(REAL_PATH "${_oddytwo_relocated_prefix}" _oddytwo_relocated_real)
  oddytwo_path_within("${_oddytwo_relocated_real}" "${_oddytwo_workspace_real}" relocated_in_workspace)
  if(NOT relocated_in_workspace)
    oddytwo_fail("relocated package escaped its disposable workspace")
  endif()
  foreach(original_library IN LISTS _oddytwo_original_libraries)
    get_filename_component(library_name "${original_library}" NAME)
    file(SHA256 "${_oddytwo_relocated_real}/lib/${library_name}" relocated_digest)
    file(SHA256 "${original_library}" original_digest)
    if(NOT relocated_digest STREQUAL original_digest)
      oddytwo_fail("library digest changed during prefix relocation")
    endif()
  endforeach()
  file(APPEND "${_oddytwo_local_report}"
    "relocation=renamed-copied-prefix\nold_copied_prefix=absent\nlibrary_sha256=${_oddytwo_library_manifest}\n")

  set(_oddytwo_consumer_source "${_oddytwo_workspace}/consumer")
  set(_oddytwo_fixture_dir "${_oddytwo_workspace}/fixtures")
  file(MAKE_DIRECTORY "${_oddytwo_consumer_source}" "${_oddytwo_fixture_dir}")
  file(COPY_FILE "${SOURCE_DIR}/tests/consumer/CMakeLists.txt"
    "${_oddytwo_consumer_source}/CMakeLists.txt")
  file(COPY_FILE "${SOURCE_DIR}/tests/consumer/main.c"
    "${_oddytwo_consumer_source}/main.c")
  file(COPY_FILE "${BUILD_DIR}/fixture/shim.bin" "${_oddytwo_fixture_dir}/shim.bin")
  file(COPY_FILE "${BUILD_DIR}/fixture/cartridge.bin" "${_oddytwo_fixture_dir}/cartridge.bin")
  file(COPY_FILE "${CMAKE_CURRENT_LIST_FILE}" "${_oddytwo_workspace}/check-installed-consumer.cmake")
  file(MAKE_DIRECTORY "${_oddytwo_fixture_dir}/stock")
  foreach(asset IN ITEMS o2rom.bin charset_i8244.bin stock-cartridge.bin trap-cartridge.bin)
    file(COPY_FILE "${BUILD_DIR}/stock-fixture/${asset}" "${_oddytwo_fixture_dir}/stock/${asset}")
  endforeach()
  set(_oddytwo_detached_shim "${_oddytwo_fixture_dir}/shim.bin")
  set(_oddytwo_detached_cartridge "${_oddytwo_fixture_dir}/cartridge.bin")
  set(character_assets "{}")
  foreach(asset IN ITEMS cartridge table)
    set(asset_name "character-${asset}.bin")
    set(provider_asset "${BUILD_DIR}/character-fixture/${asset_name}")
    set(detached_asset "${_oddytwo_fixture_dir}/${asset_name}")
    if(NOT EXISTS "${provider_asset}")
      oddytwo_fail("character fixture input is missing: ${asset_name}")
    endif()
    file(COPY_FILE "${provider_asset}" "${detached_asset}")
    file(SIZE "${detached_asset}" extent)
    file(SHA256 "${provider_asset}" provider_digest)
    file(SHA256 "${detached_asset}" detached_digest)
    if((asset STREQUAL "cartridge" AND NOT extent EQUAL 2048) OR
       (asset STREQUAL "table" AND NOT extent EQUAL 512) OR
       NOT detached_digest STREQUAL provider_digest)
      oddytwo_fail("detached character fixture input differs from provider: ${asset_name}")
    endif()
    set(_oddytwo_detached_character_${asset} "${detached_asset}")
    string(JSON character_assets SET "${character_assets}" "${asset}"
      "{\"extent_bytes\":${extent},\"sha256\":\"${detached_digest}\"}")
  endforeach()
  if(ODDYTWO_HELLO_CARTRIDGE_PATH)
    set(hello_assets "{}")
    foreach(asset IN ITEMS firmware cartridge glyphs)
      set(asset_name "hello-${asset}.bin")
      if(asset STREQUAL "cartridge")
        set(provider_asset "${ODDYTWO_HELLO_CARTRIDGE_PATH}")
        set(expected_extent 2048)
      else()
        set(provider_asset "${BUILD_DIR}/hello-fixture/${asset_name}")
        if(asset STREQUAL "firmware")
          set(expected_extent 1024)
        else()
          set(expected_extent 512)
        endif()
      endif()
      if(NOT EXISTS "${provider_asset}" OR IS_DIRECTORY "${provider_asset}")
        oddytwo_fail("Hello fixture input is missing: ${asset}")
      endif()
      file(SIZE "${provider_asset}" extent)
      if(NOT extent EQUAL expected_extent)
        oddytwo_fail("Hello fixture input has the wrong extent: ${asset}")
      endif()
      file(SHA256 "${provider_asset}" provider_digest)
      if(asset STREQUAL "cartridge")
        if(NOT provider_digest STREQUAL "64e20d93495c76545f841547a6d6daba1bc584d0c53f114a0897469448b60975")
          oddytwo_fail("Hello cartridge digest differs from the pinned image")
        endif()
      else()
        set(rebuilt_asset "${BUILD_DIR}/hello-fixture-rebuilt/${asset_name}")
        if(NOT EXISTS "${rebuilt_asset}" OR IS_DIRECTORY "${rebuilt_asset}")
          oddytwo_fail("Hello fixture rebuild is missing: ${asset}")
        endif()
        file(SIZE "${rebuilt_asset}" rebuilt_extent)
        if(NOT rebuilt_extent EQUAL expected_extent)
          oddytwo_fail("Hello fixture rebuild has the wrong extent: ${asset}")
        endif()
        file(SHA256 "${rebuilt_asset}" rebuilt_digest)
        if(NOT rebuilt_digest STREQUAL provider_digest)
          oddytwo_fail("Hello fixture rebuild differs: ${asset}")
        endif()
      endif()
      set(detached_asset "${_oddytwo_fixture_dir}/${asset_name}")
      file(COPY_FILE "${provider_asset}" "${detached_asset}")
      file(SHA256 "${detached_asset}" detached_digest)
      if(NOT detached_digest STREQUAL provider_digest)
        oddytwo_fail("detached Hello fixture differs from provider: ${asset}")
      endif()
      set(_oddytwo_detached_hello_${asset} "${detached_asset}")
      string(JSON hello_assets SET "${hello_assets}" "${asset}"
        "{\"extent_bytes\":${extent},\"sha256\":\"${detached_digest}\"}")
    endforeach()
  endif()
  if(ODDYTWO_JOYSTICK_CARTRIDGE_PATH)
    set(joystick_assets "{}")
    foreach(asset IN ITEMS cartridge firmware)
      if(asset STREQUAL "cartridge")
        set(provider_asset "${ODDYTWO_JOYSTICK_CARTRIDGE_PATH}")
        set(detached_asset "${_oddytwo_fixture_dir}/joystick.rom")
        set(expected_extent 2048)
      else()
        set(provider_asset "${ODDYTWO_JOYSTICK_FIRMWARE_PATH}")
        set(detached_asset "${_oddytwo_fixture_dir}/joystick-firmware.bin")
        set(expected_extent 1024)
      endif()
      if(NOT EXISTS "${provider_asset}" OR IS_DIRECTORY "${provider_asset}")
        oddytwo_fail("joystick fixture input is missing: ${asset}")
      endif()
      file(SIZE "${provider_asset}" extent)
      file(SHA256 "${provider_asset}" provider_digest)
      if(NOT extent EQUAL expected_extent)
        oddytwo_fail("joystick fixture has the wrong extent: ${asset}")
      endif()
      if(asset STREQUAL "cartridge" AND
         NOT provider_digest STREQUAL "9d49fa35b9caedc89c875e975351a88333b82b940f4fc8cd0d2f28237037c044")
        oddytwo_fail("joystick cartridge digest differs from the pinned image")
      endif()
      file(COPY_FILE "${provider_asset}" "${detached_asset}")
      file(SHA256 "${detached_asset}" detached_digest)
      if(NOT detached_digest STREQUAL provider_digest)
        oddytwo_fail("detached joystick fixture differs from provider: ${asset}")
      endif()
      set(_oddytwo_detached_joystick_${asset} "${detached_asset}")
      string(JSON joystick_assets SET "${joystick_assets}" "${asset}"
        "{\"extent_bytes\":${extent},\"sha256\":\"${detached_digest}\"}")
    endforeach()
  endif()
  if(DEFINED ODDYTWO_COLLISION_FIXTURE_DIR)
    set(_oddytwo_detached_collision_fixture_dir "${_oddytwo_fixture_dir}/collision")
    file(MAKE_DIRECTORY "${_oddytwo_detached_collision_fixture_dir}")
    set(collision_assets "{}")
    foreach(asset IN ITEMS firmware cartridge glyphs)
      if(asset STREQUAL "firmware")
        set(asset_name collision-firmware.bin)
        set(expected_extent 1024)
        set(expected_digest "3b3caf70b3d06543a79b7d44dc59d1333912a5135b6ec5c2f4aec07e4cf50296")
      elseif(asset STREQUAL "cartridge")
        set(asset_name collision.rom)
        set(expected_extent 2048)
        set(expected_digest "dda8e9be736b86d446f5ecd53b7972b50b05395d7a696392eb95186d3e9d21af")
      else()
        set(asset_name collision-glyphs.bin)
        set(expected_extent 512)
        set(expected_digest "ab8e9da70ab7401565c948ed2a65ca37ad5800598d76e08e0813bcafdfe113f6")
      endif()
      set(provider_asset "${ODDYTWO_COLLISION_FIXTURE_DIR}/${asset_name}")
      set(detached_asset "${_oddytwo_detached_collision_fixture_dir}/${asset_name}")
      file(SIZE "${provider_asset}" extent)
      file(SHA256 "${provider_asset}" provider_digest)
      if(NOT extent EQUAL expected_extent OR NOT provider_digest STREQUAL expected_digest)
        oddytwo_fail("Collision ${asset} extent or pinned digest differs from the qualified image")
      endif()
      file(COPY_FILE "${provider_asset}" "${detached_asset}")
      file(SIZE "${detached_asset}" detached_extent)
      file(SHA256 "${detached_asset}" detached_digest)
      if(NOT detached_extent EQUAL expected_extent OR NOT detached_digest STREQUAL provider_digest)
        oddytwo_fail("detached Collision fixture differs from provider: ${asset}")
      endif()
      set(_oddytwo_detached_collision_${asset} "${detached_asset}")
      string(JSON collision_assets SET "${collision_assets}" "${asset}"
        "{\"extent_bytes\":${detached_extent},\"sha256\":\"${detached_digest}\"}")
    endforeach()
  endif()
  file(STRINGS "${BUILD_DIR}/CMakeCache.txt" compiler_lines REGEX "^CMAKE_C_COMPILER:[^=]+=.+$")
  if(NOT compiler_lines)
    oddytwo_fail("canonical build cache does not identify its C compiler")
  endif()
  list(GET compiler_lines 0 compiler_line)
  string(REGEX REPLACE "^[^=]+=" "" _oddytwo_c_compiler "${compiler_line}")
  if(NOT IS_ABSOLUTE "${_oddytwo_c_compiler}" OR NOT EXISTS "${_oddytwo_c_compiler}")
    oddytwo_fail("canonical C compiler path is invalid")
  endif()
  set(_oddytwo_ctest_command "${ODDYTWO_CTEST_COMMAND}")
  if(NOT EXISTS "${_oddytwo_ctest_command}")
    find_program(_oddytwo_ctest_command NAMES ctest REQUIRED)
  endif()
  set(_oddytwo_sanitizers_supported FALSE)
  if(DEFINED ODDYTWO_SANITIZER_STATUS AND ODDYTWO_SANITIZER_STATUS STREQUAL "supported")
    set(_oddytwo_sanitizers_supported TRUE)
  endif()
  if(_oddytwo_sanitizers_supported)
    set(_oddytwo_consumer_benchmark semantic)
  else()
    set(_oddytwo_consumer_benchmark timed)
  endif()
  set(_oddytwo_benchmark_control_probe "consumer_benchmark_control_rejected: noop; cause=no-progress")
  oddytwo_classify_control(0 "100% tests passed" "" "${_oddytwo_benchmark_control_probe}"
    bogus_control_accepted bogus_control_reason)
  if(bogus_control_accepted)
    oddytwo_fail("benchmark control classifier accepted an always-successful no-op child")
  endif()
  oddytwo_classify_control(1 "unrelated child error" "" "${_oddytwo_benchmark_control_probe}"
    unrelated_control_accepted unrelated_control_reason)
  if(unrelated_control_accepted)
    oddytwo_fail("benchmark control classifier accepted an unrelated child error")
  endif()
  oddytwo_classify_control(1 "${_oddytwo_benchmark_control_probe}\n${_oddytwo_benchmark_control_probe}" ""
    "${_oddytwo_benchmark_control_probe}" duplicate_control_accepted duplicate_control_reason)
  if(duplicate_control_accepted)
    oddytwo_fail("benchmark control classifier accepted duplicate cause records")
  endif()
  oddytwo_classify_control(1 "${_oddytwo_benchmark_control_probe}\nconsumer_benchmark_measurement: PASS" ""
    "${_oddytwo_benchmark_control_probe}" numeric_control_accepted numeric_control_reason)
  if(numeric_control_accepted)
    oddytwo_fail("benchmark control classifier accepted numeric measurement success")
  endif()
  file(APPEND "${_oddytwo_local_report}"
    "benchmark_control_classifier=noop-unrelated-duplicate-numeric-counterexamples-rejected\n")
  set(_oddytwo_required_consumer_markers
    "consumer_save_replay: PASS"
    "consumer_positive_route: PASS"
    "consumer_refusal_input: PASS"
    "consumer_refusal_past_target: PASS"
    "consumer_refusal_video: PASS"
    "consumer_refusal_media: PASS"
    "consumer_refusal_profile: PASS"
    "consumer_refusal_continuation: PASS"
    "consumer_character_route: PASS")
  if(ODDYTWO_HELLO_CARTRIDGE_PATH)
    list(APPEND _oddytwo_required_consumer_markers "consumer_hello_route: PASS")
  endif()
  if(ODDYTWO_JOYSTICK_CARTRIDGE_PATH)
    list(APPEND _oddytwo_required_consumer_markers "consumer_joystick_route: PASS")
  endif()
  if(DEFINED ODDYTWO_COLLISION_FIXTURE_DIR)
    list(APPEND _oddytwo_required_consumer_markers "consumer_collision_route: PASS")
    list(APPEND _oddytwo_required_consumer_markers
      "consumer_collision_fire_partition: PASS samples=1315"
      "consumer_collision_invariants: PASS frames=3-20 keyframes=7"
      "consumer_collision_control: no-fire outcome=silent"
      "consumer_collision_control: sound-disabled outcome=silent"
      "consumer_collision_control: wrong-tune outcome=first-difference-340"
      "consumer_collision_control: held-fire outcome=repeat-1052")
  endif()
  if(_oddytwo_sanitizers_supported)
    file(APPEND "${_oddytwo_local_report}" "consumer_sanitizers=address,undefined\n")
  elseif(DEFINED SANITIZERS AND SANITIZERS AND
         DEFINED ODDYTWO_SANITIZER_STATUS AND ODDYTWO_SANITIZER_STATUS STREQUAL "unavailable")
    file(APPEND "${_oddytwo_local_report}" "consumer_sanitizers=unavailable\n")
  else()
    file(APPEND "${_oddytwo_local_report}" "consumer_sanitizers=not-requested\n")
  endif()

  set(marker_records "")
  foreach(marker IN LISTS _oddytwo_required_consumer_markers)
    string(APPEND marker_records "${marker}\n")
    oddytwo_count_proof_marker("${marker}_EXTRA\nNOT ${marker}\n" "${marker}" "ctest" bad_count)
    oddytwo_count_proof_marker("${marker}\n${marker}\n" "${marker}" "ctest" duplicate_count)
    oddytwo_count_proof_marker("1: ${marker}\r\n" "${marker}" "ctest" genuine_count)
    oddytwo_count_proof_marker("1: -- ${marker}\n-- ${marker}\n1: 1: ${marker}\n" "${marker}" "ctest" cross_prefix_count)
    if(NOT bad_count EQUAL 0 OR NOT duplicate_count EQUAL 2 OR NOT genuine_count EQUAL 1 OR NOT cross_prefix_count EQUAL 0)
      oddytwo_fail("exact proof-record classifier accepted decorated or lost duplicate records")
    endif()
  endforeach()
  file(APPEND "${_oddytwo_local_report}" "marker_record_controls=suffix-prefix-cross-transport-duplicate-rejected\n")

  set(_oddytwo_missing_config "${_oddytwo_workspace}/missing-config-prefix")
  oddytwo_copy_prefix("${_oddytwo_relocated_real}" "${_oddytwo_missing_config}")
  file(REMOVE "${_oddytwo_missing_config}/lib/cmake/OddyTwo/OddyTwoConfig.cmake")
  set(missing_config_build "${_oddytwo_workspace}/missing-config-build")
  oddytwo_run_sandbox("${_oddytwo_policy}" missing_config output error result
    "${CMAKE_COMMAND}" -E env --unset=CMAKE_PREFIX_PATH --unset=OddyTwo_DIR --unset=ODDYTWO_DIR
      "${CMAKE_COMMAND}" -S "${_oddytwo_consumer_source}" -B "${missing_config_build}"
      "-DCMAKE_C_COMPILER:FILEPATH=${_oddytwo_c_compiler}"
      -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
      "-DODDYTWO_INSTALL_PREFIX:PATH=${_oddytwo_missing_config}"
      "-DODDYTWO_STOCK_FIXTURE_DIR:PATH=${_oddytwo_fixture_dir}/stock"
    "-DODDYTWO_SHIM_PATH:FILEPATH=${_oddytwo_detached_shim}"
      "-DODDYTWO_CARTRIDGE_PATH:FILEPATH=${_oddytwo_detached_cartridge}"
      "-DODDYTWO_CONSUMER_BENCHMARK:STRING=${_oddytwo_consumer_benchmark}")
  oddytwo_require_missing_reason("missing-config control" "${result}" "${output}" "${error}"
    "OddyTwo" "Could not find a package configuration file")
  file(APPEND "${_oddytwo_local_report}" "control_missing_config=classified\n")

  set(_oddytwo_missing_header "${_oddytwo_workspace}/missing-header-prefix")
  oddytwo_copy_prefix("${_oddytwo_relocated_real}" "${_oddytwo_missing_header}")
  file(REMOVE "${_oddytwo_missing_header}/include/oddytwo/machine.h")
  if(NOT IS_DIRECTORY "${_oddytwo_missing_header}/include/oddytwo")
    oddytwo_fail("missing-header control did not preserve the installed include directory")
  endif()
  set(missing_header_build "${_oddytwo_workspace}/missing-header-build")
  oddytwo_configure_consumer("${missing_header_build}" "${_oddytwo_missing_header}" "${_oddytwo_consumer_source}")
  oddytwo_run_sandbox("${_oddytwo_policy}" missing_header_build output error result
    "${CMAKE_COMMAND}" --build "${missing_header_build}" --config Release --verbose)
  oddytwo_require_missing_reason("missing-header control" "${result}" "${output}" "${error}"
    "oddytwo/machine.h" "file not found")
  file(APPEND "${_oddytwo_local_report}" "control_missing_header=classified\n")

  set(_oddytwo_missing_library "${_oddytwo_workspace}/missing-library-prefix")
  oddytwo_copy_prefix("${_oddytwo_relocated_real}" "${_oddytwo_missing_library}")
  foreach(original_library IN LISTS _oddytwo_original_libraries)
    get_filename_component(library_name "${original_library}" NAME)
    file(REMOVE "${_oddytwo_missing_library}/lib/${library_name}")
  endforeach()
  set(missing_library_build "${_oddytwo_workspace}/missing-library-build")
  oddytwo_run_sandbox("${_oddytwo_policy}" missing_library_configure output error result
    "${CMAKE_COMMAND}" -E env --unset=CMAKE_PREFIX_PATH --unset=OddyTwo_DIR --unset=ODDYTWO_DIR
      "${CMAKE_COMMAND}" -S "${_oddytwo_consumer_source}" -B "${missing_library_build}"
      "-DCMAKE_C_COMPILER:FILEPATH=${_oddytwo_c_compiler}"
      -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
      "-DODDYTWO_INSTALL_PREFIX:PATH=${_oddytwo_missing_library}"
      "-DODDYTWO_STOCK_FIXTURE_DIR:PATH=${_oddytwo_fixture_dir}/stock"
    "-DODDYTWO_SHIM_PATH:FILEPATH=${_oddytwo_detached_shim}"
      "-DODDYTWO_CARTRIDGE_PATH:FILEPATH=${_oddytwo_detached_cartridge}"
      "-DODDYTWO_CONSUMER_BENCHMARK:STRING=${_oddytwo_consumer_benchmark}")
  string(TOLOWER "${output}${error}" missing_library_config_output)
  if(result EQUAL 0)
    oddytwo_run_sandbox("${_oddytwo_policy}" missing_library_build output error result
      "${CMAKE_COMMAND}" --build "${missing_library_build}" --config Release --verbose)
    set(missing_library_output "${output}${error}")
  else()
    set(missing_library_output "${output}${error}")
  endif()
  oddytwo_require_expected_failure("missing-library control" "${result}" "${missing_library_output}" "")
  string(TOLOWER "${missing_library_output}" missing_library_lower)
  if(NOT missing_library_lower MATCHES "liboddytwo" OR
     NOT (missing_library_lower MATCHES "no such file" OR missing_library_lower MATCHES "not found" OR
          missing_library_lower MATCHES "does not exist" OR missing_library_lower MATCHES "missing"))
    oddytwo_fail("missing-library control failed for an unrelated reason: ${missing_library_output}")
  endif()
  file(APPEND "${_oddytwo_local_report}" "control_missing_library=classified\n")

  set(noop_consumer_source "${_oddytwo_workspace}/noop-consumer")
  file(MAKE_DIRECTORY "${noop_consumer_source}")
  file(COPY_FILE "${_oddytwo_consumer_source}/CMakeLists.txt" "${noop_consumer_source}/CMakeLists.txt")
  file(WRITE "${noop_consumer_source}/main.c" "int main(void) { return 0; }\n")
  set(noop_build "${_oddytwo_workspace}/noop-build")
  oddytwo_configure_consumer("${noop_build}" "${_oddytwo_relocated_real}" "${noop_consumer_source}")
  oddytwo_build_consumer("${noop_build}" noop_build_output noop_build_error)
  oddytwo_test_consumer("${noop_build}" noop_test_output noop_test_error)
  if(NOT "${noop_test_output}${noop_test_error}" MATCHES "100% tests passed")
    oddytwo_fail("no-op classifier control did not first produce a generic successful CTest result")
  endif()
  oddytwo_marker_failure("${noop_test_output}${noop_test_error}" noop_marker_failure)
  if(noop_marker_failure STREQUAL "")
    oddytwo_fail("parent marker classifier accepted a no-op consumer")
  endif()
  file(APPEND "${_oddytwo_local_report}" "control_noop=successful-test-rejected-${noop_marker_failure}\n")

  set(wrong_consumer_source "${_oddytwo_workspace}/wrong-marker-consumer")
  file(MAKE_DIRECTORY "${wrong_consumer_source}")
  file(COPY_FILE "${_oddytwo_consumer_source}/CMakeLists.txt" "${wrong_consumer_source}/CMakeLists.txt")
  file(READ "${_oddytwo_consumer_source}/main.c" wrong_source)
  string(REPLACE "consumer_positive_route: PASS" "consumer_positive_route: PASS_EXTRA\\n-- consumer_positive_route: PASS" wrong_source "${wrong_source}")
  if(wrong_source STREQUAL "")
    oddytwo_fail("wrong-marker control source could not be read")
  endif()
  string(FIND "${wrong_source}" "consumer_positive_route: PASS_EXTRA" wrong_replacement_present)
  if(wrong_replacement_present EQUAL -1)
    oddytwo_fail("wrong-marker control did not alter the intended marker")
  endif()
  file(WRITE "${wrong_consumer_source}/main.c" "${wrong_source}")
  set(wrong_build "${_oddytwo_workspace}/wrong-marker-build")
  oddytwo_configure_consumer("${wrong_build}" "${_oddytwo_relocated_real}" "${wrong_consumer_source}")
  oddytwo_build_consumer("${wrong_build}" wrong_build_output wrong_build_error)
  oddytwo_test_consumer("${wrong_build}" wrong_test_output wrong_test_error)
  if(NOT "${wrong_test_output}${wrong_test_error}" MATCHES "100% tests passed" OR
     NOT "${wrong_test_output}${wrong_test_error}" MATCHES "consumer_positive_route: PASS_EXTRA" OR
     NOT "${wrong_test_output}${wrong_test_error}" MATCHES "[0-9]+: -- consumer_positive_route: PASS")
    oddytwo_fail("wrong-marker control did not complete with only its intended proof text changed")
  endif()
  oddytwo_marker_failure("${wrong_test_output}${wrong_test_error}" wrong_marker_failure)
  if(wrong_marker_failure STREQUAL "")
    oddytwo_fail("parent marker classifier accepted a wrong proof marker")
  endif()
  file(APPEND "${_oddytwo_local_report}" "control_wrong_marker=successful-test-rejected-${wrong_marker_failure}\n")

  set(_oddytwo_consumer_build "${_oddytwo_workspace}/consumer-build")
  oddytwo_configure_consumer("${_oddytwo_consumer_build}" "${_oddytwo_relocated_real}" "${_oddytwo_consumer_source}")
  oddytwo_build_consumer("${_oddytwo_consumer_build}" positive_build_output positive_build_error)
  set(positive_build_log "${positive_build_output}${positive_build_error}")
  set(_oddytwo_compile_commands "${_oddytwo_consumer_build}/compile_commands.json")
  if(NOT EXISTS "${_oddytwo_compile_commands}")
    oddytwo_fail("detached consumer did not generate compile_commands.json")
  endif()
  file(READ "${_oddytwo_compile_commands}" compile_commands)
  if(NOT compile_commands MATCHES "${_oddytwo_relocated_real}/include")
    oddytwo_fail("compile commands do not use the relocated installed include directory")
  endif()
  set(forbidden_paths "${_oddytwo_source_real}" "${_oddytwo_build_real}" "${_oddytwo_stage_real}" "${_oddytwo_copied_prefix}")
  foreach(forbidden IN LISTS forbidden_paths)
    string(FIND "${compile_commands}" "${forbidden}" compile_forbidden_index)
    string(FIND "${positive_build_log}" "${forbidden}" build_forbidden_index)
    if(NOT compile_forbidden_index EQUAL -1 OR NOT build_forbidden_index EQUAL -1)
      oddytwo_fail("generated compile or verbose link command referenced a provider/old-prefix path")
    endif()
  endforeach()
  if(NOT positive_build_log MATCHES "liboddytwo\\.[A-Za-z0-9]+")
    oddytwo_fail("verbose link command does not name the installed OddyTwo library")
  endif()
  string(FIND "${positive_build_log}" "${_oddytwo_relocated_real}/lib/" relocated_link_index)
  if(relocated_link_index EQUAL -1)
    oddytwo_fail("verbose link command did not link from the relocated installed prefix")
  endif()
  if(_oddytwo_sanitizers_supported)
    if(NOT compile_commands MATCHES "-fsanitize=address,undefined" OR
       NOT compile_commands MATCHES "-fno-omit-frame-pointer" OR
       NOT positive_build_log MATCHES "-fsanitize=address,undefined")
      oddytwo_fail("ASan/UBSan flags did not reach the detached consumer compile and link")
    endif()
  endif()

  file(GLOB consumer_executables LIST_DIRECTORIES FALSE
    "${_oddytwo_consumer_build}/oddytwo_installed_consumer"
    "${_oddytwo_consumer_build}/Release/oddytwo_installed_consumer"
    "${_oddytwo_consumer_build}/oddytwo_installed_consumer.exe"
    "${_oddytwo_consumer_build}/Release/oddytwo_installed_consumer.exe")
  list(REMOVE_DUPLICATES consumer_executables)
  list(LENGTH consumer_executables consumer_executable_count)
  if(NOT consumer_executable_count EQUAL 1)
    oddytwo_fail("expected one built installed consumer for route controls")
  endif()
  list(GET consumer_executables 0 consumer_executable)
  set(benchmark_controls noop drain-omitted)
  set(_oddytwo_darwin_measurement_qualified FALSE)
  set(_oddytwo_darwin_measurement_compiled FALSE)
  if(compile_commands MATCHES "ODDYTWO_CONSUMER_DARWIN_MEASUREMENT=1")
    set(_oddytwo_darwin_measurement_compiled TRUE)
  endif()
  if(EXISTS "${BUILD_DIR}/compiler-identity.txt")
    file(STRINGS "${BUILD_DIR}/compiler-identity.txt" darwin_system_identity
      REGEX "^System: Darwin( |$)")
    if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin" AND darwin_system_identity)
      if(NOT _oddytwo_darwin_measurement_compiled)
        oddytwo_fail("Darwin host/build identity does not have the compiled monotonic benchmark backend")
      endif()
      set(_oddytwo_darwin_measurement_qualified TRUE)
    endif()
  endif()
  if(_oddytwo_consumer_benchmark STREQUAL "timed" AND _oddytwo_darwin_measurement_qualified)
    list(APPEND benchmark_controls clock-failed clock-unchanged clock-backward clock-overflow)
  endif()
  foreach(control IN LISTS benchmark_controls)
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
    set(expected_record "consumer_benchmark_control_rejected: ${control}; cause=${expected_cause}")
    oddytwo_run_sandbox("${_oddytwo_policy}" "driver_control_${control}"
      control_output control_error control_result
      "${consumer_executable}" "${_oddytwo_detached_shim}" "${_oddytwo_detached_cartridge}"
      "--benchmark-control=${control}")
    oddytwo_classify_control("${control_result}" "${control_output}"
      "${control_error}" "${expected_record}" control_accepted control_reason)
    if(NOT control_accepted)
      oddytwo_fail("benchmark driver control '${control}' was not rejected for '${expected_cause}': ${control_reason}; output=${control_output}${control_error}")
    endif()
    file(APPEND "${_oddytwo_local_report}"
      "driver_control_${control}=rejected:${expected_cause}\n")
    message(STATUS "consumer_benchmark_control_${control}: PASS")
  endforeach()
  if(NOT _oddytwo_consumer_benchmark STREQUAL "timed" OR
     NOT _oddytwo_darwin_measurement_qualified)
    file(APPEND "${_oddytwo_local_report}"
      "driver_clock_controls=skipped-unqualified-backend-or-instrumented-mode\n")
  endif()
  if(_oddytwo_darwin_measurement_compiled)
    file(APPEND "${_oddytwo_local_report}" "benchmark_clock_backend_compiled=1\n")
  else()
    file(APPEND "${_oddytwo_local_report}" "benchmark_clock_backend_compiled=0\n")
  endif()

  oddytwo_test_consumer("${_oddytwo_consumer_build}" positive_test_output positive_test_error)
  set(positive_test_log "${positive_test_output}${positive_test_error}")
  oddytwo_marker_failure("${positive_test_log}" positive_marker_failure)
  if(NOT positive_marker_failure STREQUAL "")
    oddytwo_fail("detached consumer proof inventory was incomplete: ${positive_marker_failure}")
  endif()
  set(child_junit "${_oddytwo_consumer_build}/ctest-results.xml")
  oddytwo_assert_installed_test("${child_junit}" installed_consumer_save "consumer_save_replay: PASS")
  oddytwo_assert_installed_test("${child_junit}" installed_consumer_character "consumer_character_route: PASS")
  if(ODDYTWO_HELLO_CARTRIDGE_PATH)
    oddytwo_assert_installed_test("${child_junit}" installed_consumer_hello "consumer_hello_route: PASS")
    set(expected_record "consumer_hello_control_rejected: disabled-printchar; cause=printchar-raster")
    oddytwo_run_sandbox("${_oddytwo_policy}" "hello_control_disabled_printchar"
      control_output control_error control_result
      "${consumer_executable}" --hello "${_oddytwo_detached_hello_firmware}"
      "${_oddytwo_detached_hello_cartridge}" "${_oddytwo_detached_hello_glyphs}"
      --hello-control=disabled-printchar)
    oddytwo_classify_control("${control_result}" "${control_output}"
      "${control_error}" "${expected_record}" control_accepted control_reason)
    if(NOT control_accepted)
      oddytwo_fail("disabled Hello printchar did not produce the expected pixel failure: ${control_reason}; output=${control_output}${control_error}")
    endif()
  endif()
  if(ODDYTWO_JOYSTICK_CARTRIDGE_PATH)
    oddytwo_assert_installed_test("${child_junit}" installed_consumer_joystick "consumer_joystick_route: PASS")
    set(expected_record "consumer_joystick_control_rejected: disabled-tableend; cause=joystick-raster")
    oddytwo_run_sandbox("${_oddytwo_policy}" "joystick_control_disabled_tableend"
      control_output control_error control_result
      "${consumer_executable}" --joystick "${_oddytwo_detached_joystick_firmware}"
      "${_oddytwo_detached_joystick_cartridge}" --joystick-control=disabled-tableend)
    oddytwo_classify_control("${control_result}" "${control_output}"
      "${control_error}" "${expected_record}" control_accepted control_reason)
    if(NOT control_accepted)
      oddytwo_fail("disabled joystick tableend did not cause the expected sprite failure: ${control_reason}; output=${control_output}${control_error}")
    endif()
  endif()
  if(DEFINED ODDYTWO_COLLISION_FIXTURE_DIR)
    oddytwo_assert_installed_test("${child_junit}" installed_consumer_collision "consumer_collision_route: PASS")
    oddytwo_extract_collision_fire_record("${positive_test_log}"
      fire_first_audible_sequence fire_first_audible_tick fire_first_audible_value
      fire_last_audible_sequence fire_last_audible_tick fire_last_audible_value
      fire_nonzero_count fire_sample_count
      collision_fire_record_count)
    if(NOT collision_fire_record_count EQUAL 1 OR
       fire_first_audible_sequence STREQUAL "" OR
       fire_first_audible_tick STREQUAL "" OR
       fire_first_audible_value STREQUAL "" OR
       fire_last_audible_sequence STREQUAL "" OR
       fire_last_audible_tick STREQUAL "" OR
       fire_last_audible_value STREQUAL "" OR
       fire_nonzero_count STREQUAL "" OR
       fire_sample_count STREQUAL "")
      oddytwo_fail("installed Collision consumer emitted ${collision_fire_record_count} complete Fire records")
    endif()
    message(STATUS "consumer_collision_fire: PASS first_audible=${fire_first_audible_sequence}/${fire_first_audible_tick}/${fire_first_audible_value} last_audible=${fire_last_audible_sequence}/${fire_last_audible_tick}/${fire_last_audible_value} nonzero=${fire_nonzero_count} samples=${fire_sample_count}")
    oddytwo_extract_collision_control_record("${positive_test_log}" "no-fire"
      no_fire_outcome no_fire_count)
    oddytwo_extract_collision_control_record("${positive_test_log}" "sound-disabled"
      sound_disabled_outcome sound_disabled_count)
    oddytwo_extract_collision_control_record("${positive_test_log}" "wrong-tune"
      wrong_tune_outcome wrong_tune_count)
    oddytwo_extract_collision_control_record("${positive_test_log}" "held-fire"
      held_fire_outcome held_fire_count)
    if(NOT no_fire_count EQUAL 1 OR NOT sound_disabled_count EQUAL 1 OR
       NOT wrong_tune_count EQUAL 1 OR NOT held_fire_count EQUAL 1 OR
       no_fire_outcome STREQUAL "" OR sound_disabled_outcome STREQUAL "" OR
       wrong_tune_outcome STREQUAL "" OR held_fire_outcome STREQUAL "")
      oddytwo_fail("installed Collision consumer did not emit each control outcome exactly once")
    endif()
    set(expected_record "consumer_collision_control_rejected: disabled-snapshot; cause=collision-snapshot")
    oddytwo_run_sandbox("${_oddytwo_policy}" "collision_control_disabled_snapshot"
      control_output control_error control_result
      "${consumer_executable}" --collision
      "${_oddytwo_detached_collision_firmware}"
      "${_oddytwo_detached_collision_cartridge}"
      "${_oddytwo_detached_collision_glyphs}"
      --collision-control=disabled-snapshot)
    oddytwo_classify_control("${control_result}" "${control_output}"
      "${control_error}" "${expected_record}" control_accepted control_reason)
    if(NOT control_accepted)
      oddytwo_fail("disabled Collision snapshot did not produce the expected collision failure: ${control_reason}; output=${control_output}${control_error}")
    endif()
    set(expected_record "consumer_collision_control_rejected: wrong-selector; cause=selector-rejected")
    oddytwo_run_sandbox("${_oddytwo_policy}" "collision_control_wrong_selector"
      control_output control_error control_result
      "${consumer_executable}" --collision
      "${_oddytwo_detached_collision_firmware}"
      "${_oddytwo_detached_collision_cartridge}"
      "${_oddytwo_detached_collision_glyphs}"
      --collision-control=wrong-selector)
    oddytwo_classify_control("${control_result}" "${control_output}"
      "${control_error}" "${expected_record}" control_accepted control_reason)
    if(NOT control_accepted)
      oddytwo_fail("wrong Collision selector did not produce the expected rejection: ${control_reason}; output=${control_output}${control_error}")
    endif()
  endif()
  foreach(marker IN LISTS _oddytwo_required_consumer_markers)
    string(REPLACE ": PASS" "" marker_name "${marker}")
    file(APPEND "${_oddytwo_local_report}" "consumer_marker=${marker_name}:PASS\n")
    message(STATUS "${marker}")
  endforeach()
  set(character_controls "{}")
  foreach(control_record IN ITEMS
      "wrong-row=row-selection" "reversed-bits=horizontal-bit-order" "missing-output=missing-frame")
    string(REPLACE "=" ";" control_fields "${control_record}")
    list(GET control_fields 0 control)
    list(GET control_fields 1 expected_cause)
    set(expected_record "consumer_character_control_rejected: ${control}; cause=${expected_cause}")
    oddytwo_run_sandbox("${_oddytwo_policy}" "character_control_${control}"
      control_output control_error control_result
      "${consumer_executable}" --character "${_oddytwo_detached_shim}"
      "${_oddytwo_detached_character_cartridge}" "${_oddytwo_detached_character_table}"
      "--character-control=${control}")
    oddytwo_classify_control("${control_result}" "${control_output}" "${control_error}"
      "${expected_record}" control_accepted control_reason)
    if(NOT control_accepted)
      oddytwo_fail("character control '${control}' did not report '${expected_cause}': ${control_reason}; output=${control_output}${control_error}")
    endif()
    string(JSON character_controls SET "${character_controls}" "${control}" "\"${expected_cause}\"")
    message(STATUS "consumer_character_control_${control}: PASS")
  endforeach()
  oddytwo_count_proof_marker("${positive_test_log}" "consumer_benchmark_semantics: PASS" "ctest" benchmark_semantics_count)
  if(NOT benchmark_semantics_count EQUAL 1)
    oddytwo_fail("required installed benchmark semantics record occurred ${benchmark_semantics_count} times")
  endif()
  oddytwo_extract_benchmark_json("${positive_test_log}" benchmark_json benchmark_json_count)
  if(NOT benchmark_json_count EQUAL 1 OR benchmark_json STREQUAL "")
    oddytwo_fail("installed consumer emitted ${benchmark_json_count} complete benchmark JSON records")
  endif()
  string(JSON benchmark_schema ERROR_VARIABLE benchmark_json_error GET "${benchmark_json}" schema)
  if(NOT benchmark_json_error STREQUAL "NOTFOUND" OR
     NOT benchmark_schema STREQUAL "oddytwo-installed-benchmark-v1")
    oddytwo_fail("benchmark JSON is malformed or has an unsupported schema")
  endif()
  string(JSON benchmark_mode ERROR_VARIABLE benchmark_json_error GET "${benchmark_json}" mode)
  if(NOT benchmark_json_error STREQUAL "NOTFOUND" OR
     NOT benchmark_mode STREQUAL _oddytwo_consumer_benchmark)
    oddytwo_fail("benchmark JSON mode does not match the actual sanitizer status")
  endif()
  string(JSON benchmark_performance ERROR_VARIABLE benchmark_json_error GET "${benchmark_json}" performance)
  if(NOT benchmark_json_error STREQUAL "NOTFOUND")
    oddytwo_fail("benchmark JSON omits its performance disposition")
  endif()
  string(JSON benchmark_clock_backend ERROR_VARIABLE benchmark_json_error GET "${benchmark_json}" monotonic_backend)
  if(NOT benchmark_json_error STREQUAL "NOTFOUND")
    oddytwo_fail("benchmark JSON omits its monotonic clock backend")
  endif()
  string(JSON benchmark_rss_backend ERROR_VARIABLE benchmark_json_error GET "${benchmark_json}" rss_backend)
  if(NOT benchmark_json_error STREQUAL "NOTFOUND")
    oddytwo_fail("benchmark JSON omits its RSS backend")
  endif()
  if(_oddytwo_consumer_benchmark STREQUAL "timed" AND
     _oddytwo_darwin_measurement_qualified AND
     benchmark_performance STREQUAL "measured" AND
     (NOT benchmark_clock_backend STREQUAL "clock_gettime/CLOCK_MONOTONIC" OR
      NOT benchmark_rss_backend STREQUAL "getrusage/RUSAGE_SELF/ru_maxrss"))
    oddytwo_fail("measured Darwin benchmark report does not name the compiled monotonic and RSS backends")
  endif()
  foreach(required_field IN ITEMS compiler os architecture monotonic_backend rss_backend
      warmups measured_trials target_guest_ticks chunk_guest_ticks max_calls_per_trial
      semantic_validation semantic_repeatability machine_storage limitations)
    string(JSON required_value ERROR_VARIABLE benchmark_json_error GET "${benchmark_json}" ${required_field})
    if(NOT benchmark_json_error STREQUAL "NOTFOUND")
      oddytwo_fail("benchmark JSON omits required field '${required_field}'")
    endif()
  endforeach()
  if(_oddytwo_consumer_benchmark STREQUAL "semantic")
    if(NOT benchmark_performance STREQUAL "not-measured-instrumented")
      oddytwo_fail("instrumented benchmark JSON contains an invalid measurement disposition")
    endif()
    oddytwo_count_proof_marker("${positive_test_log}" "consumer_benchmark_measurement: NOT_MEASURED_INSTRUMENTED" "ctest" benchmark_measurement_count)
  else()
    if(benchmark_performance STREQUAL "measured")
      oddytwo_count_proof_marker("${positive_test_log}" "consumer_benchmark_measurement: PASS" "ctest" benchmark_measurement_count)
      foreach(required_field IN ITEMS throughput_unit throughput_trials throughput_min
          throughput_median throughput_max api_call_count pressure_count call_latency_unit
          call_latency_count call_latency_min call_latency_median call_latency_p95_nearest_rank
          call_latency_max driver_elapsed_unit driver_elapsed_trials process_peak_rss_unit
          process_peak_rss caller_frame_buffer_bytes caller_frame_metadata_buffer_bytes
          caller_audio_buffer_bytes caller_output_buffer_unit caller_output_buffer_bytes)
        string(JSON required_value ERROR_VARIABLE benchmark_json_error GET "${benchmark_json}" ${required_field})
        if(NOT benchmark_json_error STREQUAL "NOTFOUND")
          oddytwo_fail("measured benchmark JSON omits required field '${required_field}'")
        endif()
      endforeach()
    elseif(benchmark_performance STREQUAL "unavailable")
      oddytwo_count_proof_marker("${positive_test_log}" "consumer_benchmark_measurement: UNAVAILABLE" "ctest" benchmark_measurement_count)
    else()
      oddytwo_fail("ordinary benchmark JSON has an invalid performance disposition")
    endif()
  endif()
  if(NOT benchmark_measurement_count EQUAL 1)
    oddytwo_fail("installed consumer benchmark measurement disposition occurred ${benchmark_measurement_count} times")
  endif()
  foreach(private_path IN ITEMS "${_oddytwo_source_real}" "${_oddytwo_build_real}" "${_oddytwo_stage_real}")
    string(FIND "${benchmark_json}" "${private_path}" private_path_position)
    if(NOT private_path_position EQUAL -1)
      oddytwo_fail("benchmark JSON contains a private provider or build path")
    endif()
  endforeach()
  file(WRITE "${BUILD_DIR}/benchmark-report.json" "${benchmark_json}\n")
  file(APPEND "${_oddytwo_local_report}"
    "benchmark_mode=${benchmark_mode}\nbenchmark_performance=${benchmark_performance}\n"
    "benchmark_json=${benchmark_json}\n")
  message(STATUS "consumer_benchmark_semantics: PASS")
  message(STATUS "consumer_benchmark_json: ${benchmark_json}")
  if(_oddytwo_consumer_benchmark STREQUAL "semantic")
    message(STATUS "consumer_benchmark_measurement: NOT_MEASURED_INSTRUMENTED")
  elseif(benchmark_performance STREQUAL "measured")
    message(STATUS "consumer_benchmark_measurement: PASS")
  else()
    message(STATUS "consumer_benchmark_measurement: UNAVAILABLE")
  endif()
  file(APPEND "${_oddytwo_local_report}"
    "package_config=${_oddytwo_relocated_real}/lib/cmake/OddyTwo/OddyTwoConfig.cmake\n"
    "compile_and_link_paths=relocated-prefix-only\nsource_denial=verified\nresult=passed\n")

  file(READ "${_oddytwo_local_report}" completed_report)
  string(REPLACE "result=running\n" "" completed_report "${completed_report}")
  file(WRITE "${_oddytwo_local_report}" "${completed_report}")

  file(APPEND "${_oddytwo_local_report}" "qualification_markers:\n")
  foreach(marker IN ITEMS
      package_source_denied
      package_missing_config
      package_missing_header
      package_missing_library
      package_noop_rejected
      package_wrong_marker_rejected
      package_unenforced_policy_rejected)
    file(APPEND "${_oddytwo_local_report}" "${marker}=PASS\n")
    message(STATUS "${marker}: PASS")
  endforeach()
  file(APPEND "${_oddytwo_local_report}" "")

  file(READ "${_oddytwo_workspace}/.oddytwo-owned-workspace" workspace_marker)
  file(REAL_PATH "${_oddytwo_workspace}" workspace_real_for_cleanup)
  oddytwo_path_within("${workspace_real_for_cleanup}" "${_oddytwo_temp_root}" cleanup_in_temp)
  if(NOT cleanup_in_temp OR NOT workspace_marker STREQUAL "oddytwo-installed-consumer-v1\n")
    oddytwo_fail("temporary cleanup ownership or containment validation failed")
  endif()
  file(REMOVE_RECURSE "${workspace_real_for_cleanup}")

  # The relocated prefix was checked byte-for-byte against the staged library.
  list(LENGTH _oddytwo_original_libraries library_count)
  if(NOT library_count EQUAL 1)
    oddytwo_fail("character evidence requires exactly one staged library")
  endif()
  set(character_evidence "{}")
  string(JSON character_evidence SET "${character_evidence}" route_id "\"original_character_table\"")
  string(JSON character_evidence SET "${character_evidence}" installed_library_sha256 "\"${original_digest}\"")
  string(JSON character_evidence SET "${character_evidence}" assets "${character_assets}")
  string(JSON character_evidence SET "${character_evidence}" controls "${character_controls}")
  file(WRITE "${character_report}" "${character_evidence}\n")
  if(ODDYTWO_HELLO_CARTRIDGE_PATH)
    set(hello_evidence "{\n      \"firmware_route_id\":\"original_hello_firmware\",\n      \"cartridge_route_id\":\"third_party_homebrew_cartridge\",\n      \"character_route_id\":\"original_character_table\",\n      \"test_case\":\"installed_consumer_hello\",\n      \"result\":\"passed\",\n      \"disabled_printchar\":\"printchar-raster\",\n      \"installed_library_sha256\":\"${original_digest}\"\n    }")
    string(JSON hello_evidence SET "${hello_evidence}" assets "${hello_assets}")
    file(WRITE "${hello_report}" "${hello_evidence}\n")
  endif()
  if(ODDYTWO_JOYSTICK_CARTRIDGE_PATH)
    set(joystick_evidence "{\n      \"profile_id\":\"synthetic_ntsc_8244_frame_irq\",\n      \"firmware_route_id\":\"original_joystick_firmware\",\n      \"cartridge_route_id\":\"third_party_homebrew_cartridge\",\n      \"test_case\":\"installed_consumer_joystick\",\n      \"result\":\"passed\",\n      \"disabled_tableend\":\"joystick-raster\",\n      \"installed_library_sha256\":\"${original_digest}\"\n    }")
    string(JSON joystick_evidence SET "${joystick_evidence}" assets "${joystick_assets}")
    file(WRITE "${joystick_report}" "${joystick_evidence}\n")
  endif()
  if(DEFINED ODDYTWO_COLLISION_FIXTURE_DIR)
    set(collision_evidence "{}")
    string(JSON collision_evidence SET "${collision_evidence}" profile_id "\"synthetic_ntsc_8244_frame_irq\"")
    string(JSON collision_evidence SET "${collision_evidence}" board_id "\"unbanked_2k\"")
    string(JSON collision_evidence SET "${collision_evidence}" firmware_route_id "\"original_collision_firmware\"")
    string(JSON collision_evidence SET "${collision_evidence}" cartridge_route_id "\"third_party_homebrew_cartridge\"")
    string(JSON collision_evidence SET "${collision_evidence}" character_route_id "\"original_character_table\"")
    string(JSON collision_evidence SET "${collision_evidence}" test_case "\"installed_consumer_collision\"")
    string(JSON collision_evidence SET "${collision_evidence}" result "\"passed\"")
    string(JSON collision_evidence SET "${collision_evidence}" disabled_snapshot "\"collision-snapshot\"")
    string(JSON collision_evidence SET "${collision_evidence}" wrong_selector "\"selector-rejected\"")
    string(JSON collision_evidence SET "${collision_evidence}" installed_library_sha256 "\"${original_digest}\"")
    string(JSON collision_evidence SET "${collision_evidence}" fire_first_audible_sequence "${fire_first_audible_sequence}")
    string(JSON collision_evidence SET "${collision_evidence}" fire_first_audible_tick "${fire_first_audible_tick}")
    string(JSON collision_evidence SET "${collision_evidence}" fire_first_audible_value "${fire_first_audible_value}")
    string(JSON collision_evidence SET "${collision_evidence}" fire_last_audible_sequence "${fire_last_audible_sequence}")
    string(JSON collision_evidence SET "${collision_evidence}" fire_last_audible_tick "${fire_last_audible_tick}")
    string(JSON collision_evidence SET "${collision_evidence}" fire_last_audible_value "${fire_last_audible_value}")
    string(JSON collision_evidence SET "${collision_evidence}" fire_nonzero_count "${fire_nonzero_count}")
    string(JSON collision_evidence SET "${collision_evidence}" fire_sample_count "${fire_sample_count}")
    string(JSON collision_evidence SET "${collision_evidence}" no_fire "\"${no_fire_outcome}\"")
    string(JSON collision_evidence SET "${collision_evidence}" sound_disabled "\"${sound_disabled_outcome}\"")
    string(JSON collision_evidence SET "${collision_evidence}" wrong_tune "\"${wrong_tune_outcome}\"")
    string(JSON collision_evidence SET "${collision_evidence}" held_fire "\"${held_fire_outcome}\"")
    string(JSON collision_evidence SET "${collision_evidence}" assets "${collision_assets}")
    file(WRITE "${collision_report}" "${collision_evidence}\n")
  endif()
endfunction()

oddytwo_run_installed_consumer()
