cmake_minimum_required(VERSION 3.29)
# Guest component classes compiled with JVM Android doubles from src/prepare/test and run on the host.
get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../../.." ABSOLUTE)
include("${ROOT}/src/prepare/test/jdk.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../java_source_dependencies.cmake")
# The OEM ABI checks read the imported originals through the shared explicit OEM input selection
# (select_originals.cmake): without an operator selection those are the local imports of CI, and a
# selection binds the originals of its kit in place, without any fallback to the imports. A profile
# without a verified source of the selection skips its ABI checks instead of running on a
# substituted or imported copy.
include("${ROOT}/src/prepare/test/select_originals.cmake")
select_originals("free-11-chinese-20260731-7.3.1")
set(F731_ORIGINALS "${DIRECTORY}")
if(TEST_OEM)
    foreach(name framework/QGAPI.jar Launcher.apk)
        if(NOT EXISTS "${F731_ORIGINALS}/${name}")
            if(ORIGINALS_SELECTED)
                message(STATUS "OEM wheel ABI regression skipped: no verified ${name} of the selection")
                set(F731_ABSENT YES)
            else()
                message(FATAL_ERROR "OEM wheel ABI regression requires ${name}")
            endif()
        endif()
    endforeach()
endif()
set(PLATFORM "${ROOT}/.local/toolchains/java-sdk/platforms/android-34/android.jar")
if(NOT EXISTS "${PLATFORM}")
    message(STATUS "Prepared SDK required: ${PLATFORM}")
    cmake_language(EXIT 77)
endif()
string(RANDOM LENGTH 16 ALPHABET 0123456789abcdef TOKEN)
include("${ROOT}/src/prepare/test/workspace.cmake")
set(WORK "${prepare_tmp}/prepare-java-android-stubs-${TOKEN}")
set(T "${ROOT}/src/prepare/test")
set(A9 "${ROOT}/profiles/free-09-chinese-20260106-6.0.3")
set(COMMON "${ROOT}/profiles/common")
set(COMMON09 "${ROOT}/profiles/common-qinggan-09")
set(F611 "${ROOT}/profiles/free-11-chinese-20250710-6.11.1")
set(COMMON11 "${ROOT}/profiles/common-qinggan-11")
set(PASSION "${ROOT}/profiles/passion-11-russian-20260403-2.1.4.80")
set(WINDOW "${PASSION}/components/window-compat/src/com/voyemu/window")
set(FAILED)
set(PASSED)
# check(CLASS [CLASSPATH ...] [SOURCEPATH ...] [FILES ...] [ARGS ...]); FILES may hold directories.
function(check CLASS)
    cmake_parse_arguments(PARSE_ARGV 1 CASE "" "" "CLASSPATH;SOURCEPATH;FILES;ARGS")
    string(REGEX REPLACE "^.*\\." "" NAME "${CLASS}")
    set(CLASSES "${WORK}/${NAME}")
    file(MAKE_DIRECTORY "${CLASSES}" "${CLASSES}/files" "${CLASSES}/tmp")
    string(REPLACE "." "/" FILE "${CLASS}")
    set(SOURCES "${T}/java/${FILE}.java")
    foreach(ITEM IN LISTS CASE_FILES)
        if(IS_DIRECTORY "${ITEM}")
            file(GLOB_RECURSE FOUND "${ITEM}/*.java")
            list(APPEND SOURCES ${FOUND})
        else()
            list(APPEND SOURCES "${ITEM}")
        endif()
    endforeach()
    set(OPTIONS)
    if(CASE_CLASSPATH)
        list(JOIN CASE_CLASSPATH "${CP_SEPARATOR}" PATHS)
        string(REPLACE ";" "\\;" PATHS "${PATHS}")
        list(APPEND OPTIONS -cp "${PATHS}")
    endif()
    if(CASE_SOURCEPATH)
        list(JOIN CASE_SOURCEPATH "${CP_SEPARATOR}" PATHS)
        string(REPLACE ";" "\\;" PATHS "${PATHS}")
        list(APPEND OPTIONS -sourcepath "${PATHS}" -implicit:class)
    endif()
    execute_process(COMMAND "${JAVAC}" -J-Xmx512m --release 25 -encoding UTF-8 -proc:none -nowarn
        ${OPTIONS} -d "${CLASSES}" ${SOURCES}
        TIMEOUT 120 RESULT_VARIABLE RESULT OUTPUT_VARIABLE OUTPUT ERROR_VARIABLE ERROR)
    if(RESULT EQUAL 0)
        set(RUNTIME "${CLASSES}" ${CASE_CLASSPATH})
        list(JOIN RUNTIME "${CP_SEPARATOR}" RUNTIME)
        execute_process(COMMAND "${JAVA}" -Xmx256m "-Djava.io.tmpdir=${CLASSES}/tmp" "-Dphone.peer.test.files=${CLASSES}/files" -cp "${RUNTIME}" "${CLASS}" ${CASE_ARGS}
            WORKING_DIRECTORY "${CLASSES}" TIMEOUT 60 RESULT_VARIABLE RESULT OUTPUT_VARIABLE OUTPUT ERROR_VARIABLE ERROR)
    endif()
    if(RESULT EQUAL 0)
        message(STATUS "${NAME}: passed ${OUTPUT}")
        set(PASSED ${PASSED} "${NAME}" PARENT_SCOPE)
    else()
        message(STATUS "${NAME}: failed ${RESULT}\n${OUTPUT}\n${ERROR}")
        set(FAILED ${FAILED} "${NAME}" PARENT_SCOPE)
    endif()
