cmake_minimum_required(VERSION 3.29)
# Shared CanBus component semantic checks, model ACC and component behavior checks and retained manifest
# self-test; the cluster ABI check needs the imported QGAPI and the OEM API parity the imported donors.
get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../.." ABSOLUTE)
include("${ROOT}/src/prepare/test/jdk.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../java_source_dependencies.cmake")
# Explicit external OEM inputs, the same selection as profile_originals_directory in the preparation
# tools and as the OEM preparation cases of src/prepare/test/java/oem/run.cmake:
# VOYEMU_ORIGINALS_DIR - the exact payload originals directory of one fetched profile, or
# VOYEMU_FETCH_ROOT - the fetched kit library holding <profile>/payload/originals.
# The operator-selected root canonicalizes once before the ordinary-tree checks in the validators,
# so an ancestor link above the kit, such as /data, is accepted; inside the canonical originals
# tree symbolic links stay rejected. An explicit selection is bound in place, never replaced by a
# fallback to the imported copies, and every selected kit must carry a matching fetch manifest; the
# executed tests verify the pins.
# Without either selection the checks keep using the imported local originals of CI.
set(FETCH_ROOT "$ENV{VOYEMU_FETCH_ROOT}")
set(EXTERNAL)
set(EXTERNAL_PROFILE)
set(EXTERNAL_KIT)
if(DEFINED ENV{VOYEMU_ORIGINALS_DIR} AND NOT "$ENV{VOYEMU_ORIGINALS_DIR}" STREQUAL "")
    set(EXTERNAL "$ENV{VOYEMU_ORIGINALS_DIR}")
    get_filename_component(EXTERNAL_ABSOLUTE "${EXTERNAL}" ABSOLUTE)
    if(NOT "${EXTERNAL_ABSOLUTE}" STREQUAL "${EXTERNAL}")
        message(FATAL_ERROR "Normalized absolute VOYEMU_ORIGINALS_DIR required: ${EXTERNAL}")
    endif()
    cmake_path(GET EXTERNAL PARENT_PATH EXTERNAL_PAYLOAD)
    cmake_path(GET EXTERNAL_PAYLOAD PARENT_PATH EXTERNAL_KIT)
    cmake_path(GET EXTERNAL FILENAME EXTERNAL_LAST)
    cmake_path(GET EXTERNAL_PAYLOAD FILENAME EXTERNAL_PAYLOAD_LAST)
    cmake_path(GET EXTERNAL_KIT FILENAME EXTERNAL_PROFILE)
    if(NOT EXTERNAL_LAST STREQUAL "originals" OR NOT EXTERNAL_PAYLOAD_LAST STREQUAL "payload")
        message(FATAL_ERROR "Exact payload originals directory of one profile required: ${EXTERNAL}")
    endif()
endif()

# The originals directory of one profile: the imported copies without an explicit selection, or the
# payload originals of the operator-selected kit. An explicitly selected kit must carry a fetch
# manifest naming the same profile; a kit naming another profile is a substitution, not a source.
# Sets DIRECTORY (empty when the profile has no external source) and EXTERNAL_SELECTED (whether the
# directory comes from an operator-selected kit and is pinned by its fetch manifest).
function(select_originals PROFILE)
    set(DIRECTORY "${ROOT}/.local/profiles/${PROFILE}/originals" PARENT_SCOPE)
    set(EXTERNAL_SELECTED NO PARENT_SCOPE)
    if(EXTERNAL AND NOT EXTERNAL_PROFILE STREQUAL "${PROFILE}")
        set(DIRECTORY "" PARENT_SCOPE)
    elseif(EXTERNAL)
        set(DIRECTORY "${EXTERNAL}" PARENT_SCOPE)
        set(EXTERNAL_SELECTED YES PARENT_SCOPE)
    elseif(NOT FETCH_ROOT STREQUAL "")
        set(DIRECTORY "${FETCH_ROOT}/${PROFILE}/payload/originals" PARENT_SCOPE)
        if(IS_DIRECTORY "${FETCH_ROOT}/${PROFILE}")
            set(KIT "${FETCH_ROOT}/${PROFILE}")
            set(GOOD NO)
            if(EXISTS "${KIT}/fetch.json")
                file(READ "${KIT}/fetch.json" FETCH_SPEC)
                string(JSON SCHEMA GET "${FETCH_SPEC}" schema)
                string(JSON FORMAT GET "${FETCH_SPEC}" format)
                string(JSON PROFILE_ID GET "${FETCH_SPEC}" profile)
                if(SCHEMA STREQUAL "1"
                        AND FORMAT STREQUAL "voyemu-prepared-profile"
                        AND PROFILE_ID STREQUAL "${PROFILE}")
                    set(GOOD YES)
                endif()
            endif()
            if(GOOD)
                set(EXTERNAL_SELECTED YES PARENT_SCOPE)
            else()
                set(DIRECTORY "" PARENT_SCOPE)
            endif()
        else()
            set(DIRECTORY "" PARENT_SCOPE)
        endif()
    endif()
