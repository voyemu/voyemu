cmake_minimum_required(VERSION 3.29)
# Execute the real runner with a Wine double: enforce selection completeness and failed/skip exits.
get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
string(RANDOM LENGTH 16 ALPHABET 0123456789abcdef token)
set(work "${CMAKE_CURRENT_BINARY_DIR}/wine-ci-runner-${token}")
file(MAKE_DIRECTORY "${work}/build")
set(runner "${CMAKE_CURRENT_LIST_DIR}/wine-tests.cmake")
# The executable selection is an input fixture, not inferred from the implementation source.
set(programs model wine_native_root_guard phone_control host_payload android_engine windows_startup
    qnx_runtime_layout qnx_mcu_projection machine_host_ports android_port_lease
    zip_inventory zip_archive window_layout
    wheel_geometry wheel_column ui_localization texture_pixels frame_transport qmp_client)
foreach(name IN LISTS programs)
    file(WRITE "${work}/build/${name}_test.exe" "PE fixture\n")
endforeach()
file(WRITE "${work}/build/voyemu.exe" "PE fixture\n")
file(WRITE "${work}/wine" [=[#!/bin/sh
case "$1" in C:/voyemu-tests/*.exe) ;; *) exit 91 ;; esac
test "$TEMP" = 'C:\voyemu-tests\tmp' || exit 92
test -f "${1##*/}" || exit 93
printf '%s %s\n' "$#" "$*" >> calls.txt
if test "$1" = C:/voyemu-tests/wine_native_root_guard_test.exe; then
    prefix=$(cd "$WINEPREFIX" && pwd -P) || exit 94
    test "$#" = 2 && test "$2" = "Z:$prefix/root-guard" || exit 95
    test -d "$prefix/root-guard/tools" && test -L "$prefix/root-guard/linked" || exit 96
    test "$prefix/root-guard/linked" -ef "$prefix/root-guard/tools" || exit 97
    case "$WINE_FIXTURE_MODE" in fail) exit 19 ;; skip) exit 77 ;; text-skip) echo 'SKIP missing input'; exit 0 ;; esac
fi
exit 0
]=])
file(CHMOD "${work}/wine" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
function(check mode success)
    set(ENV{WINE_FIXTURE_MODE} "${mode}")
    set(ENV{WINEPREFIX} "${work}/${mode}")
    file(MAKE_DIRECTORY "${work}/physical ${mode}/drive_c")
    file(CREATE_LINK "${work}/physical ${mode}" "$ENV{WINEPREFIX}" SYMBOLIC)
    file(REAL_PATH "$ENV{WINEPREFIX}" prefix)
    if(mode STREQUAL "stale_guard")
        file(CREATE_LINK "${prefix}/drive_c" "${prefix}/root-guard" SYMBOLIC)
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DBUILD=${work}/build" "-DWINE=${work}/wine" -P "${runner}"
        TIMEOUT 30 RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(success)
        if(NOT status STREQUAL "0")
            message(FATAL_ERROR "Runner rejected complete selection: ${output}${error}")
        endif()
        file(STRINGS "$ENV{WINEPREFIX}/drive_c/voyemu-tests/results.txt" results)
        file(STRINGS "$ENV{WINEPREFIX}/drive_c/voyemu-tests/calls.txt" calls)
        set(expected_calls "2 C:/voyemu-tests/voyemu.exe --help" "2 C:/voyemu-tests/voyemu.exe --version")
        set(expected_results "PASS help" "PASS version")
        foreach(name IN LISTS programs)
            if(name STREQUAL "model")
                list(APPEND expected_calls "3 C:/voyemu-tests/model_test.exe --replace-regression C:/voyemu-tests/tmp")
                list(APPEND expected_results "PASS state_replace")
            elseif(name STREQUAL "wine_native_root_guard")
                list(APPEND expected_calls "2 C:/voyemu-tests/wine_native_root_guard_test.exe Z:${prefix}/root-guard")
                list(APPEND expected_results "PASS wine_native_root_guard")
            else()
                list(APPEND expected_calls "1 C:/voyemu-tests/${name}_test.exe")
                list(APPEND expected_results "PASS ${name}")
            endif()
        endforeach()
        foreach(items calls results expected_calls expected_results)
            list(SORT ${items})
        endforeach()
        if(NOT calls STREQUAL expected_calls OR NOT results STREQUAL expected_results)
            message(FATAL_ERROR "Unexpected Wine calls or results: ${calls}\n${results}")
        endif()
        if(EXISTS "$ENV{WINEPREFIX}/drive_c/voyemu-tests/model_test.exe")
            file(REMOVE "$ENV{WINEPREFIX}/drive_c/voyemu-tests/model_test.exe")
        endif()
        # A reused prefix cannot silently resume an incomplete previous execution.
        execute_process(COMMAND "${CMAKE_COMMAND}" "-DBUILD=${work}/build" "-DWINE=${work}/wine" -P "${runner}"
            RESULT_VARIABLE reused OUTPUT_QUIET ERROR_QUIET)
        if(reused STREQUAL "0")
            message(FATAL_ERROR "Runner accepted a reused directory")
        endif()
    elseif(status STREQUAL "0" OR NOT error MATCHES "${ARGV2}")
        message(FATAL_ERROR "Unexpected runner response for ${mode}: ${status} ${error}")
    elseif(mode MATCHES "^missing" AND EXISTS "$ENV{WINEPREFIX}/drive_c/voyemu-tests/calls.txt")
        message(FATAL_ERROR "Runner executed tests before validating the selection")
    endif()
    message(STATUS "Wine runner contract PASS ${mode}")
endfunction()
check(complete TRUE)
check(stale_guard FALSE "A fresh Wine guard directory is required")
check(fail FALSE "wine_native_root_guard failed [(]19[)]")
check(skip FALSE "wine_native_root_guard failed [(]77[)]")
check(text-skip FALSE "SKIP missing input")
file(REMOVE "${work}/build/wine_native_root_guard_test.exe")
check(missing_guard FALSE "Missing Windows executable: wine_native_root_guard_test.exe")
file(WRITE "${work}/build/wine_native_root_guard_test.exe" "PE fixture\n")
file(REMOVE "${work}/build/model_test.exe")
check(missing FALSE "Missing Windows executable: model_test.exe")
file(REMOVE_RECURSE "${work}")
