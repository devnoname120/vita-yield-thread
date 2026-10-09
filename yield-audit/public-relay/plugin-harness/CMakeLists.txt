cmake_minimum_required(VERSION 3.16)
if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "Vita toolchain")
endif()
project(VitaYieldPluginTest C)
include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

if(NOT DEFINED VYRP_PLUGIN_STUB_DIR)
  message(FATAL_ERROR "VYRP_PLUGIN_STUB_DIR must name the matching plugin build directory")
endif()
if(NOT EXISTS "${VYRP_PLUGIN_STUB_DIR}/libvita_yield_thread_stub_weak.a")
  message(FATAL_ERROR "missing weak plugin import stub: ${VYRP_PLUGIN_STUB_DIR}/libvita_yield_thread_stub_weak.a")
endif()
string(LENGTH "${VYRP_EXPECTED_PLUGIN_SOURCE_SHA256}" VYRP_PLUGIN_IDENTITY_LENGTH)
if(NOT DEFINED VYRP_EXPECTED_PLUGIN_SOURCE_SHA256 OR
   NOT VYRP_PLUGIN_IDENTITY_LENGTH EQUAL 64 OR
   NOT VYRP_EXPECTED_PLUGIN_SOURCE_SHA256 MATCHES "^[0-9a-f]+$")
  message(FATAL_ERROR "VYRP_EXPECTED_PLUGIN_SOURCE_SHA256 must be a lowercase SHA-256")
endif()

set(VYRP_HARNESS_SOURCE_FILES
  CMakeLists.txt
  main.c
  plugin_tests.c
  plugin_tests.h
  plugin_report.c
  plugin_report.h
  ../device-harness/harness_core.c
  ../device-harness/harness_core.h
  ../plugin/vita_yield_thread_plugin.h
)
set(VYRP_HARNESS_SOURCE_MATERIAL "")
foreach(source IN LISTS VYRP_HARNESS_SOURCE_FILES)
  file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/${source}" source_hash)
  string(APPEND VYRP_HARNESS_SOURCE_MATERIAL "${source_hash}|")
endforeach()
string(SHA256 VYRP_HARNESS_SOURCE_SHA256 "${VYRP_HARNESS_SOURCE_MATERIAL}")

add_executable(vita-yield-plugin-test
  main.c
  plugin_tests.c
  plugin_report.c
  ../device-harness/harness_core.c
)
target_include_directories(vita-yield-plugin-test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/../device-harness
  ${CMAKE_CURRENT_SOURCE_DIR}/../plugin
)
target_compile_definitions(vita-yield-plugin-test PRIVATE
  VYRP_EXPECTED_PLUGIN_SOURCE_SHA256="${VYRP_EXPECTED_PLUGIN_SOURCE_SHA256}"
  VYRP_HARNESS_SOURCE_SHA256="${VYRP_HARNESS_SOURCE_SHA256}"
)
target_compile_options(vita-yield-plugin-test PRIVATE
  -O2
  -Wall
  -Wextra
  -Werror
)
target_link_options(vita-yield-plugin-test PRIVATE
  -Wl,--defsym=__sce_headroom=1
)
target_link_libraries(vita-yield-plugin-test PRIVATE
  "${VYRP_PLUGIN_STUB_DIR}/libvita_yield_thread_stub_weak.a"
  SceLibKernel_stub
  SceKernelThreadMgr_stub
  SceIofilemgr_stub
)

vita_create_self(vita-yield-plugin-test.self vita-yield-plugin-test UNSAFE)
vita_create_vpk(vita-yield-plugin-test.vpk VYRP00001
  vita-yield-plugin-test.self
  VERSION 01.00
  NAME "Vita Yield Plugin Test")
