cmake_minimum_required(VERSION 3.29)
if(NOT DEFINED GATE)
    set(GATE "${CMAKE_CURRENT_LIST_DIR}/test-result.cmake")
endif()
file(MAKE_DIRECTORY "${WORK}")

function(check_receipt label expected cases)
    set(receipt "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<testsuite>\n")
    foreach(entry IN LISTS cases)
        string(REPLACE ":" ";" fields "${entry}")
        list(GET fields 0 name)
        list(GET fields 1 status)
        string(APPEND receipt "<testcase name=\"${name}\" classname=\"${name}\" time=\"0\" status=\"${status}\">\n")
        if(status STREQUAL "notrun")
            string(APPEND receipt "<skipped message=\"SKIP_RETURN_CODE=77\"/>\n")
        endif()
        string(APPEND receipt "<properties/>\n<system-out/>\n</testcase>\n")
    endforeach()
    string(APPEND receipt "</testsuite>\n")
    set(report "${WORK}/${label}.xml")
    file(WRITE "${report}" "${receipt}")
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DRESULT=${report}" ${ARGN} -P "${GATE}"
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if((expected STREQUAL "pass" AND NOT result EQUAL 0) OR
       (expected STREQUAL "reject" AND result EQUAL 0))
        message(FATAL_ERROR "${label}: expected ${expected}, got exit ${result}\n${output}${error}")
    endif()
endfunction()

set(source_pass
    canbus_source:run guest_android_api_java:run nxp_climate:run nxp_music_media:run
    nxp_phone:run nxp_wheel:run passion_carsettings_source:run prepare_java_android_stubs_source:run
    prepare_java_host_unit:run prepare_java_native_component_handoff:run
    prepare_java_phone_behavior:run prepare_java_phone_peer:run qinggan09_equipment_artifacts:run)
check_receipt(source_pass pass "${source_pass}")
list(REMOVE_ITEM source_pass guest_android_api_java:run)
check_receipt(source_replacement reject "${source_pass};another_fixture:run")
check_receipt(source_skipped reject "${source_pass};guest_android_api_java:notrun")
check_receipt(source_disabled reject "${source_pass};guest_android_api_java:disabled")
check_receipt(source_duplicate reject "${source_pass};canbus_source:run")

set(host_java view_observation_java:run passion_mcu_java:run)
set(host_posix "${host_java};qnx_portability:run;android_warm_reboot:run")
check_receipt(host_pass pass "${host_posix};startup_video_decode:notrun" -DHOST=linux-x64)
check_receipt(host_codec_skipped reject "${host_posix};fetch_segmented_import:notrun" -DHOST=linux-x64)
check_receipt(host_missing reject "${host_java};qnx_portability:run" -DHOST=linux-x64)
check_receipt(host_skipped reject "${host_posix};another_host_test:notrun" -DHOST=linux-x64)
check_receipt(host_windows_pass pass "${host_java};wine_native_root_guard:notrun;cli_check_portable:notrun" -DHOST=windows-x64)
check_receipt(host_windows_unexpected_skip reject "${host_java};qnx_portability:notrun" -DHOST=windows-x64)
