cmake_minimum_required(VERSION 3.21)
project(OddyTwoInstalledConsumer LANGUAGES C)

include(CTest)
if(NOT DEFINED ODDYTWO_INSTALL_PREFIX OR ODDYTWO_INSTALL_PREFIX STREQUAL "")
  message(FATAL_ERROR "installed consumer requires ODDYTWO_INSTALL_PREFIX")
endif()
if(NOT DEFINED ODDYTWO_CONSUMER_BENCHMARK OR
   NOT ODDYTWO_CONSUMER_BENCHMARK MATCHES "^(timed|semantic)$")
  message(FATAL_ERROR "installed consumer requires ODDYTWO_CONSUMER_BENCHMARK=timed or semantic")
endif()
file(REAL_PATH "${ODDYTWO_INSTALL_PREFIX}" oddytwo_expected_prefix)
find_package(OddyTwo CONFIG REQUIRED PATHS "${oddytwo_expected_prefix}" NO_DEFAULT_PATH)

file(REAL_PATH "${OddyTwo_CONFIG}" oddytwo_loaded_config)
file(REAL_PATH "${oddytwo_expected_prefix}/lib/cmake/OddyTwo/OddyTwoConfig.cmake"
  oddytwo_expected_config)
if(NOT oddytwo_loaded_config STREQUAL oddytwo_expected_config)
  message(FATAL_ERROR "OddyTwo_CONFIG did not resolve from ODDYTWO_INSTALL_PREFIX")
endif()
if(NOT TARGET OddyTwo::oddytwo)
  message(FATAL_ERROR "relocated package did not provide OddyTwo::oddytwo")
endif()

get_target_property(oddytwo_includes OddyTwo::oddytwo INTERFACE_INCLUDE_DIRECTORIES)
if(NOT oddytwo_includes)
  message(FATAL_ERROR "installed target does not publish an include directory")
endif()
foreach(include_dir IN LISTS oddytwo_includes)
  if(NOT IS_ABSOLUTE "${include_dir}")
    message(FATAL_ERROR "installed target include directory is not an absolute imported path")
  endif()
  file(REAL_PATH "${include_dir}" include_real)
  cmake_path(IS_PREFIX oddytwo_expected_prefix "${include_real}" NORMALIZE include_is_relocated)
  if(NOT include_is_relocated)
    message(FATAL_ERROR "installed target include directory is outside the relocated prefix")
  endif()
endforeach()

get_target_property(oddytwo_imported_configs OddyTwo::oddytwo IMPORTED_CONFIGURATIONS)
set(oddytwo_imported_locations)
foreach(imported_config IN LISTS oddytwo_imported_configs)
  string(TOUPPER "${imported_config}" imported_config_upper)
  get_target_property(imported_location OddyTwo::oddytwo "IMPORTED_LOCATION_${imported_config_upper}")
  if(imported_location)
    list(APPEND oddytwo_imported_locations "${imported_location}")
  endif()
endforeach()
get_target_property(imported_location_noconfig OddyTwo::oddytwo IMPORTED_LOCATION)
if(imported_location_noconfig)
  list(APPEND oddytwo_imported_locations "${imported_location_noconfig}")
endif()
list(REMOVE_DUPLICATES oddytwo_imported_locations)
if(NOT oddytwo_imported_locations)
  message(FATAL_ERROR "installed target has no configuration-specific imported library location")
endif()
foreach(imported_location IN LISTS oddytwo_imported_locations)
  if(NOT IS_ABSOLUTE "${imported_location}" OR NOT EXISTS "${imported_location}")
    message(FATAL_ERROR "installed target imported library location is absent or non-absolute")
  endif()
  file(REAL_PATH "${imported_location}" imported_location_real)
  cmake_path(IS_PREFIX oddytwo_expected_prefix "${imported_location_real}" NORMALIZE library_is_relocated)
  if(NOT library_is_relocated)
    message(FATAL_ERROR "installed target imported library is outside the relocated prefix")
  endif()
endforeach()

if(NOT DEFINED ODDYTWO_SHIM_PATH OR ODDYTWO_SHIM_PATH STREQUAL "" OR
   NOT DEFINED ODDYTWO_CARTRIDGE_PATH OR ODDYTWO_CARTRIDGE_PATH STREQUAL "")
  message(FATAL_ERROR "installed consumer needs generated shim and cartridge paths")
