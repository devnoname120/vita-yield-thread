cmake_minimum_required(VERSION 3.16)
if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "Vita toolchain")
endif()
project(VitaYieldThreadPlugin C)
include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)

set(VYR_PLUGIN_SOURCE_FILES
  CMakeLists.txt
  main.c
  delay_hook_policy.c
  delay_hook_policy.h
  vita_yield_thread_plugin.h
  vita-yield-thread.yml
  ../vita_yield_thread.c
  ../vita_yield_thread.h
  ../vita_yield_relay.c
  ../vita_yield_relay.h
  ../vita_yield_relay_internal.h
)
set(VYR_PLUGIN_SOURCE_MATERIAL "")
foreach(source IN LISTS VYR_PLUGIN_SOURCE_FILES)
  file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/${source}" source_hash)
  string(APPEND VYR_PLUGIN_SOURCE_MATERIAL "${source_hash}|")
endforeach()
string(SHA256 VYR_PLUGIN_SOURCE_SHA256 "${VYR_PLUGIN_SOURCE_MATERIAL}")

add_executable(vita-yield-thread
  main.c
  delay_hook_policy.c
  ../vita_yield_thread.c
  ../vita_yield_relay.c
)
set_target_properties(vita-yield-thread PROPERTIES
  C_STANDARD 11
  C_STANDARD_REQUIRED ON
  C_EXTENSIONS OFF
  LINK_FLAGS "-nostdlib"
)
target_include_directories(vita-yield-thread PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/..
)
target_compile_options(vita-yield-thread PRIVATE
  -O2
  -Wall
  -Wextra
  -Werror
)
target_compile_definitions(vita-yield-thread PRIVATE
  VYR_PLUGIN_SOURCE_SHA256="${VYR_PLUGIN_SOURCE_SHA256}"
  VYR_RELAY_POOL_CAPACITY=64
)
target_link_libraries(vita-yield-thread PRIVATE
  taihen_stub
  SceLibKernel_stub
  SceKernelThreadMgr_stub
  gcc
)

vita_create_self(vita-yield-thread.suprx vita-yield-thread
  CONFIG ${CMAKE_CURRENT_SOURCE_DIR}/vita-yield-thread.yml)
vita_create_stubs(vita-yield-thread-stubs vita-yield-thread
  ${CMAKE_CURRENT_SOURCE_DIR}/vita-yield-thread.yml)