endfunction()
check(com.voyemu.prepare.PassionAmbientLightTest
    FILES "${T}/fixtures/passion-ambient-light" "${WINDOW}/PassionAmbientLight.java")
check(com.voyemu.prepare.PassionBluetoothVolumeTest
    FILES "${T}/fixtures/passion-bluetooth-volume" "${WINDOW}/PassionBluetoothVolume.java")
check(com.voyemu.prepare.PassionOneKeyMuteTest
    FILES "${T}/fixtures/passion-onekey-mute" "${WINDOW}/PassionOneKeyMute.java")
check(com.voyemu.prepare.SyntheticPhonePeerTest
    FILES "${COMMON}/components/bluetooth/src/SyntheticPhonePeer.java")
check(com.voyemu.prepare.SyntheticPhonePeerJournalConcurrencyTest
    FILES "${COMMON}/components/bluetooth/src/SyntheticPhonePeer.java")
# The OEM-shaped test bases of fixture/oem replace the stub-cls declarations they double.
file(GLOB_RECURSE COMMON_BLUETOOTH "${COMMON}/components/bluetooth/src/*.java")
list(FILTER COMMON_BLUETOOTH EXCLUDE REGEX "/stub-cls/com/qinggan/bluetooth/(profile/(BTAdapter|BluetoothCall|A2dp|BTDevice|SimpleHfpCallback|SimplePbapCallback)|BTDeviceManager|bean/(BTContactItem|BTPhoneNumber))\\.java$")
check(com.voyemu.prepare.SyntheticPhonePeerCallbacksTest
    ARGS "${WORK}/SyntheticPhonePeerCallbacksTest"
    CLASSPATH "${PLATFORM}" SOURCEPATH "${ROOT}/src/prepare/java"
    FILES "${T}/fixtures/phone-peer-process/android" "${T}/fixtures/phone-peer-process/com"
        "${T}/fixtures/phone-peer-process/org" "${T}/fixtures/phone-pbap-race/com"
        "${T}/fixtures/phone-peer-process/fixture/oem" ${COMMON_BLUETOOTH})
check(com.voyemu.prepare.PeerConfigurationTest
    CLASSPATH "${PLATFORM}" SOURCEPATH "${ROOT}/src/prepare/java"
    FILES "${T}/fixtures/phone-peer-process/android" "${T}/fixtures/phone-peer-process/com"
        "${T}/fixtures/phone-peer-process/org" "${COMMON}/components/bluetooth/src/SyntheticPhonePeer.java"
        "${COMMON}/components/bluetooth/src/PeerConfiguration.java")
check(com.voyemu.input.FreeKeyInputSessionTest
    SOURCEPATH "${T}/free-key-input" "${COMMON11}/components/wheel-input/src")
check(com.voyemu.input.FreeKeySubmissionTest
    SOURCEPATH "${T}/free-key-input" "${COMMON11}/components/wheel-input/src")
check(com.voyemu.input.FreeKeyInputProviderTest
    SOURCEPATH "${T}/free-key-input" "${COMMON11}/components/wheel-input/src")
check(com.voyemu.input.FreeWheelCancellationPolicyTest
    SOURCEPATH "${T}/free-wheel-reflection" "${COMMON11}/components/wheel-platform/src")
check(com.voyemu.input.FreeWheelVolumeTest
    SOURCEPATH "${T}/free-wheel-reflection" "${COMMON11}/components/wheel-platform/src")
check(com.voyemu.input.FreeWheelIngressTest
    SOURCEPATH "${T}/free-wheel-ingress" "${COMMON11}/components/wheel-platform/src" "${COMMON11}/components/wheel-input/src")
check(com.voyemu.input.PhoneControlProviderTest
    SOURCEPATH "${T}/phone-provider" "${A9}/patches/phone-provider/src")
check(com.voyemu.input.PhonePeerProviderTest
    SOURCEPATH "${T}/phone-peer-provider" "${A9}/patches/phone-provider/src")
