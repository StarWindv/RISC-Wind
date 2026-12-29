# SPDX-License-Identifier: Apache-2.0
# Modified for POSIX/macOS host support (2026); see NOTICE.
cmake_minimum_required(VERSION 4.4)
project(CPUEmulator C)

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(LLVM_ROOT "" CACHE PATH "LLVM 18 installation prefix (optional)")
option(WIND_ENABLE_JIT "Enable optional x86-64 copy-patch JIT backend for the emulator" OFF)
set(WIND_PGO_PROFILE "" CACHE FILEPATH "PGO profile path for Clang (.profdata) or GCC (.gcda directory)")
if(WIND_PGO_PROFILE)
    if(CMAKE_C_COMPILER_ID MATCHES "Clang")
        add_compile_options(-fprofile-instr-use=${WIND_PGO_PROFILE})
    elseif(CMAKE_C_COMPILER_ID STREQUAL "GNU")
        add_compile_options(-fprofile-use=${WIND_PGO_PROFILE} -fprofile-correction -Wno-missing-profile)
    else()
        message(WARNING "WIND_PGO_PROFILE is set but PGO is only implemented for Clang/GCC")
    endif()
endif()

if(CMAKE_C_COMPILER_ID MATCHES "Clang" OR CMAKE_C_COMPILER_ID STREQUAL "GNU")
    add_compile_options(-Wall -Wextra -Wpedantic)
    if(CMAKE_C_COMPILER_ID MATCHES "Clang")
        add_compile_options(-Wno-gnu-binary-literal)
        set(LLVM_RESOURCE_DIR "" CACHE PATH "Clang resource directory (optional; auto-derived from LLVM_ROOT on non-Apple Clang)")
        if(NOT LLVM_RESOURCE_DIR AND LLVM_ROOT AND NOT APPLE)
            file(GLOB _WIND_CLANG_RESOURCE_DIRS LIST_DIRECTORIES true "${LLVM_ROOT}/lib/clang/*")
            if(_WIND_CLANG_RESOURCE_DIRS)
                list(SORT _WIND_CLANG_RESOURCE_DIRS)
                list(GET _WIND_CLANG_RESOURCE_DIRS -1 LLVM_RESOURCE_DIR)
            endif()
        endif()
        if(LLVM_RESOURCE_DIR)
            add_compile_options(-resource-dir "${LLVM_RESOURCE_DIR}")
        endif()
    endif()
endif()

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

find_package(Threads REQUIRED)

if(UNIX AND NOT WIN32)
    add_compile_definitions(_POSIX_C_SOURCE=200809L)
    if(APPLE)
        add_compile_definitions(_DARWIN_C_SOURCE)
    endif()
endif()

add_library(devices STATIC
    Devices/mmio.c
    Devices/terminal.c
    Devices/clock.c
    Devices/rtc.c
    Devices/interrupt_controller.c
    Devices/NIC/nic.c
    Devices/NIC/nic_tx.c
    Devices/NIC/nic_rx.c
    Devices/NIC/nic_proto.c
)
target_link_libraries(devices PUBLIC Threads::Threads)

add_library(nic_backends STATIC
    Devices/NIC/nic_backend.c
    Devices/NIC/nic_backend_loopback.c
    Devices/NIC/nic_backend_vnet.c
    Devices/NIC/nic_nat.c
    Devices/NIC/nic_nat_util.c
    Devices/NIC/nic_nat_udp.c
    Devices/NIC/nic_nat_tcp.c
    Devices/NIC/nic_nat_icmp.c
)
if(WIN32)
    target_link_libraries(nic_backends PUBLIC devices ws2_32 iphlpapi)
else()
    target_link_libraries(nic_backends PUBLIC devices Threads::Threads)
endif()

add_library(image_support STATIC
    Image/image_file.c
)

add_library(storage_ssd STATIC
    SSD/ssd.c
)