endfunction()

# Light manifest sanity for the explicitly selected VOYEMU_ORIGINALS_DIR kit: the profile of the
# required QGAPI input must match the kit; a substitution is rejected, not used.
if(EXTERNAL)
    if(NOT EXISTS "${EXTERNAL_KIT}/fetch.json")
        message(FATAL_ERROR "Fetch manifest of the selected kit required: ${EXTERNAL_KIT}/fetch.json")
    endif()
    file(READ "${EXTERNAL_KIT}/fetch.json" EXTERNAL_SPEC)
    string(JSON EXTERNAL_SCHEMA GET "${EXTERNAL_SPEC}" schema)
    string(JSON EXTERNAL_FORMAT GET "${EXTERNAL_SPEC}" format)
    string(JSON EXTERNAL_PROFILE_ID GET "${EXTERNAL_SPEC}" profile)
    if(NOT EXTERNAL_SCHEMA STREQUAL "1"
            OR NOT EXTERNAL_FORMAT STREQUAL "voyemu-prepared-profile"
            OR NOT EXTERNAL_PROFILE_ID STREQUAL "${EXTERNAL_PROFILE}")
        message(FATAL_ERROR "Selected kit is not this profile: ${EXTERNAL_KIT}")
    endif()
endif()
if(NOT FETCH_ROOT STREQUAL "" AND NOT IS_DIRECTORY "${FETCH_ROOT}")
    message(FATAL_ERROR "Fetch root directory required: ${FETCH_ROOT}")
endif()
string(RANDOM LENGTH 16 ALPHABET 0123456789abcdef TOKEN)
set(WORK "${ROOT}/.local/build/jobs/canbus-${TOKEN}")
set(COMPONENT "${ROOT}/profiles/common/components/canbus/src")
set(SERVICE "${COMPONENT}/com/qinggan/canbus/service")
set(TESTS "${ROOT}/src/prepare/test/java/com/qinggan/canbus/service")
# The OEM cluster ABI needs QGAPI of the pinned Free 7.3.1 firmware: the imported originals without
# an explicit selection, or the originals of the explicitly selected kit of that exact profile.
select_originals("free-11-chinese-20260731-7.3.1")
set(QGAPI_ORIGINALS "${DIRECTORY}")
if(TEST_OEM AND QGAPI_ORIGINALS STREQUAL "")
    message(FATAL_ERROR "OEM cluster ABI requires originals of free-11-chinese-20260731-7.3.1: ${EXTERNAL_KIT}")
endif()
if(TEST_OEM AND NOT EXISTS "${QGAPI_ORIGINALS}/framework/QGAPI.jar")
    message(FATAL_ERROR "OEM cluster ABI regression requires QGAPI.jar: ${QGAPI_ORIGINALS}")
endif()
function(run_java CLASSPATH CLASS)
    execute_process(COMMAND "${JAVA}" -Xmx512m -cp "${CLASSPATH}" "${CLASS}" ${ARGN}
        WORKING_DIRECTORY "${ROOT}" TIMEOUT 120 RESULT_VARIABLE RESULT OUTPUT_VARIABLE OUTPUT ERROR_VARIABLE ERROR)
    if(NOT RESULT EQUAL 0)
        message(FATAL_ERROR "${CLASS}: ${RESULT}\n${OUTPUT}\n${ERROR}\ndiagnostics: ${WORK}")
    endif()
    message(STATUS "${CLASS}: passed ${OUTPUT}")