endif()
if(DEFINED ODDYTWO_CHARACTER_CARTRIDGE_PATH OR DEFINED ODDYTWO_CHARACTER_TABLE_PATH)
  if(NOT DEFINED ODDYTWO_CHARACTER_CARTRIDGE_PATH OR
     ODDYTWO_CHARACTER_CARTRIDGE_PATH STREQUAL "" OR
     NOT DEFINED ODDYTWO_CHARACTER_TABLE_PATH OR
     ODDYTWO_CHARACTER_TABLE_PATH STREQUAL "")
    message(FATAL_ERROR
      "installed consumer character mode requires both character cartridge and table paths")
  endif()
  set(ODDYTWO_CHARACTER_INPUTS_CONFIGURED TRUE)
else()
  set(ODDYTWO_CHARACTER_INPUTS_CONFIGURED FALSE)
endif()

if(DEFINED ODDYTWO_HELLO_FIRMWARE_PATH OR
   DEFINED ODDYTWO_HELLO_CARTRIDGE_PATH OR
   DEFINED ODDYTWO_HELLO_GLYPHS_PATH)
  if(NOT DEFINED ODDYTWO_HELLO_FIRMWARE_PATH OR
     ODDYTWO_HELLO_FIRMWARE_PATH STREQUAL "" OR
     NOT DEFINED ODDYTWO_HELLO_CARTRIDGE_PATH OR
     ODDYTWO_HELLO_CARTRIDGE_PATH STREQUAL "" OR
     NOT DEFINED ODDYTWO_HELLO_GLYPHS_PATH OR
     ODDYTWO_HELLO_GLYPHS_PATH STREQUAL "")
    message(FATAL_ERROR
      "installed consumer Hello mode requires firmware, cartridge, and glyph paths")
  endif()
  set(ODDYTWO_HELLO_INPUTS_CONFIGURED TRUE)
else()
  set(ODDYTWO_HELLO_INPUTS_CONFIGURED FALSE)
endif()

if(DEFINED ODDYTWO_JOYSTICK_FIRMWARE_PATH OR
   DEFINED ODDYTWO_JOYSTICK_CARTRIDGE_PATH)
  if(NOT DEFINED ODDYTWO_JOYSTICK_FIRMWARE_PATH OR
     ODDYTWO_JOYSTICK_FIRMWARE_PATH STREQUAL "" OR
     NOT DEFINED ODDYTWO_JOYSTICK_CARTRIDGE_PATH OR
     ODDYTWO_JOYSTICK_CARTRIDGE_PATH STREQUAL "")
    message(FATAL_ERROR
      "installed consumer joystick mode requires firmware and cartridge paths")
  endif()
  set(ODDYTWO_JOYSTICK_INPUTS_CONFIGURED TRUE)
else()
  set(ODDYTWO_JOYSTICK_INPUTS_CONFIGURED FALSE)
endif()

if(DEFINED ODDYTWO_COLLISION_FIXTURE_DIR)
  if(ODDYTWO_COLLISION_FIXTURE_DIR STREQUAL "")
    message(FATAL_ERROR "installed consumer Collision fixture directory is empty")
  endif()
  foreach(collision_asset IN ITEMS
      collision-firmware.bin collision.rom collision-glyphs.bin)
    if(NOT EXISTS "${ODDYTWO_COLLISION_FIXTURE_DIR}/${collision_asset}" OR
       IS_DIRECTORY "${ODDYTWO_COLLISION_FIXTURE_DIR}/${collision_asset}")
      message(FATAL_ERROR "installed consumer Collision asset is missing: ${collision_asset}")
    endif()
  endforeach()
  set(ODDYTWO_COLLISION_INPUTS_CONFIGURED TRUE)
else()
  set(ODDYTWO_COLLISION_INPUTS_CONFIGURED FALSE)
endif()

if(NOT DEFINED ODDYTWO_STOCK_FIXTURE_DIR OR NOT IS_DIRECTORY "${ODDYTWO_STOCK_FIXTURE_DIR}")
  message(FATAL_ERROR "installed consumer requires synthetic stock fixture directory")
endif()
foreach(asset IN ITEMS o2rom.bin charset_i8244.bin stock-cartridge.bin trap-cartridge.bin)
  if(NOT EXISTS "${ODDYTWO_STOCK_FIXTURE_DIR}/${asset}")
    message(FATAL_ERROR "missing synthetic stock asset: ${asset}")
  endif()
endforeach()
foreach(asset IN ITEMS o2rom charset_i8244 stock-cartridge trap-cartridge)
  file(SHA256 "${ODDYTWO_STOCK_FIXTURE_DIR}/${asset}.bin" digest)
  string(REGEX REPLACE "(..)" "0x\\1," digest "${digest}")
  string(REPLACE "-" "_" name "${asset}")
  string(TOUPPER "${name}" name)
  string(APPEND digest_header "#define DIGEST_${name} {${digest}}\n")
