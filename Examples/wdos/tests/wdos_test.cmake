if(NOT DEFINED PYTHON OR NOT DEFINED CLANG OR NOT DEFINED WINDLLC OR NOT DEFINED WINDASM
    OR NOT DEFINED WINDLD OR NOT DEFINED WDOS_MKIMAGE OR NOT DEFINED WDOS_PUT
    OR NOT DEFINED EMULATOR OR NOT DEFINED SOURCEDIR OR NOT DEFINED WORKDIR)
    message(FATAL_ERROR "missing wdos test parameters")
endif()

file(REMOVE_RECURSE "${WORKDIR}")
file(MAKE_DIRECTORY "${WORKDIR}")

set(ENV_ARGS
    "WIND_CLANG=${CLANG}"
    "WIND_LLVM_WINDLLC=${WINDLLC}"
    "WIND_WINDASM=${WINDASM}"
    "WIND_WINDLD=${WINDLD}"
    "WDOS_MKIMAGE=${WDOS_MKIMAGE}"
)
if(DEFINED CLANG_RESOURCE_DIR AND NOT CLANG_RESOURCE_DIR STREQUAL "")
    list(APPEND ENV_ARGS "WIND_CLANG_RESOURCE_DIR=${CLANG_RESOURCE_DIR}")
endif()

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env ${ENV_ARGS}
        "${PYTHON}" "${SOURCEDIR}/Examples/wdos/build.py" --out "${WORKDIR}" --volume-blocks 16384
    WORKING_DIRECTORY "${SOURCEDIR}"
    RESULT_VARIABLE BUILD_RESULT
    OUTPUT_VARIABLE BUILD_OUTPUT
    ERROR_VARIABLE BUILD_ERROR
)
if(NOT BUILD_RESULT EQUAL 0)
    message(FATAL_ERROR "wdos build failed (${BUILD_RESULT}):\n${BUILD_OUTPUT}\n${BUILD_ERROR}")
endif()

execute_process(
    COMMAND "${WDOS_PUT}" "${WORKDIR}/run/ssd.img" "${WORKDIR}/hello.img" "/again.img"
    WORKING_DIRECTORY "${SOURCEDIR}"
    RESULT_VARIABLE PUT_RESULT
    OUTPUT_VARIABLE PUT_OUTPUT
    ERROR_VARIABLE PUT_ERROR
)
if(NOT PUT_RESULT EQUAL 0)
    message(FATAL_ERROR "wdos_put failed (${PUT_RESULT}):\n${PUT_OUTPUT}\n${PUT_ERROR}")
endif()

function(run_wdos_session SESSION_FILE MAX_STEPS OUTPUT_VARIABLE)
    execute_process(
        COMMAND "${EMULATOR}" "${WORKDIR}/run/config.bin"
            --disk "${WORKDIR}/run/ssd.img" --max-steps "${MAX_STEPS}"
        WORKING_DIRECTORY "${SOURCEDIR}"
        INPUT_FILE "${SESSION_FILE}"
        RESULT_VARIABLE SESSION_RESULT
        OUTPUT_VARIABLE SESSION_OUTPUT
        ERROR_VARIABLE SESSION_ERROR
    )
    if(NOT SESSION_RESULT EQUAL 0)
        message(FATAL_ERROR "wdos emulator failed (${SESSION_RESULT}):\n${SESSION_OUTPUT}\n${SESSION_ERROR}")
    endif()
    set(${OUTPUT_VARIABLE} "${SESSION_OUTPUT}" PARENT_SCOPE)
endfunction()

function(require_text TEXT NEEDLE DESCRIPTION)
    string(FIND "${TEXT}" "${NEEDLE}" POSITION)
    if(POSITION EQUAL -1)
        message(FATAL_ERROR "${DESCRIPTION}: output does not contain '${NEEDLE}'\n--- output ---\n${TEXT}")
    endif()