add_library(ext2_core STATIC
    Firmware/FileSystem/ext2_cache.c
    Firmware/FileSystem/ext2_super.c
    Firmware/FileSystem/ext2_inode.c
    Firmware/FileSystem/ext2_file.c
    Firmware/FileSystem/ext2_dir.c
    Firmware/FileSystem/ext2_format.c
    Firmware/FileSystem/ext2_resize.c
    Firmware/FileSystem/ext2_check.c
)

add_library(cpu_core STATIC
    CPU/cpu.c
    CPU/cpu_memory.c
    CPU/cpu_execute.c
    CPU/cpu_system.c
    CPU/mmu.c
    CPU/mmu_io.c
    CPU/boot.c
)
target_link_libraries(cpu_core PUBLIC devices image_support)

if(WIND_ENABLE_JIT)
    if(NOT WIN32 OR NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
        message(FATAL_ERROR "WIND_ENABLE_JIT currently supports Windows x86-64 hosts only")
    endif()
    enable_language(ASM)
    add_library(cpu_jit STATIC
        CPU/jit/wind_jit.c
        CPU/jit/wind_jit_emit.c
        CPU/jit/wind_jit_translate.c
        CPU/jit/x64_templates.S
    )
    target_include_directories(cpu_jit PUBLIC CPU)
    target_link_libraries(cpu_jit PRIVATE cpu_core)
    add_executable(jit_test CPU/jit/jit_test.c)
    target_link_libraries(jit_test PRIVATE cpu_jit cpu_core)
    add_test(NAME jit_test COMMAND jit_test WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endif()

add_library(keyboard_controller STATIC
    Devices/keyboard_controller.c
    Devices/host_keyboard.c
)
target_link_libraries(keyboard_controller PUBLIC cpu_core)

add_library(assembler_core STATIC
    Assembler/source.c
    Assembler/source_util.c
    Assembler/assembler.c
    Assembler/assembler_codegen.c
    Assembler/assembler_parser.c
    Assembler/assembler_directives.c
    Assembler/assembler_system.c
    Assembler/assembler_object.c
)

add_executable(windasm Assembler/main.c)
target_link_libraries(windasm PRIVATE assembler_core)

add_library(linker_core STATIC
    Linker/linker.c
    Linker/linker_archive.c
    Linker/linker_script.c
)
target_include_directories(linker_core PUBLIC Linker)

add_executable(windld Linker/windld.c)
target_link_libraries(windld PRIVATE linker_core)

add_executable(linker_test Linker/linker_test.c)
target_link_libraries(linker_test PRIVATE linker_core assembler_core cpu_core)
add_test(NAME linker_test COMMAND linker_test WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(ext2_test Firmware/FileSystem/ext2_test.c)
target_link_libraries(ext2_test PRIVATE ext2_core)
add_test(NAME ext2_test COMMAND ext2_test WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(wdos_mkimage Examples/wdos/tools/wdos_mkimage.c Examples/wdos/tools/wdos_host.c)
target_link_libraries(wdos_mkimage PRIVATE ext2_core)
add_executable(wdos_put Examples/wdos/tools/wdos_put.c Examples/wdos/tools/wdos_host.c)
target_link_libraries(wdos_put PRIVATE ext2_core)
add_executable(wdos_get Examples/wdos/tools/wdos_get.c Examples/wdos/tools/wdos_host.c)
target_link_libraries(wdos_get PRIVATE ext2_core)
add_executable(wdos_resize Examples/wdos/tools/wdos_resize.c Examples/wdos/tools/wdos_host.c)
target_link_libraries(wdos_resize PRIVATE ext2_core)

add_executable(macro_test Lib/macro_test.c)
target_link_libraries(macro_test PRIVATE assembler_core cpu_core)
add_test(NAME macro_test COMMAND macro_test WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(io_test Lib/io_test.c)
target_link_libraries(io_test PRIVATE assembler_core cpu_core)
add_test(NAME io_test COMMAND io_test WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(emulator CPU/main.c)
target_link_libraries(emulator PRIVATE cpu_core storage_ssd keyboard_controller nic_backends)
if(WIND_ENABLE_JIT)
    target_compile_definitions(emulator PRIVATE WIND_ENABLE_JIT=1)
    target_link_libraries(emulator PRIVATE cpu_jit)
endif()

enable_testing()
file(MAKE_DIRECTORY "${CMAKE_SOURCE_DIR}/.temp")

add_executable(ssd_test SSD/ssd_test.c)
target_link_libraries(ssd_test PRIVATE storage_ssd)
add_test(NAME ssd_test COMMAND ssd_test .temp/ssd_test_image.bin WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(device_test Devices/device_test.c)
target_link_libraries(device_test PRIVATE cpu_core)
add_test(NAME device_test COMMAND device_test WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(rtc_test Devices/rtc_test.c)
target_link_libraries(rtc_test PRIVATE cpu_core)
add_test(NAME rtc_test COMMAND rtc_test WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(nic_test Devices/NIC/nic_test.c)
target_link_libraries(nic_test PRIVATE cpu_core nic_backends)
add_test(NAME nic_test COMMAND nic_test WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(nic_nat_test Devices/NIC/nic_nat_test.c Devices/NIC/nic_nat_tcp_test.c)
target_link_libraries(nic_nat_test PRIVATE cpu_core nic_backends)
add_test(NAME nic_nat_test COMMAND nic_nat_test WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(rtc_time_test Firmware/RTC/rtc_time_test.c Firmware/RTC/rtc_time.c)
add_test(NAME rtc_time_test COMMAND rtc_time_test WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(cpu_test CPU/cpu_test.c)
target_link_libraries(cpu_test PRIVATE cpu_core)
add_test(NAME cpu_test COMMAND cpu_test WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(cpu_ssd_test CPU/cpu_ssd_test.c)
target_link_libraries(cpu_ssd_test PRIVATE cpu_core storage_ssd)
add_test(NAME cpu_ssd_test COMMAND cpu_ssd_test .temp/cpu_ssd_test_image.bin WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(boot_test CPU/boot_test.c)
target_link_libraries(boot_test PRIVATE cpu_core)
add_test(NAME boot_test COMMAND boot_test WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(mmu_test CPU/mmu_test.c)
target_link_libraries(mmu_test PRIVATE cpu_core)
add_test(NAME mmu_test COMMAND mmu_test WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(system_test CPU/system_test.c)
target_link_libraries(system_test PRIVATE cpu_core)
add_test(NAME system_test COMMAND system_test WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(assembler_test Assembler/assembler_test.c)
target_link_libraries(assembler_test PRIVATE assembler_core cpu_core)
add_test(NAME assembler_test COMMAND assembler_test WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(bootloader_test Firmware/BootLoader/bootloader_test.c)
target_link_libraries(bootloader_test PRIVATE assembler_core cpu_core storage_ssd)
add_test(NAME bootloader_test COMMAND bootloader_test WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(keyboard_controller_test Firmware/Keyboard/keyboard_controller_test.c)
target_link_libraries(keyboard_controller_test PRIVATE assembler_core keyboard_controller)
add_test(NAME keyboard_controller_test COMMAND keyboard_controller_test WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_executable(kbd_test Firmware/Keyboard/kbd_test.c)
target_link_libraries(kbd_test PRIVATE assembler_core keyboard_controller)
add_test(NAME kbd_test COMMAND kbd_test WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

set(_WIND_LLVM_HINTS)
if(LLVM_ROOT)
    list(APPEND _WIND_LLVM_HINTS "${LLVM_ROOT}")
endif()
if(DEFINED ENV{LLVM_HOME})
    list(APPEND _WIND_LLVM_HINTS "$ENV{LLVM_HOME}")
endif()
if(DEFINED ENV{LLVM_ROOT})
    list(APPEND _WIND_LLVM_HINTS "$ENV{LLVM_ROOT}")
endif()
find_path(LLVM_C_INCLUDE_DIR NAMES llvm-c/Core.h
    HINTS ${_WIND_LLVM_HINTS} PATH_SUFFIXES include)
find_library(LLVM_C_LIBRARY NAMES LLVM-C LLVM-C.lib LLVM LLVM.lib
    HINTS ${_WIND_LLVM_HINTS} PATH_SUFFIXES lib lib64 bin)
find_program(LLVM_C_DLL NAMES LLVM-C.dll
    HINTS ${_WIND_LLVM_HINTS} PATH_SUFFIXES bin)
find_program(WIND_CLANG NAMES clang clang.exe
    HINTS ${_WIND_LLVM_HINTS} PATH_SUFFIXES bin)
set(_WIND_LLVM_WINDLLC_DEFAULT "${CMAKE_SOURCE_DIR}/Compiler/llvm/build/windllc-llvm${CMAKE_EXECUTABLE_SUFFIX}")
if(NOT EXISTS "${_WIND_LLVM_WINDLLC_DEFAULT}" AND WIN32 AND EXISTS "${CMAKE_SOURCE_DIR}/Compiler/llvm/build/windllc-llvm.exe")
    set(_WIND_LLVM_WINDLLC_DEFAULT "${CMAKE_SOURCE_DIR}/Compiler/llvm/build/windllc-llvm.exe")
endif()
set(WIND_LLVM_WINDLLC "${_WIND_LLVM_WINDLLC_DEFAULT}" CACHE FILEPATH "Out-of-tree LLVM Wind target driver")
if(EXISTS "${LLVM_C_INCLUDE_DIR}/llvm-c/Core.h" AND EXISTS "${LLVM_C_LIBRARY}")
    add_executable(windllc
        Compiler/windllc.c
        Compiler/windllc_codegen.c
        Compiler/windllc_emit.c
        Compiler/windllc_call.c
    )
    target_include_directories(windllc PRIVATE "${LLVM_C_INCLUDE_DIR}")
    target_link_libraries(windllc PRIVATE "${LLVM_C_LIBRARY}")
    if(UNIX AND NOT WIN32)
        target_link_libraries(windllc PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
    endif()
    if(EXISTS "${LLVM_C_DLL}")
        add_custom_command(TARGET windllc POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${LLVM_C_DLL}" "$<TARGET_FILE_DIR:windllc>"
        )
    endif()
    add_executable(compiler_test_runner Compiler/compiler_test.c)
    target_link_libraries(compiler_test_runner PRIVATE cpu_core)
    if(WIND_CLANG)
        add_test(NAME compiler_test COMMAND "${CMAKE_COMMAND}"
            "-DCLANG=${WIND_CLANG}"
            "-DCLANG_RESOURCE_DIR=${LLVM_RESOURCE_DIR}"
            "-DWINDLLC=$<TARGET_FILE:windllc>"
            "-DWINDASM=$<TARGET_FILE:windasm>"
            "-DRUNNER=$<TARGET_FILE:compiler_test_runner>"
            "-DSOURCE=${CMAKE_SOURCE_DIR}/Compiler/test_program.c"
            "-DWORKDIR=${CMAKE_SOURCE_DIR}/.temp"
            "-DSOURCEDIR=${CMAKE_SOURCE_DIR}"
            -P "${CMAKE_SOURCE_DIR}/Compiler/run_compiler_test.cmake"
        )
        if(EXISTS "${WIND_LLVM_WINDLLC}")
            file(MAKE_DIRECTORY "${CMAKE_SOURCE_DIR}/.temp/llvm")
            add_test(NAME compiler_llvm_test COMMAND "${CMAKE_COMMAND}"
                "-DCLANG=${WIND_CLANG}"
                "-DCLANG_RESOURCE_DIR=${LLVM_RESOURCE_DIR}"
                "-DWINDLLC=${WIND_LLVM_WINDLLC}"
                "-DWINDASM=$<TARGET_FILE:windasm>"
                "-DRUNNER=$<TARGET_FILE:compiler_test_runner>"
                "-DSOURCE=${CMAKE_SOURCE_DIR}/Compiler/test_program.c"
                "-DWORKDIR=${CMAKE_SOURCE_DIR}/.temp/llvm"
                "-DSOURCEDIR=${CMAKE_SOURCE_DIR}"
                -P "${CMAKE_SOURCE_DIR}/Compiler/run_compiler_test.cmake"
            )
            find_program(WDOS_PYTHON NAMES python python3)
            if(WDOS_PYTHON)
                file(MAKE_DIRECTORY "${CMAKE_SOURCE_DIR}/.temp/wdos_test")
                add_test(NAME wdos_test COMMAND "${CMAKE_COMMAND}"
                    "-DPYTHON=${WDOS_PYTHON}"
                    "-DCLANG=${WIND_CLANG}"
                    "-DCLANG_RESOURCE_DIR=${LLVM_RESOURCE_DIR}"
                    "-DWINDLLC=${WIND_LLVM_WINDLLC}"
                    "-DWINDASM=$<TARGET_FILE:windasm>"
                    "-DWINDLD=$<TARGET_FILE:windld>"
                    "-DWDOS_MKIMAGE=$<TARGET_FILE:wdos_mkimage>"
                    "-DWDOS_PUT=$<TARGET_FILE:wdos_put>"
                    "-DEMULATOR=$<TARGET_FILE:emulator>"
                    "-DSOURCEDIR=${CMAKE_SOURCE_DIR}"
                    "-DWORKDIR=${CMAKE_SOURCE_DIR}/.temp/wdos_test"
                    -P "${CMAKE_SOURCE_DIR}/Examples/wdos/tests/wdos_test.cmake"
                )
            else()
                message(STATUS "python not found; skipping wdos integration test")
            endif()
        endif()
    else()
        message(STATUS "clang not found; skipping compiler integration tests (set -DWIND_CLANG=...)")
    endif()
else()
    message(STATUS "LLVM C API not found; skipping windllc target (set -DLLVM_ROOT=... or LLVM_C_INCLUDE_DIR/LLVM_C_LIBRARY)")
endif()

find_program(WIND_GUEST_PYTHON NAMES python python3)
if(WIND_GUEST_PYTHON AND WIND_CLANG AND EXISTS "${WIND_LLVM_WINDLLC}")
    add_test(NAME rtc_demo_test COMMAND "${WIND_GUEST_PYTHON}"
        "${CMAKE_SOURCE_DIR}/Firmware/RTC/run_rtc_demo_test.py"
        --root "${CMAKE_SOURCE_DIR}"
        --clang "${WIND_CLANG}"
        --windllc "${WIND_LLVM_WINDLLC}"
        --windasm "$<TARGET_FILE:windasm>"
        --windld "$<TARGET_FILE:windld>"
        --emulator "$<TARGET_FILE:emulator>"
    )
    add_test(NAME network_demo_test COMMAND "${WIND_GUEST_PYTHON}"
        "${CMAKE_SOURCE_DIR}/Firmware/Network/run_network_test.py"
        --root "${CMAKE_SOURCE_DIR}"
        --clang "${WIND_CLANG}"
        --windllc "${WIND_LLVM_WINDLLC}"
        --windasm "$<TARGET_FILE:windasm>"
        --windld "$<TARGET_FILE:windld>"
        --emulator "$<TARGET_FILE:emulator>"
    )
    add_test(NAME wdos_network_test COMMAND "${WIND_GUEST_PYTHON}"
        "${CMAKE_SOURCE_DIR}/Examples/wdos/tests/run_wdos_network_test.py"
        --root "${CMAKE_SOURCE_DIR}"
        --clang "${WIND_CLANG}"
        --windllc "${WIND_LLVM_WINDLLC}"
        --windasm "$<TARGET_FILE:windasm>"
        --windld "$<TARGET_FILE:windld>"
        --emulator "$<TARGET_FILE:emulator>"
        --wdos-mkimage "$<TARGET_FILE:wdos_mkimage>"
        --wdos-put "$<TARGET_FILE:wdos_put>"
    )
    if(EXISTS "${CMAKE_SOURCE_DIR}/.repos/picolibc")
        add_test(NAME wdos_fs_api_test COMMAND "${WIND_GUEST_PYTHON}"
            "${CMAKE_SOURCE_DIR}/Examples/wdos/tests/run_wdos_fs_api_test.py"
            --root "${CMAKE_SOURCE_DIR}"
            --clang "${WIND_CLANG}"
            --clang-resource-dir "${LLVM_RESOURCE_DIR}"
            --windllc "${WIND_LLVM_WINDLLC}"
            --windasm "$<TARGET_FILE:windasm>"
            --windld "$<TARGET_FILE:windld>"
            --emulator "$<TARGET_FILE:emulator>"
            --wdos-mkimage "$<TARGET_FILE:wdos_mkimage>"
            --wdos-put "$<TARGET_FILE:wdos_put>"
        )
    endif()
    add_test(NAME wdos_build_config_test COMMAND "${WIND_GUEST_PYTHON}"
        "${CMAKE_SOURCE_DIR}/Examples/wdos/tests/run_wdos_build_config_test.py"
        --root "${CMAKE_SOURCE_DIR}"
        --clang "${WIND_CLANG}"
        --windllc "${WIND_LLVM_WINDLLC}"
        --windasm "$<TARGET_FILE:windasm>"
        --windld "$<TARGET_FILE:windld>"
        --wdos-mkimage "$<TARGET_FILE:wdos_mkimage>"
        --wdos-get "$<TARGET_FILE:wdos_get>"
    )
    add_test(NAME picolibc_network_test COMMAND "${WIND_GUEST_PYTHON}"
        "${CMAKE_SOURCE_DIR}/Firmware/Network/run_picolibc_network_test.py"
        --root "${CMAKE_SOURCE_DIR}"
        --clang "${WIND_CLANG}"
        --clang-resource-dir "${LLVM_RESOURCE_DIR}"
        --windllc "${WIND_LLVM_WINDLLC}"
        --windasm "$<TARGET_FILE:windasm>"
        --windld "$<TARGET_FILE:windld>"
        --emulator "$<TARGET_FILE:emulator>"
        --wdos-mkimage "$<TARGET_FILE:wdos_mkimage>"
    )
    if(EXISTS "${CMAKE_SOURCE_DIR}/.repos/lua/onelua.c")
        add_test(NAME wdos_lua_socket_test COMMAND "${WIND_GUEST_PYTHON}"
            "${CMAKE_SOURCE_DIR}/Examples/wdos/tests/run_wdos_lua_socket_test.py"
            --root "${CMAKE_SOURCE_DIR}"
            --clang "${WIND_CLANG}"
            --clang-resource-dir "${LLVM_RESOURCE_DIR}"
            --windllc "${WIND_LLVM_WINDLLC}"
            --windasm "$<TARGET_FILE:windasm>"
            --windld "$<TARGET_FILE:windld>"
            --emulator "$<TARGET_FILE:emulator>"
            --wdos-mkimage "$<TARGET_FILE:wdos_mkimage>"
            --wdos-put "$<TARGET_FILE:wdos_put>"
        )
    endif()
else()
    message(STATUS "skipping guest firmware integration tests (need python, clang and windllc-llvm)")
endif()