check(com.voyemu.input.PhonePeerProviderSettingsTest
    SOURCEPATH "${T}/phone-peer-provider" "${T}/phone-provider" "${F611}/patches/phone-provider/src")
check(com.voyemu.input.WheelInputSessionTest
    FILES "${COMMON09}/components/oem-services/src/com/voyemu/input/WheelInputSession.java")
check(com.voyemu.oem.CarSignalStubTest
    FILES "${T}/fixtures/carsignal" "${ROOT}/profiles/common/components/carsignal/src")
check(com.voyemu.oem.TBoxStubTest
    FILES "${T}/fixtures/carsignal" "${ROOT}/profiles/common/components/tbox/src")
check(com.qinggan.audiopolicy.AudioPolicyStubServiceTest
    FILES "${T}/fixtures/audiopolicy-stub" "${COMMON09}/components/audiopolicy/src/compile-only"
        "${COMMON09}/components/audiopolicy/src/com/qinggan/audiopolicy/AudioPolicyStubService.java")
# The qg.power_manager stub of each Free platform with its OEM interface declarations.
foreach(POWER "${COMMON09}/components/oem-services" "${COMMON11}/components/oem-power")
    check(com.voyemu.oem.PowerManagerStubTest
        FILES "${T}/fixtures/oem-power" "${ROOT}/profiles/common/components/oem-power/src"
            "${POWER}/src/com/voyemu/oem/PowerManagerStub.java"
            "${POWER}/src/compile-only/com/qinggan/power/IPowerManagerListener.java"
            "${POWER}/src/compile-only/com/qinggan/system/IPowerManagerService.java")
endforeach()
check(com.voyemu.output.PassionNavigationReadyTest
    CLASSPATH "${PLATFORM}" SOURCEPATH "${PASSION}/patches/passion-api30-navigation-ready/src")
check(com.voyemu.output.SecondaryDisplayTargetTest SOURCEPATH "${PASSION}/components/bootstrap/src")
# The car signal ABI check reads the A9 donor, the A11 donors and the A11 clients of the interface
# from the resolved originals of their profiles, without a substituted or imported fallback.
if(TEST_OEM)
select_originals("free-09-chinese-20260106-6.0.3")
set(A9_ORIGINALS "${DIRECTORY}")
select_originals("free-11-chinese-20250710-6.11.1")
set(F611_ORIGINALS "${DIRECTORY}")
set(CARSIGNAL_ORIGINALS
    "${A9_ORIGINALS}/QGIME.apk"
    "${F611_ORIGINALS}/MusicConcate.apk"
    "${F731_ORIGINALS}/MusicConcate.apk"
    "${F611_ORIGINALS}/Setting.apk"
    "${F731_ORIGINALS}/framework/QGVehicle.jar")
set(CARSIGNAL_MISSING)
foreach(ORIGINAL IN LISTS CARSIGNAL_ORIGINALS)
    if(NOT EXISTS "${ORIGINAL}")
        list(APPEND CARSIGNAL_MISSING "${ORIGINAL}")
    endif()
endforeach()
if(CARSIGNAL_MISSING)
    if(ORIGINALS_SELECTED)
        message(STATUS "CarSignalAbiTest skipped, no verified external source of: ${CARSIGNAL_MISSING}")
    else()
        message(FATAL_ERROR "CarSignalAbiTest requires OEM original ${CARSIGNAL_MISSING}")
    endif()
else()
    check(com.voyemu.oem.CarSignalAbiTest CLASSPATH ${JAVA_LIBRARIES}
        FILES "${T}/fixtures/carsignal" "${ROOT}/profiles/common/components/carsignal/src"
        ARGS ${CARSIGNAL_ORIGINALS})
endif()
endif()
# The ABI check reads the verified QGAPI and Launcher originals of the resolved 7.3.1 source.
if(TEST_OEM AND NOT F731_ABSENT)
if(EXISTS "${F731_ORIGINALS}/framework/QGAPI.jar" AND EXISTS "${F731_ORIGINALS}/Launcher.apk")
    check(com.voyemu.input.FreeWheelAbiTest CLASSPATH ${JAVA_LIBRARIES} "${PLATFORM}"
        SOURCEPATH "${ROOT}/src/prepare/java" ARGS "${ROOT}" "${F731_ORIGINALS}")
else()
    message(FATAL_ERROR "FreeWheelAbiTest requires OEM originals")
endif()
endif()
if(FAILED)
    message(FATAL_ERROR "Android double failures: ${FAILED}; diagnostics: ${WORK}")
endif()
message(STATUS "Android double checks passed: ${PASSED}")
file(REMOVE_RECURSE "${WORK}")
