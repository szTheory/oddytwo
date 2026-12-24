cmake_minimum_required(VERSION 3.21)
# version.txt is the single release-version source. Release Please's simple
# strategy rewrites the full value, including any -alpha.N suffix. CMake's
# project() does not accept a prerelease suffix, so the numeric base is derived
# for the CMake project version. The full value is checked against the release
# tag by tools/check-version-consistency.sh.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/version.txt" ODDYTWO_RELEASE_VERSION LIMIT_COUNT 1)
if(NOT ODDYTWO_RELEASE_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+(-[0-9A-Za-z][0-9A-Za-z.-]*)?$")
  message(FATAL_ERROR
    "version.txt must contain <major>.<minor>.<patch>[-prerelease]; got '${ODDYTWO_RELEASE_VERSION}'")
endif()
string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+" ODDYTWO_PROJECT_VERSION "${ODDYTWO_RELEASE_VERSION}")
project(OddyTwo VERSION ${ODDYTWO_PROJECT_VERSION} LANGUAGES C)

# The libretro preview reports the full release version, including any
# prerelease suffix. Generate it from the same version.txt instead of keeping a
# second hard-coded copy in src/libretro/core.c.
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated")
configure_file(
  "${CMAKE_CURRENT_SOURCE_DIR}/src/libretro/oddytwo_version.h.in"
  "${CMAKE_CURRENT_BINARY_DIR}/generated/oddytwo_version.h"
  @ONLY)

include(CTest)
include(CMakePackageConfigHelpers)

option(ODDYTWO_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(ODDYTWO_LIBRETRO "Build the Linux libretro preview core" OFF)
set(ODDYTWO_SANITIZER_STATUS "disabled")
set(ODDYTWO_SANITIZER_REASON "sanitizers were not requested")
if(ODDYTWO_SANITIZERS)
  if(MSVC)
    set(ODDYTWO_SANITIZER_STATUS "unavailable")
    set(ODDYTWO_SANITIZER_REASON "this CMake configuration requires combined -fsanitize=address,undefined flags")
  else()
    include(CheckCSourceCompiles)
    set(_oddytwo_saved_required_flags "${CMAKE_REQUIRED_FLAGS}")
    set(_oddytwo_saved_required_link_options "${CMAKE_REQUIRED_LINK_OPTIONS}")
    set(_oddytwo_saved_try_compile_target_type "${CMAKE_TRY_COMPILE_TARGET_TYPE}")
    set(CMAKE_REQUIRED_FLAGS "${CMAKE_REQUIRED_FLAGS} -fsanitize=address,undefined -fno-omit-frame-pointer")
    list(APPEND CMAKE_REQUIRED_LINK_OPTIONS -fsanitize=address,undefined)
    set(CMAKE_TRY_COMPILE_TARGET_TYPE EXECUTABLE)
    check_c_source_compiles("int main(void) { return 0; }" ODDYTWO_SANITIZERS_COMPILE_AND_LINK)
    set(CMAKE_REQUIRED_FLAGS "${_oddytwo_saved_required_flags}")
    set(CMAKE_REQUIRED_LINK_OPTIONS "${_oddytwo_saved_required_link_options}")
    set(CMAKE_TRY_COMPILE_TARGET_TYPE "${_oddytwo_saved_try_compile_target_type}")
    if(ODDYTWO_SANITIZERS_COMPILE_AND_LINK)
      set(ODDYTWO_SANITIZER_STATUS "supported")
      set(ODDYTWO_SANITIZER_REASON "compiler accepted and linked the ASan/UBSan probe")
    else()
      set(ODDYTWO_SANITIZER_STATUS "unavailable")
      set(ODDYTWO_SANITIZER_REASON "compiler or linker rejected the ASan/UBSan probe")
    endif()
  endif()
endif()

add_library(oddytwo STATIC src/machine.c src/save.c src/cpu8048.c src/vdc8244.c src/sha256.c)
add_library(OddyTwo::oddytwo ALIAS oddytwo)
target_include_directories(oddytwo
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
set_target_properties(oddytwo PROPERTIES
  C_STANDARD 17
  C_STANDARD_REQUIRED ON
  C_EXTENSIONS OFF
  POSITION_INDEPENDENT_CODE ON
)

if(ODDYTWO_LIBRETRO)
  if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "The OddyTwo libretro preview build targets Linux")
  endif()
  add_library(oddytwo_libretro MODULE src/libretro/core.c src/libretro/media.c)
  target_include_directories(oddytwo_libretro PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated" "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(oddytwo_libretro PRIVATE OddyTwo::oddytwo)
  target_compile_options(oddytwo_libretro PRIVATE -Wall -Wextra -Wpedantic -Werror)
  target_link_options(oddytwo_libretro PRIVATE "LINKER:--exclude-libs,ALL")
  set_target_properties(oddytwo_libretro PROPERTIES
    C_STANDARD 17
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
    C_VISIBILITY_PRESET hidden
    PREFIX ""
  )
endif()

file(WRITE "${CMAKE_BINARY_DIR}/compiler-identity.txt"
  "Compiler ID: ${CMAKE_C_COMPILER_ID}\nCompiler version: ${CMAKE_C_COMPILER_VERSION}\nCMake version: ${CMAKE_VERSION}\nSystem: ${CMAKE_SYSTEM_NAME}\nSystem version: ${CMAKE_SYSTEM_VERSION}\nArchitecture: ${CMAKE_SYSTEM_PROCESSOR}\nGenerator: ${CMAKE_GENERATOR}\nBuild type: ${CMAKE_BUILD_TYPE}\nCompiler path: ${CMAKE_C_COMPILER}\n")
file(WRITE "${CMAKE_BINARY_DIR}/sanitizer-status.txt"
  "status=${ODDYTWO_SANITIZER_STATUS}\nreason=${ODDYTWO_SANITIZER_REASON}\n")
message(STATUS "OddyTwo sanitizer status: ${ODDYTWO_SANITIZER_STATUS} (${ODDYTWO_SANITIZER_REASON})")

if(BUILD_TESTING)
  set(ODDYTWO_FIXTURE_DIR "${CMAKE_CURRENT_BINARY_DIR}/fixture")
  set(ODDYTWO_FIXTURE_REBUILT_DIR "${CMAKE_CURRENT_BINARY_DIR}/fixture-rebuilt")
  set(ODDYTWO_FIXTURE_FILES
    "${ODDYTWO_FIXTURE_DIR}/shim.bin"
    "${ODDYTWO_FIXTURE_DIR}/cartridge.bin")
  set(ODDYTWO_FIXTURE_REBUILT_FILES
    "${ODDYTWO_FIXTURE_REBUILT_DIR}/shim.bin"
    "${ODDYTWO_FIXTURE_REBUILT_DIR}/cartridge.bin")

  add_executable(oddytwo_emit_diagnostic tools/emit_diagnostic.c)
  set_target_properties(oddytwo_emit_diagnostic PROPERTIES
    C_STANDARD 17
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
  )
  add_custom_command(
    OUTPUT ${ODDYTWO_FIXTURE_FILES}
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${ODDYTWO_FIXTURE_DIR}"
    COMMAND $<TARGET_FILE:oddytwo_emit_diagnostic> "${ODDYTWO_FIXTURE_DIR}"
    DEPENDS oddytwo_emit_diagnostic tools/emit_diagnostic.c
    VERBATIM
  )
  add_custom_command(
    OUTPUT ${ODDYTWO_FIXTURE_REBUILT_FILES}
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${ODDYTWO_FIXTURE_REBUILT_DIR}"
    COMMAND $<TARGET_FILE:oddytwo_emit_diagnostic> "${ODDYTWO_FIXTURE_REBUILT_DIR}"
    DEPENDS oddytwo_emit_diagnostic tools/emit_diagnostic.c
    VERBATIM
  )
  add_custom_target(oddytwo_fixture_images ALL
    DEPENDS ${ODDYTWO_FIXTURE_FILES} ${ODDYTWO_FIXTURE_REBUILT_FILES})

  set(ODDYTWO_CHARACTER_FIXTURE_DIR "${CMAKE_CURRENT_BINARY_DIR}/character-fixture")
  set(ODDYTWO_CHARACTER_FIXTURE_REBUILT_DIR "${CMAKE_CURRENT_BINARY_DIR}/character-fixture-rebuilt")
  set(ODDYTWO_CHARACTER_FIXTURE_FILES
    "${ODDYTWO_CHARACTER_FIXTURE_DIR}/character-cartridge.bin"
    "${ODDYTWO_CHARACTER_FIXTURE_DIR}/character-table.bin")
  set(ODDYTWO_CHARACTER_FIXTURE_REBUILT_FILES
    "${ODDYTWO_CHARACTER_FIXTURE_REBUILT_DIR}/character-cartridge.bin"
    "${ODDYTWO_CHARACTER_FIXTURE_REBUILT_DIR}/character-table.bin")
  add_executable(oddytwo_emit_character_cartridge tools/emit_character_cartridge.c)
  set_target_properties(oddytwo_emit_character_cartridge PROPERTIES
    C_STANDARD 17
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
  )
  add_custom_command(
    OUTPUT ${ODDYTWO_CHARACTER_FIXTURE_FILES}
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${ODDYTWO_CHARACTER_FIXTURE_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E rm -f ${ODDYTWO_CHARACTER_FIXTURE_FILES}
    COMMAND $<TARGET_FILE:oddytwo_emit_character_cartridge> "${ODDYTWO_CHARACTER_FIXTURE_DIR}"
    DEPENDS oddytwo_emit_character_cartridge tools/emit_character_cartridge.c
    VERBATIM
  )
  add_custom_command(
    OUTPUT ${ODDYTWO_CHARACTER_FIXTURE_REBUILT_FILES}
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${ODDYTWO_CHARACTER_FIXTURE_REBUILT_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E rm -f ${ODDYTWO_CHARACTER_FIXTURE_REBUILT_FILES}
    COMMAND $<TARGET_FILE:oddytwo_emit_character_cartridge> "${ODDYTWO_CHARACTER_FIXTURE_REBUILT_DIR}"
    DEPENDS oddytwo_emit_character_cartridge tools/emit_character_cartridge.c
    VERBATIM
  )
  add_custom_target(oddytwo_character_fixture ALL
    COMMAND "${CMAKE_COMMAND}"
      "-DCHARACTER_DIR=${ODDYTWO_CHARACTER_FIXTURE_DIR}"
      "-DREBUILT_DIR=${ODDYTWO_CHARACTER_FIXTURE_REBUILT_DIR}"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/check-character-fixture.cmake"
    DEPENDS
      ${ODDYTWO_CHARACTER_FIXTURE_FILES}
      ${ODDYTWO_CHARACTER_FIXTURE_REBUILT_FILES}
      "${ODDYTWO_FIXTURE_DIR}/shim.bin"
      tools/check-character-fixture.cmake
    VERBATIM
  )
  add_dependencies(oddytwo_character_fixture oddytwo_fixture_images)

  set(ODDYTWO_CENSUS_FIXTURE_DIR "${CMAKE_CURRENT_BINARY_DIR}/census-fixture")
  set(ODDYTWO_CENSUS_FIXTURE_FILES
    "${ODDYTWO_CENSUS_FIXTURE_DIR}/census-firmware.bin"
    "${ODDYTWO_CENSUS_FIXTURE_DIR}/census-cartridge.bin")
  add_executable(oddytwo_emit_census_fixture tools/emit_census_fixture.c)
  set_target_properties(oddytwo_emit_census_fixture PROPERTIES
    C_STANDARD 17
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
  )
  add_custom_command(
    OUTPUT ${ODDYTWO_CENSUS_FIXTURE_FILES}
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${ODDYTWO_CENSUS_FIXTURE_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E rm -f ${ODDYTWO_CENSUS_FIXTURE_FILES}
    COMMAND $<TARGET_FILE:oddytwo_emit_census_fixture> "${ODDYTWO_CENSUS_FIXTURE_DIR}"
    DEPENDS oddytwo_emit_census_fixture tools/emit_census_fixture.c
    VERBATIM
  )
  add_custom_target(oddytwo_census_fixture ALL
    DEPENDS ${ODDYTWO_CENSUS_FIXTURE_FILES})

  add_executable(oddytwo_census
    tools/census.c src/machine.c src/save.c src/cpu8048.c src/vdc8244.c src/sha256.c)
  target_include_directories(oddytwo_census PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  )
  target_compile_definitions(oddytwo_census PRIVATE ODDYTWO_TESTING)
  set_target_properties(oddytwo_census PROPERTIES
    C_STANDARD 17
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
  )
  add_dependencies(oddytwo_census oddytwo_census_fixture
    oddytwo_fixture_images oddytwo_character_fixture)

  set(ODDYTWO_HELLO_FIXTURE_DIR "${CMAKE_CURRENT_BINARY_DIR}/hello-fixture")
  set(ODDYTWO_HELLO_FIXTURE_REBUILT_DIR "${CMAKE_CURRENT_BINARY_DIR}/hello-fixture-rebuilt")
  set(ODDYTWO_HELLO_FIXTURE_FILES
    "${ODDYTWO_HELLO_FIXTURE_DIR}/hello-firmware.bin"
    "${ODDYTWO_HELLO_FIXTURE_DIR}/hello-glyphs.bin")
  set(ODDYTWO_HELLO_FIXTURE_REBUILT_FILES
    "${ODDYTWO_HELLO_FIXTURE_REBUILT_DIR}/hello-firmware.bin"
    "${ODDYTWO_HELLO_FIXTURE_REBUILT_DIR}/hello-glyphs.bin")
  add_executable(oddytwo_emit_hello_firmware tools/emit_hello_firmware.c)
  set_target_properties(oddytwo_emit_hello_firmware PROPERTIES
    C_STANDARD 17
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
  )
  add_custom_command(
    OUTPUT ${ODDYTWO_HELLO_FIXTURE_FILES}
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${ODDYTWO_HELLO_FIXTURE_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E rm -f ${ODDYTWO_HELLO_FIXTURE_FILES}
    COMMAND $<TARGET_FILE:oddytwo_emit_hello_firmware> "${ODDYTWO_HELLO_FIXTURE_DIR}"
    DEPENDS oddytwo_emit_hello_firmware tools/emit_hello_firmware.c
    VERBATIM
  )
  add_custom_command(
    OUTPUT ${ODDYTWO_HELLO_FIXTURE_REBUILT_FILES}
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${ODDYTWO_HELLO_FIXTURE_REBUILT_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E rm -f ${ODDYTWO_HELLO_FIXTURE_REBUILT_FILES}
    COMMAND $<TARGET_FILE:oddytwo_emit_hello_firmware> "${ODDYTWO_HELLO_FIXTURE_REBUILT_DIR}"
    DEPENDS oddytwo_emit_hello_firmware tools/emit_hello_firmware.c
    VERBATIM
  )
  add_custom_target(oddytwo_hello_firmware
    COMMAND "${CMAKE_COMMAND}" -E compare_files
      "${ODDYTWO_HELLO_FIXTURE_DIR}/hello-firmware.bin"
      "${ODDYTWO_HELLO_FIXTURE_REBUILT_DIR}/hello-firmware.bin"
    COMMAND "${CMAKE_COMMAND}" -E compare_files
      "${ODDYTWO_HELLO_FIXTURE_DIR}/hello-glyphs.bin"
      "${ODDYTWO_HELLO_FIXTURE_REBUILT_DIR}/hello-glyphs.bin"
    DEPENDS ${ODDYTWO_HELLO_FIXTURE_FILES} ${ODDYTWO_HELLO_FIXTURE_REBUILT_FILES}
    VERBATIM
  )

  set(ODDYTWO_DOCKING_BEACON_DIR "${CMAKE_CURRENT_BINARY_DIR}/docking-beacon")
  set(ODDYTWO_DOCKING_BEACON_SHIM "${ODDYTWO_DOCKING_BEACON_DIR}/docking-beacon-shim.bin")
  set(ODDYTWO_DOCKING_BEACON_CART "${ODDYTWO_DOCKING_BEACON_DIR}/docking-beacon.bin")
  add_executable(oddytwo_emit_docking_beacon tools/emit_docking_beacon.c)
  add_executable(oddytwo_docking_beacon_tests tests/docking_beacon.c)
  set_target_properties(oddytwo_emit_docking_beacon oddytwo_docking_beacon_tests PROPERTIES
    C_STANDARD 17
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
  )
  target_link_libraries(oddytwo_docking_beacon_tests PRIVATE OddyTwo::oddytwo)
  add_custom_command(
    OUTPUT "${ODDYTWO_DOCKING_BEACON_SHIM}" "${ODDYTWO_DOCKING_BEACON_CART}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${ODDYTWO_DOCKING_BEACON_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E rm -f "${ODDYTWO_DOCKING_BEACON_SHIM}" "${ODDYTWO_DOCKING_BEACON_CART}"
    COMMAND $<TARGET_FILE:oddytwo_emit_docking_beacon> "${ODDYTWO_DOCKING_BEACON_DIR}"
    DEPENDS oddytwo_emit_docking_beacon tools/emit_docking_beacon.c
    VERBATIM
  )
  add_custom_target(oddytwo_docking_beacon_images
    DEPENDS "${ODDYTWO_DOCKING_BEACON_SHIM}" "${ODDYTWO_DOCKING_BEACON_CART}")
  add_dependencies(oddytwo_docking_beacon_tests oddytwo_docking_beacon_images)
  add_test(NAME guest_docking_beacon COMMAND oddytwo_docking_beacon_tests
    "${ODDYTWO_DOCKING_BEACON_SHIM}" "${ODDYTWO_DOCKING_BEACON_CART}")
  set_tests_properties(guest_docking_beacon PROPERTIES TIMEOUT 10)

  if(ODDYTWO_LIBRETRO)
    add_executable(oddytwo_libretro_test tests/libretro.c)
    target_include_directories(oddytwo_libretro_test PRIVATE src/libretro)
    target_compile_options(oddytwo_libretro_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
    target_link_libraries(oddytwo_libretro_test PRIVATE ${CMAKE_DL_LIBS})
    set_target_properties(oddytwo_libretro_test PROPERTIES
      C_STANDARD 17
      C_STANDARD_REQUIRED ON
      C_EXTENSIONS OFF
    )
    add_dependencies(oddytwo_libretro_test oddytwo_libretro oddytwo_docking_beacon_images)
    add_test(NAME libretro_preview COMMAND oddytwo_libretro_test
      $<TARGET_FILE:oddytwo_libretro> "${ODDYTWO_DOCKING_BEACON_CART}")
    set_tests_properties(libretro_preview PROPERTIES TIMEOUT 15)

    set(ODDYTWO_STOCK_FIXTURE_DIR "${CMAKE_CURRENT_BINARY_DIR}/stock-fixture")
    set(ODDYTWO_STOCK_FIXTURE_FILES
      "${ODDYTWO_STOCK_FIXTURE_DIR}/o2rom.bin"
      "${ODDYTWO_STOCK_FIXTURE_DIR}/charset_i8244.bin"
      "${ODDYTWO_STOCK_FIXTURE_DIR}/stock-cartridge.bin"
      "${ODDYTWO_STOCK_FIXTURE_DIR}/trap-cartridge.bin")
    add_executable(oddytwo_emit_stock_fixture tools/emit_stock_fixture.c)
    set_target_properties(oddytwo_emit_stock_fixture PROPERTIES
      C_STANDARD 17
      C_STANDARD_REQUIRED ON
      C_EXTENSIONS OFF
    )
    if(MSVC)
      target_compile_options(oddytwo_emit_stock_fixture PRIVATE /W4 /WX)
    else()
      target_compile_options(oddytwo_emit_stock_fixture PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    add_custom_command(
      OUTPUT ${ODDYTWO_STOCK_FIXTURE_FILES}
      COMMAND "${CMAKE_COMMAND}" -E make_directory "${ODDYTWO_STOCK_FIXTURE_DIR}"
      COMMAND "${CMAKE_COMMAND}" -E rm -f ${ODDYTWO_STOCK_FIXTURE_FILES}
      COMMAND $<TARGET_FILE:oddytwo_emit_stock_fixture> "${ODDYTWO_STOCK_FIXTURE_DIR}"
      DEPENDS oddytwo_emit_stock_fixture tools/emit_stock_fixture.c
      VERBATIM
    )
    add_custom_target(oddytwo_stock_fixture ALL
      DEPENDS ${ODDYTWO_STOCK_FIXTURE_FILES})

    set(ODDYTWO_STOCK_DIGEST_HEADER
      "${CMAKE_CURRENT_BINARY_DIR}/generated/stock-test-digests.h")
    add_custom_command(
      OUTPUT "${ODDYTWO_STOCK_DIGEST_HEADER}"
      COMMAND "${CMAKE_COMMAND}"
        "-DFIXTURE_DIR=${ODDYTWO_STOCK_FIXTURE_DIR}"
        "-DOUTPUT=${ODDYTWO_STOCK_DIGEST_HEADER}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/emit-stock-digests.cmake"
      DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/emit-stock-digests.cmake"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/emit_stock_fixture.c"
      VERBATIM
    )
    add_custom_target(oddytwo_stock_digests DEPENDS "${ODDYTWO_STOCK_DIGEST_HEADER}")
    # Serialize the digest generation behind the fixture target. Depending on
    # the fixture files directly here duplicates the fixture custom command
    # across targets, and a parallel build then races its exclusive writes.
    add_dependencies(oddytwo_stock_digests oddytwo_stock_fixture)

    add_library(oddytwo_libretro_stock_test_core MODULE
      src/libretro/core.c src/libretro/media.c)
    target_include_directories(oddytwo_libretro_stock_test_core PRIVATE
      "${CMAKE_CURRENT_BINARY_DIR}/generated" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(oddytwo_libretro_stock_test_core PRIVATE
      ODDYTWO_STOCK_TEST_DIGESTS)
    target_link_libraries(oddytwo_libretro_stock_test_core PRIVATE OddyTwo::oddytwo)
    target_compile_options(oddytwo_libretro_stock_test_core PRIVATE
      -Wall -Wextra -Wpedantic -Werror)
    target_link_options(oddytwo_libretro_stock_test_core PRIVATE
      "LINKER:--exclude-libs,ALL")
    set_target_properties(oddytwo_libretro_stock_test_core PROPERTIES
      C_STANDARD 17
      C_STANDARD_REQUIRED ON
      C_EXTENSIONS OFF
      C_VISIBILITY_PRESET hidden
      PREFIX ""
    )
    add_dependencies(oddytwo_libretro_stock_test_core oddytwo_stock_digests)

    add_executable(oddytwo_libretro_stock_test tests/libretro_stock.c)
    target_include_directories(oddytwo_libretro_stock_test PRIVATE src/libretro)
    target_compile_options(oddytwo_libretro_stock_test PRIVATE
      -Wall -Wextra -Wpedantic -Werror)
    target_link_libraries(oddytwo_libretro_stock_test PRIVATE ${CMAKE_DL_LIBS})
    set_target_properties(oddytwo_libretro_stock_test PROPERTIES
      C_STANDARD 17
      C_STANDARD_REQUIRED ON
      C_EXTENSIONS OFF
    )
    add_dependencies(oddytwo_libretro_stock_test
      oddytwo_libretro_stock_test_core oddytwo_stock_fixture
      oddytwo_docking_beacon_images)
    add_test(NAME libretro_stock COMMAND oddytwo_libretro_stock_test
      $<TARGET_FILE:oddytwo_libretro_stock_test_core>
      "${ODDYTWO_STOCK_FIXTURE_DIR}" "${ODDYTWO_DOCKING_BEACON_CART}")
    set_tests_properties(libretro_stock PROPERTIES TIMEOUT 20)
  endif()

  add_executable(oddytwo_tracer tests/tracer.c)
  target_link_libraries(oddytwo_tracer PRIVATE OddyTwo::oddytwo)
  set_target_properties(oddytwo_tracer PROPERTIES
    C_STANDARD 17
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
  )

  add_executable(oddytwo_api_tests tests/api.c src/machine.c src/save.c src/cpu8048.c src/vdc8244.c src/sha256.c)
  target_include_directories(oddytwo_api_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  )
  target_compile_definitions(oddytwo_api_tests PRIVATE ODDYTWO_TESTING)
  set_target_properties(oddytwo_api_tests PROPERTIES
    C_STANDARD 17
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
  )
  add_dependencies(oddytwo_api_tests oddytwo_hello_firmware)
  add_dependencies(oddytwo_api_tests oddytwo_fixture_images oddytwo_character_fixture)

  add_executable(oddytwo_av_tests tests/av.c)
  target_link_libraries(oddytwo_av_tests PRIVATE OddyTwo::oddytwo)
  target_include_directories(oddytwo_av_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  set_target_properties(oddytwo_av_tests PROPERTIES
    C_STANDARD 17
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
  )

  add_executable(oddytwo_cpu_tests tests/cpu.c)
  target_link_libraries(oddytwo_cpu_tests PRIVATE OddyTwo::oddytwo)
  target_include_directories(oddytwo_cpu_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  set_target_properties(oddytwo_cpu_tests PROPERTIES
    C_STANDARD 17
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
  )
  if(MSVC)
    target_compile_options(oddytwo PRIVATE /W4 /WX)
    target_compile_options(oddytwo_tracer PRIVATE /W4 /WX)
    target_compile_options(oddytwo_api_tests PRIVATE /W4 /WX)
    target_compile_options(oddytwo_av_tests PRIVATE /W4 /WX)
    target_compile_options(oddytwo_cpu_tests PRIVATE /W4 /WX)
    target_compile_options(oddytwo_emit_diagnostic PRIVATE /W4 /WX)
    target_compile_options(oddytwo_emit_docking_beacon PRIVATE /W4 /WX)
    target_compile_options(oddytwo_emit_character_cartridge PRIVATE /W4 /WX)
    target_compile_options(oddytwo_emit_hello_firmware PRIVATE /W4 /WX)
    target_compile_options(oddytwo_docking_beacon_tests PRIVATE /W4 /WX)
    target_compile_options(oddytwo_emit_census_fixture PRIVATE /W4 /WX)
    target_compile_options(oddytwo_census PRIVATE /W4 /WX)
  else()
    target_compile_options(oddytwo PRIVATE -Wall -Wextra -Wpedantic -Werror)
    target_compile_options(oddytwo_tracer PRIVATE -Wall -Wextra -Wpedantic -Werror)
    target_compile_options(oddytwo_api_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    target_compile_options(oddytwo_av_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    target_compile_options(oddytwo_cpu_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    target_compile_options(oddytwo_emit_diagnostic PRIVATE -Wall -Wextra -Wpedantic -Werror)
    target_compile_options(oddytwo_emit_docking_beacon PRIVATE -Wall -Wextra -Wpedantic -Werror)
    target_compile_options(oddytwo_emit_character_cartridge PRIVATE -Wall -Wextra -Wpedantic -Werror)
    target_compile_options(oddytwo_emit_hello_firmware PRIVATE -Wall -Wextra -Wpedantic -Werror)
    target_compile_options(oddytwo_docking_beacon_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    target_compile_options(oddytwo_emit_census_fixture PRIVATE -Wall -Wextra -Wpedantic -Werror)
    target_compile_options(oddytwo_census PRIVATE -Wall -Wextra -Wpedantic -Werror)
  endif()

  add_executable(oddytwo_fixture tests/fixture.c)
  target_link_libraries(oddytwo_fixture PRIVATE OddyTwo::oddytwo)
  set_target_properties(oddytwo_fixture PROPERTIES
    C_STANDARD 17
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
  )
  add_dependencies(oddytwo_fixture oddytwo_fixture_images)
  if(MSVC)
    target_compile_options(oddytwo_fixture PRIVATE /W4 /WX)
  else()
    target_compile_options(oddytwo_fixture PRIVATE -Wall -Wextra -Wpedantic -Werror)
  endif()

  foreach(case_name IN ITEMS
      api_lifecycle
      api_instance_isolation
      api_advance_progress
      api_loop_budget
      guest_ram_progress
      console_copy_guest
      guest_input_tracer
      keyboard_joystick_guest
      unsupported_opcode_policy)
    add_test(NAME "${case_name}" COMMAND oddytwo_tracer "${case_name}")
    set_tests_properties("${case_name}" PROPERTIES TIMEOUT 5)
  endforeach()

  foreach(case_name IN ITEMS
      guest_av_tracer
      guest_raster_grid
      guest_raster_status
      guest_vdc_collision
      guest_audio_pattern
      guest_sound_service_irq
      guest_fire_tune
      stock_profile_status
      vdc_register_map
      quad_render_literal
      stock_collision_literal)
    add_test(NAME "${case_name}" COMMAND oddytwo_av_tests "${case_name}")
    set_tests_properties("${case_name}" PROPERTIES TIMEOUT 10)
  endforeach()
  set_tests_properties(guest_fire_tune PROPERTIES TIMEOUT 30 SKIP_RETURN_CODE 77)

  foreach(case_name IN ITEMS
      api_save
      api_null_refusal
      media_extent_refusal
      unsupported_route_refusal
      api_media_copy_isolation
      api_replacement_rollback
      api_ram_capacity
      api_identity_capacity
      api_tick_overflow
      api_input_admission
      api_input_schedule
      api_console_lifecycle
      api_av_pressure
      api_av_coincident
      api_av_time_edges
      api_av_partition
      api_av_joystick_frame_irq
      sha256_vectors)
    add_test(NAME "${case_name}" COMMAND oddytwo_api_tests "${case_name}")
    set_tests_properties("${case_name}" PROPERTIES TIMEOUT 15)
  endforeach()

  add_test(NAME media_contract COMMAND "${CMAKE_COMMAND}"
    "-DAPI_EXECUTABLE=$<TARGET_FILE:oddytwo_api_tests>"
    "-DSHIM=${ODDYTWO_FIXTURE_DIR}/shim.bin"
    "-DCARTRIDGE=${ODDYTWO_FIXTURE_DIR}/cartridge.bin"
    "-DCHARACTER=${ODDYTWO_CHARACTER_FIXTURE_DIR}/character-table.bin"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/check-media-contract.cmake")
  set_tests_properties(media_contract PROPERTIES TIMEOUT 15)

  add_test(NAME api_av_lifecycle COMMAND oddytwo_api_tests api_av_lifecycle
    "${ODDYTWO_HELLO_FIXTURE_DIR}/hello-firmware.bin"
    "${ODDYTWO_HELLO_FIXTURE_DIR}/hello-glyphs.bin")
  set_tests_properties(api_av_lifecycle PROPERTIES TIMEOUT 15)

  add_test(NAME api_av_output COMMAND oddytwo_api_tests api_av_output)
  set_tests_properties(api_av_output PROPERTIES TIMEOUT 10)

  add_test(NAME census_selftest COMMAND "${CMAKE_COMMAND}"
    "-DCENSUS_EXECUTABLE=$<TARGET_FILE:oddytwo_census>"
    "-DRUN_CENSUS=${CMAKE_CURRENT_SOURCE_DIR}/tools/run-census.sh"
    "-DCENSUS_FIRMWARE=${ODDYTWO_CENSUS_FIXTURE_DIR}/census-firmware.bin"
    "-DCENSUS_CARTRIDGE=${ODDYTWO_CENSUS_FIXTURE_DIR}/census-cartridge.bin"
    "-DCHARACTER_TABLE=${ODDYTWO_CHARACTER_FIXTURE_DIR}/character-table.bin"
    "-DDIAGNOSTIC_SHIM=${ODDYTWO_FIXTURE_DIR}/shim.bin"
    "-DDIAGNOSTIC_CARTRIDGE=${ODDYTWO_FIXTURE_DIR}/cartridge.bin"
    "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/census-selftest"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/check-census-selftest.cmake")
  set_tests_properties(census_selftest PROPERTIES TIMEOUT 60)

  # Keep this registration list aligned with oddytwo_cpu_tests --list-cases;
  # tools/check.cmake verifies that executable registry and CTest both match
  # the independent mandatory inventory.
  foreach(case_name IN ITEMS
      cpu_arithmetic_ram
      cpu_register_banks
      cpu_register_stack_psw
      cpu_memory_ports
      cpu_movx_external_data
      cpu_page_bank
      cpu_da_a_vectors
      cpu_opcode_coverage
      cpu_unsupported_repeat
      interrupt_entry_return
      cpu_partition_boundaries
      cpu_warm_reset
      counter_overflow
      timer_prescale
      interrupt_priority_lockout)
    add_test(NAME "${case_name}" COMMAND oddytwo_cpu_tests "${case_name}")
    set_tests_properties("${case_name}" PROPERTIES TIMEOUT 5)
  endforeach()
  add_test(NAME fixture_rebuild_digest COMMAND "${CMAKE_COMMAND}"
    "-DFIXTURE_TEST_MODE=fixture_rebuild_digest"
    "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
    "-DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}"
    "-DFIXTURE_TEST_EXECUTABLE=$<TARGET_FILE:oddytwo_fixture>"
    "-DFIXTURE_PRIMARY_DIR=${ODDYTWO_FIXTURE_DIR}"
    "-DFIXTURE_REBUILT_DIR=${ODDYTWO_FIXTURE_REBUILT_DIR}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/check.cmake")
  add_test(NAME fixture_extent_listing COMMAND "${CMAKE_COMMAND}"
    "-DFIXTURE_TEST_MODE=fixture_extent_listing"
    "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
    "-DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}"
    "-DFIXTURE_TEST_EXECUTABLE=$<TARGET_FILE:oddytwo_fixture>"
    "-DFIXTURE_EMITTER_EXECUTABLE=$<TARGET_FILE:oddytwo_emit_diagnostic>"
    "-DFIXTURE_PRIMARY_DIR=${ODDYTWO_FIXTURE_DIR}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/check.cmake")
  set_tests_properties(fixture_rebuild_digest fixture_extent_listing PROPERTIES TIMEOUT 5)
  set(installed_consumer_collision_args)
  if(DEFINED ODDYTWO_COLLISION_FIXTURE_DIR)
    if(ODDYTWO_COLLISION_FIXTURE_DIR STREQUAL "")
      message(FATAL_ERROR "ODDYTWO_COLLISION_FIXTURE_DIR was configured but is empty")
    endif()
    target_compile_definitions(oddytwo_av_tests PRIVATE
      ODDYTWO_COLLISION_FIRMWARE_PATH="${ODDYTWO_COLLISION_FIXTURE_DIR}/collision-firmware.bin")
    list(APPEND installed_consumer_collision_args
      "-DODDYTWO_COLLISION_FIXTURE_DIR=${ODDYTWO_COLLISION_FIXTURE_DIR}")
  endif()
  add_test(NAME installed_consumer_smoke COMMAND "${CMAKE_COMMAND}"
    "-DFIXTURE_TEST_MODE=installed_consumer_smoke"
    "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
    "-DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}"
    "-DODDYTWO_HELLO_CARTRIDGE_PATH=${ODDYTWO_HELLO_CARTRIDGE_PATH}"
    "-DODDYTWO_JOYSTICK_CARTRIDGE_PATH=${ODDYTWO_JOYSTICK_CARTRIDGE_PATH}"
    "-DODDYTWO_JOYSTICK_FIRMWARE_PATH=${ODDYTWO_JOYSTICK_FIRMWARE_PATH}"
    ${installed_consumer_collision_args}
    -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/check.cmake")
  # The sanitized wrapper rebuilds the expanded Collision consumer before it runs;
  # 30s sat within ~0.2s of the observed ceiling, so leave headroom instead of flaking.
  set_tests_properties(installed_consumer_smoke PROPERTIES TIMEOUT 120)
endif()

if(ODDYTWO_SANITIZERS AND ODDYTWO_SANITIZER_STATUS STREQUAL "supported")
  foreach(target IN ITEMS
      oddytwo
      oddytwo_emit_diagnostic
      oddytwo_emit_docking_beacon
      oddytwo_docking_beacon_tests
      oddytwo_libretro
      oddytwo_libretro_test
      oddytwo_emit_stock_fixture
      oddytwo_libretro_stock_test_core
      oddytwo_libretro_stock_test
      oddytwo_tracer
      oddytwo_api_tests
      oddytwo_av_tests
      oddytwo_cpu_tests
      oddytwo_fixture
      oddytwo_emit_census_fixture
      oddytwo_census)
    if(TARGET "${target}")
      target_compile_options("${target}" PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
      if(NOT target STREQUAL "oddytwo")
        target_link_options("${target}" PRIVATE -fsanitize=address,undefined)
      endif()
    endif()
  endforeach()
endif()

install(TARGETS oddytwo EXPORT OddyTwoTargets
  ARCHIVE DESTINATION lib
  LIBRARY DESTINATION lib
  RUNTIME DESTINATION bin
)
install(FILES include/oddytwo/machine.h DESTINATION include/oddytwo)
install(EXPORT OddyTwoTargets
  FILE OddyTwoTargets.cmake
  NAMESPACE OddyTwo::
  DESTINATION lib/cmake/OddyTwo
)

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/OddyTwoConfig.cmake" [=[
include("${CMAKE_CURRENT_LIST_DIR}/OddyTwoTargets.cmake")
]=])
write_basic_package_version_file(
  "${CMAKE_CURRENT_BINARY_DIR}/OddyTwoConfigVersion.cmake"
  VERSION "${PROJECT_VERSION}"
  COMPATIBILITY SameMajorVersion
)
install(FILES
  "${CMAKE_CURRENT_BINARY_DIR}/OddyTwoConfig.cmake"
  "${CMAKE_CURRENT_BINARY_DIR}/OddyTwoConfigVersion.cmake"
  DESTINATION lib/cmake/OddyTwo
)
