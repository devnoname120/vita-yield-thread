cmake_minimum_required(VERSION 3.16)
if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "Vita toolchain")
endif()
project(VitaYieldDiagnostic C)
include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)

add_executable(vita-yield-diagnostic module.c yield_builder.c yield_profiles.c)
set_target_properties(vita-yield-diagnostic PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
target_compile_definitions(vita-yield-diagnostic PRIVATE __VITA_KERNEL__)
target_compile_options(vita-yield-diagnostic PRIVATE
  -O2 -Wall -Wextra -Werror -mcpu=cortex-a9 -mthumb -mgeneral-regs-only
  -ffreestanding -fno-builtin -fno-stack-protector
  -fno-unwind-tables -fno-asynchronous-unwind-tables -ffunction-sections -fdata-sections)
target_link_options(vita-yield-diagnostic PRIVATE -nostdlib -Wl,--gc-sections
  -Wl,--undefined=module_start -Wl,--undefined=module_stop
  -Wl,--undefined=ksceVitaYieldDiagnosticStatus -Wl,--undefined=ksceVitaYieldDiagnosticProfile
  -Wl,--undefined=ksceKernelYieldThread)
target_link_libraries(vita-yield-diagnostic
  SceModulemgrForKernel_stub SceModulemgrForDriver_stub
  SceSysclibForDriver_stub SceDebugForDriver_stub gcc)
vita_create_self(vita-yield-diagnostic.skprx vita-yield-diagnostic
  CONFIG ${CMAKE_CURRENT_SOURCE_DIR}/diagnostic.yml)
vita_create_stubs(vita-yield-diagnostic-stubs vita-yield-diagnostic
  ${CMAKE_CURRENT_SOURCE_DIR}/diagnostic.yml KERNEL)