endfunction()

run_wdos_session("${SOURCEDIR}/Examples/wdos/tests/session1.txt" 800000000 SESSION1_OUTPUT)

require_text("${SESSION1_OUTPUT}" "Wind Disk Operating System With GeminiMortal 0.0.1" "session1 version")
require_text("${SESSION1_OUTPUT}" "[WDOS] mounted ext2 volume 'wdos'" "session1 mounted")
require_text("${SESSION1_OUTPUT}" "hello wdos" "session1 redirect and cat")
require_text("${SESSION1_OUTPUT}" "renamed.txt" "session1 mv")
require_text("${SESSION1_OUTPUT}" "copy.txt" "session1 cp")
require_text("${SESSION1_OUTPUT}" "Hello from a wdos program!" "session1 run hello")
require_text("${SESSION1_OUTPUT}" "status program: returning 3" "session1 run status")
require_text("${SESSION1_OUTPUT}" "run: program exited with status 3" "session1 status report")
require_text("${SESSION1_OUTPUT}" "fault program: triggering an out-of-range access" "session1 run fault")
require_text("${SESSION1_OUTPUT}" "run: program fault: cause 2" "session1 fault report")
require_text("${SESSION1_OUTPUT}" "directory not empty" "session1 rmdir non-empty")
require_text("${SESSION1_OUTPUT}" "fsck: 0 error(s), 0 repaired" "session1 fsck")
require_text("${SESSION1_OUTPUT}" "memory  67108864 bytes" "session1 df memory")

if(EXISTS "${WORKDIR}/m2.img")
    run_wdos_session("${SOURCEDIR}/Examples/wdos/tests/session3.txt" 30000000000 SESSION3_OUTPUT)

    require_text("${SESSION3_OUTPUT}" "hello from C: argc=3 arg0=/pico_hello.img" "session3 picolibc program")
    require_text("${SESSION3_OUTPUT}" "M2-Planet v" "session3 m2 version")
    require_text("${SESSION3_OUTPUT}" "run: program exited with status 5" "session3 m2 program result")
    require_text("${SESSION3_OUTPUT}" "hello from C: argc=3 arg0=/hello_cproc.img" "session3 cproc/qbe pipeline")
    require_text("${SESSION3_OUTPUT}" "int main(int argc, char** argv)" "session3 staged source")
endif()

if(EXISTS "${WORKDIR}/lua.img")
    run_wdos_session("${SOURCEDIR}/Examples/wdos/tests/session_lua.txt" 12000000000 SESSION_LUA_OUTPUT)

    require_text("${SESSION_LUA_OUTPUT}" "LUA_TESTS_DONE" "session lua tests")
    require_text("${SESSION_LUA_OUTPUT}" "hello from Lua on wdos!" "session lua example")
    require_text("${SESSION_LUA_OUTPUT}" "42" "session lua -e")
    string(FIND "${SESSION_LUA_OUTPUT}" "FAIL " LUA_FAIL_POSITION)
    if(NOT LUA_FAIL_POSITION EQUAL -1)
        message(FATAL_ERROR "session lua tests reported failures:\n--- output ---\n${SESSION_LUA_OUTPUT}")
    endif()
endif()

if(EXISTS "${WORKDIR}/qjs.img")
    run_wdos_session("${SOURCEDIR}/Examples/wdos/tests/session_quickjs.txt" 120000000000 SESSION_QUICKJS_OUTPUT)

    require_text("${SESSION_QUICKJS_OUTPUT}" "qjs-eval 3" "session quickjs -e")
    require_text("${SESSION_QUICKJS_OUTPUT}" "QJS_TESTS_DONE" "session quickjs tests")
    require_text("${SESSION_QUICKJS_OUTPUT}" "promise-ok 42" "session quickjs promise")
    require_text("${SESSION_QUICKJS_OUTPUT}" "hello from JavaScript on wdos!" "session quickjs example")
    string(FIND "${SESSION_QUICKJS_OUTPUT}" "FAIL " QUICKJS_FAIL_POSITION)
    if(NOT QUICKJS_FAIL_POSITION EQUAL -1)
        message(FATAL_ERROR "session quickjs tests reported failures:\n--- output ---\n${SESSION_QUICKJS_OUTPUT}")
    endif()
