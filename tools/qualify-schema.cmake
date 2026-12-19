cmake_minimum_required(VERSION 3.21)

# Encode a selected member, retaining JSON types rather than treating all values
# as strings. This helper is only used by the explicit schema projection below.
function(qualify_encode_member output json)
  string(JSON type TYPE "${json}" ${ARGN})
  string(JSON value GET "${json}" ${ARGN})
  if(type STREQUAL "STRING")
    string(REPLACE "\\" "\\\\" value "${value}")
    string(REPLACE "\"" "\\\"" value "${value}")
    string(REPLACE "\n" "\\n" value "${value}")
    string(REPLACE "\r" "\\r" value "${value}")
    string(REPLACE "\t" "\\t" value "${value}")
    string(ASCII 8 backspace)
    string(ASCII 12 formfeed)
    string(REPLACE "${backspace}" "\\b" value "${value}")
    string(REPLACE "${formfeed}" "\\f" value "${value}")
    set(value "\"${value}\"")
  elseif(type STREQUAL "BOOLEAN")
    if(value)
      set(value true)
    else()
      set(value false)
    endif()
  elseif(type STREQUAL "NULL")
    set(value null)
  endif()
  set(${output} "${value}" PARENT_SCOPE)
endfunction()

function(qualify_project_node output json path)
  # Candidate lanes use precisely the lane schema, with one parent-measured span.
  if(path MATCHES "^candidate[.]lanes[.](ordinary|sanitized)([.]|$)")
    string(REGEX REPLACE "^candidate[.]lanes[.](ordinary|sanitized)" "root" path "${path}")
    set(candidate_lane TRUE)
  endif()
  string(JSON type TYPE "${json}")
  if(type STREQUAL "OBJECT")
    if(path STREQUAL "candidate")
      set(allowed schema run_id result source_base_revision source_snapshot lanes
        hello_assembler_commit hello_build_seconds collision_build_seconds
        aggregate_controls qualification_mode timing_scope differential_status
        hardware_status stock_firmware_status)
    elseif(path STREQUAL "candidate.lanes")
      set(allowed ordinary sanitized)
    elseif(path STREQUAL "candidate.aggregate_controls")
      set(allowed ordinary sanitized lifecycle)
    elseif(path STREQUAL "candidate.aggregate_controls.lifecycle")
      set(allowed interruption stale_pass_removal lock_contention worker_bypass nested_timing)
    elseif(path MATCHES "^candidate[.]aggregate_controls[.](ordinary|sanitized)$")
      qualify_report_control_names(allowed)
    elseif(path STREQUAL "candidate.source_snapshot")
      set(allowed sha256 inputs)
    elseif(path STREQUAL "candidate.source_snapshot.inputs[]")
      set(allowed file sha256)
    elseif(path STREQUAL "root")
      set(allowed schema run_id result mode source_base_revision source_snapshot
        toolchain sanitizers installed_library source_denial route fixtures character_fixture hello_fixture joystick_fixture collision_fixture inventory
        controls control_causes qualification_markers consumer_markers package_markers
        benchmark benchmark_controls nested_stage_timings)
      if(candidate_lane)
        list(APPEND allowed elapsed_seconds)
      endif()
    elseif(path STREQUAL "root.source_snapshot")
      set(allowed algorithm sha256 inputs)
    elseif(path STREQUAL "root.source_snapshot.inputs[]")
      set(allowed file sha256)
    elseif(path STREQUAL "root.toolchain")
      set(allowed architecture build_type cmake_version compiler_id compiler_version
        generator language system system_version)
    elseif(path STREQUAL "root.sanitizers")
      set(allowed available executed reason requested status)
    elseif(path STREQUAL "root.installed_library")
      set(allowed sha256)
    elseif(path STREQUAL "root.source_denial")
      set(allowed backend result)
    elseif(path STREQUAL "root.route")
      set(allowed board_id cartridge_route_id profile_id shim_route_id)
    elseif(path STREQUAL "root.fixtures")
      set(allowed shim cartridge recipe)
    elseif(path MATCHES "^root[.]fixtures[.](shim|cartridge)$")
      set(allowed id file extent_bytes sha256 source_rights generated_bytes_rights)
    elseif(path STREQUAL "root.fixtures.recipe")
      set(allowed command emitter_sha256 listing_sha256)
    elseif(path STREQUAL "root.character_fixture")
      set(allowed route_id installed_library_sha256 assets controls)
    elseif(path STREQUAL "root.character_fixture.assets")
      set(allowed cartridge table)
    elseif(path MATCHES "^root[.]character_fixture[.]assets[.](cartridge|table)$")
      set(allowed extent_bytes sha256)
    elseif(path STREQUAL "root.character_fixture.controls")
      set(allowed wrong-row reversed-bits missing-output)
    elseif(path STREQUAL "root.hello_fixture")
      set(allowed firmware_route_id cartridge_route_id character_route_id assets test_case result
        disabled_printchar installed_library_sha256)
    elseif(path STREQUAL "root.hello_fixture.assets")
      set(allowed firmware cartridge glyphs)
    elseif(path MATCHES "^root[.]hello_fixture[.]assets[.](firmware|cartridge|glyphs)$")
      set(allowed extent_bytes sha256)
    elseif(path STREQUAL "root.joystick_fixture")
      set(allowed profile_id firmware_route_id cartridge_route_id assets test_case result
        disabled_tableend installed_library_sha256)
    elseif(path STREQUAL "root.joystick_fixture.assets")
      set(allowed firmware cartridge)
    elseif(path MATCHES "^root[.]joystick_fixture[.]assets[.](firmware|cartridge)$")
      set(allowed extent_bytes sha256)
    elseif(path STREQUAL "root.collision_fixture")
      set(allowed profile_id board_id firmware_route_id cartridge_route_id character_route_id
        test_case result disabled_snapshot wrong_selector installed_library_sha256
        fire_first_audible_sequence fire_first_audible_tick fire_first_audible_value
        fire_last_audible_sequence fire_last_audible_tick fire_last_audible_value
        fire_nonzero_count fire_sample_count
        no_fire sound_disabled wrong_tune held_fire assets)
    elseif(path STREQUAL "root.collision_fixture.assets")
      set(allowed cartridge firmware glyphs)
    elseif(path MATCHES "^root[.]collision_fixture[.]assets[.](firmware|cartridge|glyphs)$")
      set(allowed extent_bytes sha256)
    elseif(path STREQUAL "root.inventory")
      set(allowed discovered_cases discovered_count executed_cases executed_count
        required_cases required_count skipped_count)
    elseif(path STREQUAL "root.controls" OR path STREQUAL "root.control_causes")
      set(allowed evidence_empty evidence_missing evidence_skipped guest_budget
        guest_failure guest_unrelated_error input_missing input_wrong missing_audio
        missing_video omit_required timeout wrong_literal wrong_pixel wrong_sample
        package_missing_config package_missing_header package_missing_library
        package_noop_rejected package_source_denied package_unenforced_policy_rejected
        package_wrong_marker_rejected)
    elseif(path STREQUAL "root.benchmark")
      set(allowed api_call_count architecture call_latency_count call_latency_max
        call_latency_median call_latency_min call_latency_p95_nearest_rank
        call_latency_samples_sorted call_latency_unit caller_audio_buffer_bytes
        caller_frame_buffer_bytes caller_frame_metadata_buffer_bytes
        caller_output_buffer_bytes caller_output_buffer_unit chunk_guest_ticks
        compiler driver_elapsed_trials driver_elapsed_unit installed_library_sha256
        lane_run_id limitations machine_storage max_calls_per_trial measured_trials
        mode monotonic_backend os performance pressure_count process_peak_rss
        process_peak_rss_unit rss_backend schema semantic_repeatability
        semantic_validation target_guest_ticks throughput_max throughput_median
        throughput_min throughput_trials throughput_unit warmups)
    elseif(path STREQUAL "root.benchmark_controls")
      set(allowed clock-backward clock-failed clock-overflow clock-unchanged
        drain-omitted noop)
    elseif(path STREQUAL "root.nested_stage_timings[]")
      set(allowed name scope seconds)
    else()
      qualify_fail("unknown report object ${path}")
    endif()
    set(projected "{}")
    string(JSON count LENGTH "${json}")
    if(count GREATER 0)
      math(EXPR last "${count} - 1")
      foreach(index RANGE 0 ${last})
        string(JSON key MEMBER "${json}" ${index})
        if(NOT key IN_LIST allowed)
          qualify_fail("unknown report field ${path}.${key}")
        endif()
        qualify_encode_member(member "${json}" "${key}")
        qualify_project_node(selected "${member}" "${path}.${key}")
        string(JSON projected SET "${projected}" "${key}" "${selected}")
      endforeach()
    endif()
  elseif(type STREQUAL "ARRAY")
    if(path MATCHES "^root[.]benchmark[.](call_latency_samples_sorted|throughput_trials|driver_elapsed_trials)$")
      # JSON parsing already proves array syntax; the semantic validator checks
      # each number and its relations. Do not reconstruct hundreds of numeric
      # members for every copied-report control.
      string(REGEX REPLACE "[0-9eE+., \t\r\n-]" "" numeric_remainder "${json}")
      string(REPLACE "[" "" numeric_remainder "${numeric_remainder}")
      string(REPLACE "]" "" numeric_remainder "${numeric_remainder}")
      if(NOT numeric_remainder STREQUAL "")
        qualify_fail("unexpected nonnumeric benchmark array member")
      endif()
      set(${output} "${json}" PARENT_SCOPE)
      return()
    endif()
    set(projected "[]")
    string(JSON count LENGTH "${json}")
    if(count GREATER 0)
      math(EXPR last "${count} - 1")
      foreach(index RANGE 0 ${last})
        qualify_encode_member(member "${json}" ${index})
        qualify_project_node(selected "${member}" "${path}[]")
        string(JSON projected SET "${projected}" ${index} "${selected}")
      endforeach()
    endif()
  else()
    set(projected "${json}")
  endif()
  set(${output} "${projected}" PARENT_SCOPE)
endfunction()

function(qualify_require_path_free projected)
  # Projection normalizes escaped slashes/unicode before this locator check.
  # Metadata uses relative forward-slash paths; filesystem locators, file URLs
  # and literal backslashes (including Windows/UNC paths) are not public data.
  string(FIND "${projected}" "\\\\" literal_backslash)
  if(projected MATCHES "\"/|[ \t\r\n=(]/|[ \t\r\n=\"(][A-Za-z]:/|file://" OR
     NOT literal_backslash EQUAL -1)
    qualify_fail("projected report contains a private filesystem locator")
  endif()
endfunction()

function(qualify_project_lane output json)
  qualify_project_node(projected "${json}" root)
  qualify_require_path_free("${projected}")
  set(${output} "${projected}" PARENT_SCOPE)
endfunction()
