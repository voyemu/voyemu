cmake_minimum_required(VERSION 3.29)

# The required names are independent of the CTest labels used for selection.
set(allowed_skips)
if(DEFINED HOST)
    if(NOT HOST MATCHES "^(linux-x64|macos-arm64|windows-x64)$")
        message(FATAL_ERROR "Unknown native test host: ${HOST}")
    endif()
    set(required passion_mcu_java view_observation_java startup_video_frames startup_video_decode)
    if(HOST STREQUAL "linux-x64")
        list(APPEND required startup_video_decode_libavcodec_fake)
    endif()
    # The decoder probe is mandatory even when the host has no H.264 decoder.
    list(APPEND allowed_skips startup_video_decode)
    if(HOST STREQUAL "windows-x64")
        # Wine reparse points and the POSIX portability fixture do not apply on native Windows.
        list(APPEND allowed_skips cli_check_portable wine_native_root_guard)
    else()
        list(APPEND required android_warm_reboot qinggan09_backlight_jni qnx_portability)
    endif()
else()
    set(required
        canbus_observation_schema
        canbus_source
        guest_android_api_java
        nxp_climate
        nxp_music_media
        nxp_phone
        nxp_wheel
        passion_carsettings_source
        prepare_java_android_stubs_source
        prepare_java_host_unit
        prepare_java_native_component_handoff
        prepare_java_phone_behavior
        prepare_java_phone_peer
        qinggan09_equipment_artifacts)
endif()

# CTest emits a single opening tag per case and escapes XML in test output.
file(STRINGS "${RESULT}" entries REGEX "^[ \t]*<(testcase |skipped|/testcase>)")
set(seen)
set(expect_skip FALSE)
foreach(entry IN LISTS entries)
    if(expect_skip)
        if(NOT entry MATCHES "^[ \t]*<skipped message=\"SKIP_RETURN_CODE=77\"[ \t]*/>$")
            message(FATAL_ERROR "Expected CTest skip code 77 for ${name}")
        endif()
        message(STATUS "Optional CTest case skipped on ${HOST}: ${name}")
        set(expect_skip FALSE)
        continue()
    elseif(entry MATCHES "^[ \t]*</testcase>")
        continue()
    endif()
    if(NOT entry MATCHES "^[ \t]*<testcase name=\"([^\"]+)\" [^>]*status=\"([a-z]+)\"[ \t]*>$")
        message(FATAL_ERROR "Invalid CTest case: ${entry}")
    endif()
    set(name "${CMAKE_MATCH_1}")
    set(status "${CMAKE_MATCH_2}")
    if(name IN_LIST seen)
        message(FATAL_ERROR "Duplicate CTest case: ${name}")
    endif()
    if(NOT DEFINED HOST AND NOT name IN_LIST required)
        message(FATAL_ERROR "Unexpected source fixture: ${name}")
    endif()
    if(NOT status STREQUAL "run")
        if(NOT status STREQUAL "notrun" OR NOT name IN_LIST allowed_skips)
            message(FATAL_ERROR "Unexpected CTest status for ${name}: ${status}")
        endif()
        set(expect_skip TRUE)
    endif()
    list(APPEND seen "${name}")
    list(REMOVE_ITEM required "${name}")
endforeach()
if(expect_skip)
    message(FATAL_ERROR "Missing CTest skip reason for ${name}")
endif()
if(required)
    message(FATAL_ERROR "Missing required CTest cases: ${required}")
endif()