endif()

if(EXISTS "${WORKDIR}/tree.img")
    run_wdos_session("${SOURCEDIR}/Examples/wdos/tests/session_tree.txt" 6000000000 SESSION_TREE_OUTPUT)

    require_text("${SESSION_TREE_OUTPUT}" "|-- a.txt" "session tree ASCII layout")
    require_text("${SESSION_TREE_OUTPUT}" "8 directories, 4 files" "session tree report")
    require_text("${SESSION_TREE_OUTPUT}" "8 directories, 5 files" "session tree hidden files")
    require_text("${SESSION_TREE_OUTPUT}" "8 directories" "session tree dirs only")
    require_text("${SESSION_TREE_OUTPUT}" "chain/one/two/three" "session tree condense")
    require_text("${SESSION_TREE_OUTPUT}" "tree v2.3.2" "session tree version")
    require_text("${SESSION_TREE_OUTPUT}" "usage: tree [options] [directory ...]" "session tree help")
    require_text("${SESSION_TREE_OUTPUT}" "[01;34m" "session tree colors")
    require_text("${SESSION_TREE_OUTPUT}" "used in 8 directories, 4 files" "session tree du")
endif()

if(EXISTS "${WORKDIR}/minizip.img")
    run_wdos_session("${SOURCEDIR}/Examples/wdos/tests/session_minizip.txt" 1200000000 SESSION_MINIZIP_OUTPUT)

    require_text("${SESSION_MINIZIP_OUTPUT}" "minizip-ng" "session minizip banner")
    require_text("${SESSION_MINIZIP_OUTPUT}" "Adding a.txt" "session minizip add file")
    require_text("${SESSION_MINIZIP_OUTPUT}" "stored" "session minizip store method")
    require_text("${SESSION_MINIZIP_OUTPUT}" "Extracting /minizip_out/a.txt" "session minizip extract file")
    require_text("${SESSION_MINIZIP_OUTPUT}" "hello-zip" "session minizip extracted content")
    require_text("${SESSION_MINIZIP_OUTPUT}" "nested-zip" "session minizip nested content")
    require_text("${SESSION_MINIZIP_OUTPUT}" "mtime:" "session minizip stat timestamps")
    require_text("${SESSION_MINIZIP_OUTPUT}" "Feature not supported" "session minizip encryption disabled")
    string(FIND "${SESSION_MINIZIP_OUTPUT}" "Encryption password" MINIZIP_PASSWORD_POSITION)
    if(NOT MINIZIP_PASSWORD_POSITION EQUAL -1)
        message(FATAL_ERROR "session minizip help still advertises encryption:\n${SESSION_MINIZIP_OUTPUT}")
    endif()
endif()

run_wdos_session("${SOURCEDIR}/Examples/wdos/tests/session2.txt" 800000000 SESSION2_OUTPUT)

require_text("${SESSION2_OUTPUT}" "[WDOS] mounted ext2 volume 'wdos'" "session2 mounted")
require_text("${SESSION2_OUTPUT}" "hello wdos" "session2 persistence")
require_text("${SESSION2_OUTPUT}" "copy.txt" "session2 sub directory persistence")
require_text("${SESSION2_OUTPUT}" "format: created ext2 volume" "session2 format")
require_text("${SESSION2_OUTPUT}" "fresh" "session2 mkdir after format")
require_text("${SESSION2_OUTPUT}" "fsck: 0 error(s), 0 repaired" "session2 fsck after format")

message(STATUS "wdos integration test passed")