endforeach()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/stock-digests.h" "${digest_header}")
add_executable(oddytwo_installed_consumer main.c)
target_include_directories(oddytwo_installed_consumer PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(oddytwo_installed_consumer PRIVATE OddyTwo::oddytwo)
set_target_properties(oddytwo_installed_consumer PROPERTIES
  C_STANDARD 17
  C_STANDARD_REQUIRED ON
  C_EXTENSIONS OFF
)
if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
  set(oddytwo_darwin_measurement 1)
else()
  set(oddytwo_darwin_measurement 0)
endif()
target_compile_definitions(oddytwo_installed_consumer PRIVATE
  "ODDYTWO_CONSUMER_DARWIN_MEASUREMENT=${oddytwo_darwin_measurement}"
  "ODDYTWO_CONSUMER_COMPILER_ID=\"${CMAKE_C_COMPILER_ID}\""
  "ODDYTWO_CONSUMER_COMPILER_VERSION=\"${CMAKE_C_COMPILER_VERSION}\""
  "ODDYTWO_CONSUMER_HOST_OS=\"${CMAKE_SYSTEM_NAME}\""
  "ODDYTWO_CONSUMER_HOST_ARCH=\"${CMAKE_SYSTEM_PROCESSOR}\""
)
if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
  target_compile_definitions(oddytwo_installed_consumer PRIVATE _DARWIN_C_SOURCE=1)
endif()
if(MSVC)
  target_compile_options(oddytwo_installed_consumer PRIVATE /W4 /WX)
else()
  target_compile_options(oddytwo_installed_consumer PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

if(BUILD_TESTING)
  add_test(NAME installed_consumer_save COMMAND oddytwo_installed_consumer --save "${ODDYTWO_STOCK_FIXTURE_DIR}")
  set_tests_properties(installed_consumer_save PROPERTIES TIMEOUT 10)
  add_test(NAME installed_consumer_smoke
    COMMAND oddytwo_installed_consumer
      "${ODDYTWO_SHIM_PATH}" "${ODDYTWO_CARTRIDGE_PATH}"
      "--benchmark=${ODDYTWO_CONSUMER_BENCHMARK}")
  set_tests_properties(installed_consumer_smoke PROPERTIES TIMEOUT 10)
  if(ODDYTWO_CHARACTER_INPUTS_CONFIGURED)
    add_test(NAME installed_consumer_character
      COMMAND oddytwo_installed_consumer
        --character
        "${ODDYTWO_SHIM_PATH}"
        "${ODDYTWO_CHARACTER_CARTRIDGE_PATH}"
        "${ODDYTWO_CHARACTER_TABLE_PATH}")
    set_tests_properties(installed_consumer_character PROPERTIES TIMEOUT 10)
  endif()
  if(ODDYTWO_HELLO_INPUTS_CONFIGURED)
    add_test(NAME installed_consumer_hello
      COMMAND oddytwo_installed_consumer
        --hello
        "${ODDYTWO_HELLO_FIRMWARE_PATH}"
        "${ODDYTWO_HELLO_CARTRIDGE_PATH}"
        "${ODDYTWO_HELLO_GLYPHS_PATH}")
    set_tests_properties(installed_consumer_hello PROPERTIES TIMEOUT 10)
  endif()
  if(ODDYTWO_JOYSTICK_INPUTS_CONFIGURED)
    add_test(NAME installed_consumer_joystick
      COMMAND oddytwo_installed_consumer
        --joystick
        "${ODDYTWO_JOYSTICK_FIRMWARE_PATH}"
        "${ODDYTWO_JOYSTICK_CARTRIDGE_PATH}")
    set_tests_properties(installed_consumer_joystick PROPERTIES TIMEOUT 10)
  endif()
  if(ODDYTWO_COLLISION_INPUTS_CONFIGURED)
    add_test(NAME installed_consumer_collision
      COMMAND oddytwo_installed_consumer
        --collision
        "${ODDYTWO_COLLISION_FIXTURE_DIR}/collision-firmware.bin"
        "${ODDYTWO_COLLISION_FIXTURE_DIR}/collision.rom"
        "${ODDYTWO_COLLISION_FIXTURE_DIR}/collision-glyphs.bin")
    set_tests_properties(installed_consumer_collision PROPERTIES TIMEOUT 30)
  endif()
endif()