endfunction()
# One OEM build-check profile of the parity and persistent loops. The imported originals of CI run
# unchanged without an explicit selection; the originals of an operator-selected kit run bound in
# place as the labeled argument of the test, which pins the donors itself. A profile without a
# verified external source is skipped in external mode and never falls back to imported copies.
function(parity_profile_run PROFILE DIRECTORY CLASS)
    if(DIRECTORY STREQUAL "")
        message(STATUS "${CLASS}: skipped ${PROFILE}: no verified external originals")
        return()
    endif()
    if(EXTERNAL_SELECTED)
        run_java("${WORK}/host${CP_SEPARATOR}${JAVA_SOURCE_CLASSPATH}" "${CLASS}" ${ARGN} "${DIRECTORY}")
    else()
        run_java("${WORK}/host${CP_SEPARATOR}${JAVA_SOURCE_CLASSPATH}" "${CLASS}" ${ARGN})
    endif()
endfunction()
function(compile OUTPUT_DIRECTORY)
    cmake_parse_arguments(PARSE_ARGV 1 COMPILE "" "CLASSPATH" "")
    set(OPTIONS)
    if(DEFINED COMPILE_CLASSPATH)
        string(REPLACE ";" "\\;" CLASSPATH "${COMPILE_CLASSPATH}")
        list(APPEND OPTIONS -cp "${CLASSPATH}")
    endif()
    file(MAKE_DIRECTORY "${OUTPUT_DIRECTORY}")
    execute_process(COMMAND "${JAVAC}" -J-Xmx512m --release 25 -encoding UTF-8 -proc:none -nowarn
        -d "${OUTPUT_DIRECTORY}" ${OPTIONS} ${COMPILE_UNPARSED_ARGUMENTS}
        TIMEOUT 300 RESULT_VARIABLE RESULT OUTPUT_VARIABLE OUTPUT ERROR_VARIABLE ERROR)
    if(NOT RESULT EQUAL 0)
        message(FATAL_ERROR "Compilation ${OUTPUT_DIRECTORY}: ${RESULT}\n${OUTPUT}\n${ERROR}")
    endif()
endfunction()
file(GLOB_RECURSE FIXTURES "${ROOT}/src/prepare/test/fixtures/canbus-hfp/*.java")
set(SEMANTIC HfpPhoneInfoValuesTest HfpPhoneInfoBridgeTest HfpPhoneInfoPrivacyTest IpkFramesTest IpkLinkTest
    IpkInfoSyncTest PhoneDeliveryDiagnosticsTest ReconnectTest QnxWireDecodeTest)
set(SOURCES ${FIXTURES})
foreach(NAME CanObservationJournal HfpPhoneInfoBridge HfpPhoneInfoValues IpkFrames IpkInfoSync IpkLink
        PhoneDeliveryDiagnostics)
    list(APPEND SOURCES "${SERVICE}/${NAME}.java")
endforeach()
foreach(NAME IN LISTS SEMANTIC)
    list(APPEND SOURCES "${TESTS}/${NAME}.java")
endforeach()
compile("${WORK}/semantic" ${SOURCES})
foreach(NAME IN LISTS SEMANTIC)
    run_java("${WORK}/semantic" "com.qinggan.canbus.service.${NAME}" "${ROOT}" "${ROOT}")
endforeach()
file(GLOB_RECURSE MODEL_FIXTURES "${ROOT}/src/prepare/test/fixtures/canbus-model/*.java")
compile("${WORK}/acc" ${MODEL_FIXTURES} "${SERVICE}/CanModelBridge.java" "${SERVICE}/CanModelClient.java"
    "${TESTS}/CanBusAccStatusTest.java" "${TESTS}/CanBusAccStartupTest.java")
