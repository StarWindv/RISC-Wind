if(NOT DEFINED CLANG OR NOT DEFINED WINDLLC OR NOT DEFINED WINDASM OR NOT DEFINED RUNNER OR NOT DEFINED SOURCE OR NOT DEFINED WORKDIR)
    message(FATAL_ERROR "missing compiler test parameters")
endif()

set(LL_FILE "${WORKDIR}/compiler_test.ll")
set(ASM_FILE "${WORKDIR}/compiler_test.s")
set(IMAGE_FILE "${WORKDIR}/compiler_test.img")

set(CLANG_ARGS
    --target=riscv64-unknown-elf
    -ffreestanding
    -fno-builtin
    -fno-stack-protector
    -O2
    -S
    -emit-llvm
)
if(DEFINED CLANG_RESOURCE_DIR AND NOT CLANG_RESOURCE_DIR STREQUAL "")
    list(APPEND CLANG_ARGS -resource-dir "${CLANG_RESOURCE_DIR}")
endif()
list(APPEND CLANG_ARGS "${SOURCE}" -o "${LL_FILE}")

execute_process(
    COMMAND "${CLANG}" ${CLANG_ARGS}
    WORKING_DIRECTORY "${WORKDIR}"
    RESULT_VARIABLE RESULT
    OUTPUT_VARIABLE OUT
    ERROR_VARIABLE ERR
)
if(NOT RESULT EQUAL 0)
    message(FATAL_ERROR "clang failed (${RESULT}):\n${OUT}\n${ERR}")
endif()

execute_process(
    COMMAND "${WINDLLC}" "${LL_FILE}" -o "${ASM_FILE}" --start entry
    WORKING_DIRECTORY "${WORKDIR}"
    RESULT_VARIABLE RESULT
    OUTPUT_VARIABLE OUT
    ERROR_VARIABLE ERR
)
if(NOT RESULT EQUAL 0)
    message(FATAL_ERROR "windllc failed (${RESULT}):\n${OUT}\n${ERR}")
endif()

execute_process(
    COMMAND "${WINDASM}" "${ASM_FILE}" -o "${IMAGE_FILE}" -e _start
    WORKING_DIRECTORY "${WORKDIR}"
    RESULT_VARIABLE RESULT
    OUTPUT_VARIABLE OUT
    ERROR_VARIABLE ERR
)
if(NOT RESULT EQUAL 0)
    message(FATAL_ERROR "windasm failed (${RESULT}):\n${OUT}\n${ERR}")
endif()

execute_process(
    COMMAND "${RUNNER}" "${IMAGE_FILE}"
    WORKING_DIRECTORY "${SOURCEDIR}"
    RESULT_VARIABLE RESULT
    OUTPUT_VARIABLE OUT
    ERROR_VARIABLE ERR
)
message(STATUS "${OUT}${ERR}")
if(NOT RESULT EQUAL 0)
    message(FATAL_ERROR "compiler test runner failed (${RESULT})")
endif()
