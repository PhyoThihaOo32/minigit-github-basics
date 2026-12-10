cmake_minimum_required(VERSION 3.20)

# Run the scenario in a child CMake process so that even a fatal assertion
# or command timeout returns control to the owner of the temporary directory.
if(NOT DEFINED ROOT)
    if(NOT EXISTS "${MINIGIT_EXE}" OR NOT IS_DIRECTORY "${TEST_BUILD_DIR}")
        message(FATAL_ERROR "Expected the built MiniGit executable and a build directory")
    endif()
    function(reserve_root)
        file(LOCK "${TEST_BUILD_DIR}/minigit-m4.lock" GUARD FUNCTION TIMEOUT 8)
        string(RANDOM LENGTH 24 suffix)
        set(path "${TEST_BUILD_DIR}/minigit-m4-${suffix}")
        if(EXISTS "${path}" OR IS_SYMLINK "${path}")
            message(FATAL_ERROR "Temporary directory already exists: ${path}")
        endif()
        file(MAKE_DIRECTORY "${path}")
        set(ROOT "${path}" PARENT_SCOPE)
    endfunction()
    reserve_root()
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DROOT=${ROOT}"
        "-DMINIGIT_EXE=${MINIGIT_EXE}" "-DSCENARIO=${SCENARIO}"
        -P "${CMAKE_CURRENT_LIST_FILE}" TIMEOUT 75 RESULT_VARIABLE result)
    file(REMOVE_RECURSE "${ROOT}")
    if(NOT result STREQUAL "0")
        message(FATAL_ERROR "${SCENARIO} failed: ${result}")
    endif()
    return()
endif()

function(tree dir result)
    file(GLOB_RECURSE paths LIST_DIRECTORIES true RELATIVE "${dir}" "${dir}/*")
    set(records "")
    foreach(path IN LISTS paths)
        if(IS_SYMLINK "${dir}/${path}")
            file(READ_SYMLINK "${dir}/${path}" target)
            list(APPEND records "link:${path}:${target}")
        elseif(IS_DIRECTORY "${dir}/${path}")
            list(APPEND records "dir:${path}")
        else()
            file(SHA256 "${dir}/${path}" digest)
            list(APPEND records "file:${path}:${digest}")
        endif()
    endforeach()
    set(${result} "${records}" PARENT_SCOPE)
endfunction()

function(check_bytes path expected)
    file(READ "${path}" bytes HEX)
    string(HEX "${expected}" want)
    if(NOT bytes STREQUAL want)
        message(FATAL_ERROR "Unexpected bytes in ${path}: ${bytes}, expected ${want}")
    endif()
endfunction()

function(cli expected_code)
    if(expected_code EQUAL 1 OR ARGV1 STREQUAL "log")
        tree("${ROOT}" before)
    endif()
    # Expand normal arguments as a list, but explicitly pass the empty message.
    if(ARGC EQUAL 4 AND ARGV3 STREQUAL "")
        execute_process(COMMAND "${MINIGIT_EXE}" "${ARGV1}" "${ARGV2}" ""
            WORKING_DIRECTORY "${ROOT}" TIMEOUT 8 RESULT_VARIABLE code
            OUTPUT_VARIABLE out ERROR_VARIABLE err)
    else()
        execute_process(COMMAND "${MINIGIT_EXE}" ${ARGN}
            WORKING_DIRECTORY "${ROOT}" TIMEOUT 8 RESULT_VARIABLE code
            OUTPUT_VARIABLE out ERROR_VARIABLE err)
    endif()
    if(NOT code STREQUAL expected_code OR
       (expected_code EQUAL 0 AND NOT err STREQUAL "") OR
       (expected_code EQUAL 1 AND NOT err MATCHES "^Error: [^\r\n]+"))
        message(FATAL_ERROR "minigit ${ARGN}: exit ${code}, stdout=[${out}], stderr=[${err}]")
    endif()
    if(DEFINED before)
        tree("${ROOT}" after)
        if(NOT before STREQUAL after)
            message(FATAL_ERROR "minigit ${ARGN} changed the fixture tree")
        endif()
    endif()
    set(stdout "${out}" PARENT_SCOPE)
    set(stderr "${err}" PARENT_SCOPE)
endfunction()

set(meta "${ROOT}/.minigit")
include("${SCENARIO}")