run_java("${WORK}/acc" com.qinggan.canbus.service.CanBusAccStatusTest)
run_java("${WORK}/acc" com.qinggan.canbus.service.CanBusAccStartupTest)
# The component with the qinggan09 theme variant and with each platform vehicle catalogue and BCM PEPS
# power mode handler; its model socket is the canbus-model double.
file(GLOB_RECURSE COMPONENT_FIXTURES "${ROOT}/src/prepare/test/fixtures/canbus-component/*.java")
set(COMPONENT_SOURCES)
foreach(NAME BaseCanBusComponent CanBusState CanModelBridge CanModelClient CanObservationJournal ClusterThemeStore
        ICanBusOperator IIpkSyncComponentBase IpkFrames IpkInfoSync IpkLink ModeCommandHistory
        PhoneDeliveryDiagnostics PowerModeVehicle VehicleInputSnapshot VehicleInputStore
        protocol/dongfeng/DongfengCanBusComponentImpl)
    list(APPEND COMPONENT_SOURCES "${SERVICE}/${NAME}.java")
endforeach()
foreach(PLATFORM qinggan09 qinggan11)
    compile("${WORK}/component-${PLATFORM}" ${COMPONENT_FIXTURES} ${COMPONENT_SOURCES}
        "${ROOT}/src/prepare/test/fixtures/canbus-model/android/net/LocalSocket.java"
        "${ROOT}/src/prepare/test/fixtures/canbus-model/android/net/LocalSocketAddress.java"
        "${ROOT}/src/prepare/test/canbus-observation/com/voyemu/prepare/PhonePeerJsonBridge.java"
        "${ROOT}/src/prepare/java/com/voyemu/prepare/Json.java"
        "${COMPONENT}/${PLATFORM}/com/qinggan/canbus/service/VehicleSignalCatalog.java"
        "${COMPONENT}/${PLATFORM}/com/qinggan/canbus/service/PepsPowerMode.java"
        "${COMPONENT}/qinggan09/com/qinggan/canbus/service/ClusterTheme.java" "${TESTS}/CanBusComponentTest.java"
        "${TESTS}/DriveModeStartupTest.java" "${TESTS}/HostAccInputsTest.java"
        "${TESTS}/DriveModeColdOffTest.java")
    run_java("${WORK}/component-${PLATFORM}" com.qinggan.canbus.service.CanBusComponentTest)
    run_java("${WORK}/component-${PLATFORM}" com.qinggan.canbus.service.DriveModeStartupTest ${PLATFORM})
    run_java("${WORK}/component-${PLATFORM}" com.qinggan.canbus.service.HostAccInputsTest)
    if(PLATFORM STREQUAL "qinggan11")
        run_java("${WORK}/component-${PLATFORM}" com.qinggan.canbus.service.DriveModeColdOffTest)
    endif()
endforeach()
file(GLOB_RECURSE CLUSTER_FIXTURES "${ROOT}/src/prepare/test/fixtures/cluster-theme/*.java")
compile("${WORK}/cluster" ${CLUSTER_FIXTURES} "${SERVICE}/ClusterThemeStore.java" "${SERVICE}/ClusterThemeBinder.java"
    "${SERVICE}/ClusterCards.java" "${SERVICE}/IpkSyncBinder.java" "${SERVICE}/CanObservationJournal.java"
    "${SERVICE}/IpkFrames.java" "${SERVICE}/IpkInfoSync.java" "${SERVICE}/IpkLink.java"
    "${COMPONENT}/qinggan11/com/qinggan/canbus/service/ClusterTheme.java" "${TESTS}/ClusterThemeTest.java"
    "${TESTS}/ClusterThemeBinderTest.java" "${TESTS}/ClusterInfoBinderTest.java" "${TESTS}/IpkSyncBinderTest.java"
    "${TESTS}/IpkLinkTest.java" "${ROOT}/src/prepare/test/fixtures/canbus-hfp/android/system/ErrnoException.java"
    "${ROOT}/src/prepare/test/fixtures/canbus-component/android/content/SharedPreferences.java")
