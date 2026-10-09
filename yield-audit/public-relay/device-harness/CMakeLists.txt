cmake_minimum_required(VERSION 3.16)
if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "Vita toolchain")
endif()
project(VitaYieldRelayDeviceTest C)
include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/../vita_yield_relay.c" VYR_RELAY_SOURCE_SHA256)
set(VYR_HARNESS_SOURCE_FILES
  CMakeLists.txt
  main.c
  vita_tests.c
  vita_tests.h
  device_report.c
  device_report.h
  harness_core.c
  harness_core.h
  ../vita_yield_relay.c
  ../vita_yield_relay.h
)
set(VYR_HARNESS_SOURCE_MATERIAL "")
foreach(source IN LISTS VYR_HARNESS_SOURCE_FILES)
  file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/${source}" source_hash)
  string(APPEND VYR_HARNESS_SOURCE_MATERIAL "${source_hash}|")
endforeach()
string(SHA256 VYR_HARNESS_SOURCE_SHA256 "${VYR_HARNESS_SOURCE_MATERIAL}")

add_executable(vita-yield-relay-device-test
  main.c
  vita_tests.c
  device_report.c
  harness_core.c
  ../vita_yield_relay.c
)
target_include_directories(vita-yield-relay-device-test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/..
)
target_compile_definitions(vita-yield-relay-device-test PRIVATE
  VYR_RELAY_SOURCE_SHA256="${VYR_RELAY_SOURCE_SHA256}"
  VYR_HARNESS_SOURCE_SHA256="${VYR_HARNESS_SOURCE_SHA256}"
)
target_compile_options(vita-yield-relay-device-test PRIVATE
  -O2
  -Wall
  -Wextra
  -Werror
)
target_link_options(vita-yield-relay-device-test PRIVATE
  -Wl,--defsym=__sce_headroom=1
)
target_link_libraries(vita-yield-relay-device-test PRIVATE
  SceLibKernel_stub
  SceKernelThreadMgr_stub
  SceIofilemgr_stub
)

vita_create_self(vita-yield-relay-device-test.self
  vita-yield-relay-device-test UNSAFE)
vita_create_vpk(vita-yield-relay-device-test.vpk VYRL00001
  vita-yield-relay-device-test.self
  VERSION 01.00
  NAME "Vita Yield Relay Test")