run_java("${WORK}/cluster" com.qinggan.canbus.service.ClusterThemeTest)
run_java("${WORK}/cluster" com.qinggan.canbus.service.ClusterInfoBinderTest)
run_java("${WORK}/cluster" com.qinggan.canbus.service.IpkSyncBinderTest)
# The gate above kept the imported originals of CI when no explicit selection was made; with an
# explicit kit the same resolved directory supplies QGAPI in place.
set(QGAPI "${QGAPI_ORIGINALS}/framework/QGAPI.jar")
if(TEST_OEM)
if(EXISTS "${QGAPI}")
    run_java("${WORK}/cluster" com.qinggan.canbus.service.ClusterThemeBinderTest)
else()
    message(FATAL_ERROR "ClusterThemeBinderTest requires OEM input: ${QGAPI}")
endif()
endif()
file(GLOB_RECURSE PREPARE "${ROOT}/src/prepare/java/*.java")
compile("${WORK}/host" CLASSPATH "${JAVA_SOURCE_CLASSPATH}" ${PREPARE}
    "${ROOT}/src/prepare/test/java/com/voyemu/prepare/CanbusComponentRegression.java"
    "${ROOT}/src/prepare/test/java/com/voyemu/prepare/CanbusApiParity.java"
    "${ROOT}/src/prepare/test/java/com/voyemu/prepare/CanbusSeatBeltTest.java"
    "${ROOT}/src/prepare/test/java/com/voyemu/prepare/CanbusPersistentStartTest.java"
    "${ROOT}/src/prepare/test/java/com/voyemu/prepare/ClusterThemeAbiTest.java")
run_java("${WORK}/host${CP_SEPARATOR}${JAVA_SOURCE_CLASSPATH}" com.voyemu.prepare.CanbusComponentRegression
    --manifest-self-test "${ROOT}/src/prepare/test/fixtures/canbus/produced-manifest.txt")
run_java("${WORK}/host${CP_SEPARATOR}${JAVA_SOURCE_CLASSPATH}" com.voyemu.prepare.CanbusPersistentStartTest
    --manifest-self-test "${ROOT}/src/prepare/test/fixtures/canbus/produced-manifest.txt")
if(TEST_OEM)
    run_java("${WORK}/host${CP_SEPARATOR}${JAVA_SOURCE_CLASSPATH}" com.voyemu.prepare.ClusterThemeAbiTest "${QGAPI}")
endif()
# Production source-edit behavior runs in the always-registered source fixture, without OEM caches.
run_java("${WORK}/host${CP_SEPARATOR}${JAVA_SOURCE_CLASSPATH}" com.voyemu.prepare.CanbusSeatBeltTest
    "${ROOT}" "${WORK}/seatbelt" "${WORK}/component-qinggan11" "${WORK}/component-qinggan09")
# OEM API of the component classes in the APK each profile produces from its imported donor.
if(TEST_OEM)
    foreach(PROFILE IN ITEMS free-09-chinese-20260106-6.0.3 free-11-chinese-20250710-6.11.1 free-11-chinese-20260731-7.3.1)
        select_originals("${PROFILE}")
        parity_profile_run("${PROFILE}" "${DIRECTORY}"
            com.voyemu.prepare.CanbusApiParity
            "${ROOT}" "${WORK}/parity-${PROFILE}" "${PROFILE}"
            "${ROOT}/src/prepare/test/fixtures/canbus-api/${PROFILE}.txt")
    endforeach()
    # Persistent CanBus package whose Application starts qg.canbus, as the OEM CanBusService of each firmware.
    foreach(PROFILE IN ITEMS free-09-chinese-20221230-nxp-rc45 free-09-chinese-20260106-6.0.3 free-11-chinese-20250710-6.11.1
            free-11-chinese-20260731-7.3.1)
        select_originals("${PROFILE}")
        parity_profile_run("${PROFILE}" "${DIRECTORY}"
            com.voyemu.prepare.CanbusPersistentStartTest
            "${ROOT}" "${WORK}/persistent-${PROFILE}" "${PROFILE}")
    endforeach()
endif()
file(REMOVE_RECURSE "${WORK}")
