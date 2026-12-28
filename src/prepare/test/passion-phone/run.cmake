cmake_minimum_required(VERSION 3.29)
get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../.." ABSOLUTE)
include("${ROOT}/src/prepare/test/jdk.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../java_source_dependencies.cmake")
string(RANDOM LENGTH 12 ALPHABET 0123456789abcdef TOKEN)
include("${ROOT}/src/prepare/test/workspace.cmake")
set(JOB "${prepare_tmp}/passion-phone-test-${TOKEN}")
set(WORK "${JOB}/work")
set(LOG "${JOB}/check.log")
file(MAKE_DIRECTORY "${WORK}")
file(WRITE "${LOG}" "Passion phone canonical source checks\n")
function(check LABEL)
    execute_process(COMMAND ${ARGN} TIMEOUT 90 RESULT_VARIABLE RESULT OUTPUT_VARIABLE OUTPUT ERROR_VARIABLE ERROR)
    file(APPEND "${LOG}" "${LABEL}\n${OUTPUT}${ERROR}\n")
    if(NOT RESULT EQUAL 0)
        message(FATAL_ERROR "${LABEL}: ${OUTPUT}${ERROR}; retained ${WORK}; log ${LOG}")
    endif()
    message(STATUS "${LABEL}: ${OUTPUT}")
endfunction()
set(PROFILE "${ROOT}/profiles/passion-11-russian-20260403-2.1.4.80")
set(SOURCE "${PROFILE}/components/phone/src")
set(TEST "${PROFILE}/components/phone/test")
set(COMPILE "${JAVAC}" -J-XX:ActiveProcessorCount=1 -J-Xmx512m -encoding UTF-8)
set(RUN "${JAVA}" -XX:ActiveProcessorCount=1 -Xmx512m)
check("model compile" ${COMPILE} --release 8 -d "${WORK}/model"
    "${SOURCE}/com/voyemu/passion/phone/PassionSyntheticPhone.java" "${TEST}/PassionSyntheticPhoneTest.java")
check("model" ${RUN} -cp "${WORK}/model" com.voyemu.passion.phone.PassionSyntheticPhoneTest)
file(GLOB_RECURSE ACCOUNT_STUBS "${TEST}/account/*.java")
check("account compile" ${COMPILE} --release 8 -d "${WORK}/account" ${ACCOUNT_STUBS}
    "${SOURCE}/com/voyemu/passion/phone/PassionPhoneAccount.java" "${TEST}/PassionPhoneAccountTest.java")
check("account" ${RUN} -cp "${WORK}/account" com.voyemu.passion.phone.PassionPhoneAccountTest)
check("missing method compile" ${COMPILE} --release 8 -d "${WORK}/missing"
    "${TEST}/account/android/telecom/PhoneAccount.java" "${TEST}/account/android/telecom/PhoneAccountHandle.java"
    "${TEST}/account-missing/android/telecom/TelecomManager.java"
    "${SOURCE}/com/voyemu/passion/phone/PassionPhoneAccount.java" "${TEST}/PassionPhoneMissingMethodTest.java")
check("missing method" ${RUN} -cp "${WORK}/missing" com.voyemu.passion.phone.PassionPhoneMissingMethodTest)
file(GLOB_RECURSE PROVIDER_STUBS "${TEST}/provider/*.java")
set(COMMON "${ROOT}/src/prepare/test/phone-provider")
check("provider compile" ${COMPILE} --release 25 -d "${WORK}/provider" ${PROVIDER_STUBS}
    "${COMMON}/android/content/ContentProvider.java" "${COMMON}/android/content/ContentValues.java"
    "${COMMON}/android/database/Cursor.java" "${COMMON}/android/net/Uri.java"
    "${COMMON}/android/os/Looper.java" "${COMMON}/android/os/Handler.java" "${COMMON}/android/os/Process.java"
    "${COMMON}/org/json/JSONObject.java"
    "${SOURCE}/com/voyemu/input/PhoneControlProvider.java" "${TEST}/com/voyemu/input/PhoneControlProviderTest.java")
check("provider" ${RUN} -cp "${WORK}/provider" com.voyemu.input.PhoneControlProviderTest)
set(PLATFORM "${ROOT}/.local/toolchains/java-sdk/platforms/android-34/android.jar")
if(NOT EXISTS "${PLATFORM}")
    message(FATAL_ERROR "Prepared SDK required: ${PLATFORM}; retained ${JOB}")
endif()
file(GLOB_RECURSE ANDROID_SOURCES "${SOURCE}/*.java" "${PROFILE}/patches/passion-api30-phone/src/*.java")
check("Android SDK compile" ${COMPILE} --release 8 -cp "${PLATFORM}" -d "${WORK}/sdk" ${ANDROID_SOURCES})
file(GLOB_RECURSE CLASS_FILES "${WORK}/sdk/*.class")
file(MAKE_DIRECTORY "${WORK}/dex")
check("Android D8" ${RUN} -cp "${JAVA_SOURCE_CLASSPATH}" com.android.tools.r8.D8 --min-api 30 --lib "${PLATFORM}" --output "${WORK}/dex" ${CLASS_FILES})
set(AAPT2 "${ROOT}/.local/toolchains/native-sdk/build-tools/36.1.0/aapt2")
if(WIN32)
    string(APPEND AAPT2 ".exe")
endif()
if(NOT EXISTS "${AAPT2}")
    message(FATAL_ERROR "Prepared SDK required: ${AAPT2}; retained ${JOB}")
endif()
check("Android manifest" "${AAPT2}" link -I "${PLATFORM}" --manifest "${PROFILE}/components/phone/AndroidManifest.xml" -o "${WORK}/manifest.apk")
check("guard compile" ${COMPILE} --release 25 -cp "${JAVA_SOURCE_CLASSPATH}" -sourcepath "${ROOT}/src/prepare/java" -d "${WORK}/guard"
    "${ROOT}/src/prepare/test/java/com/voyemu/prepare/PassionPhoneGuardTest.java"
    "${ROOT}/src/prepare/test/java/com/voyemu/prepare/PassionPhoneRecipeTest.java"
    "${ROOT}/src/prepare/test/java/com/voyemu/prepare/TestProfiles.java")
set(CLASSPATH "${WORK}/guard${CP_SEPARATOR}${JAVA_SOURCE_CLASSPATH}")
check("recipe and profile" ${RUN} -cp "${CLASSPATH}" com.voyemu.prepare.PassionPhoneRecipeTest "${ROOT}")
# The OEM DEX guard reads LY_BtPhone of the Passion profile through the shared explicit OEM input
# selection (select_originals.cmake): the imported originals of CI without an operator selection,
# or the originals of the selected kit, bound in place without any fallback to the imports. A kit
# of another profile leaves the OEM input absent, and the check skips instead of substituting.
include("${ROOT}/src/prepare/test/select_originals.cmake")
select_originals("passion-11-russian-20260403-2.1.4.80")
set(OEM "${DIRECTORY}/LY_BtPhone.apk")
if(DIRECTORY STREQUAL "")
    message(STATUS "OEM DEX guard skipped: no verified Passion originals of the selection")
elseif(NOT EXISTS "${OEM}")
    message(FATAL_ERROR "OEM inputs required: ${OEM}; retained ${JOB}")
else()
    check("OEM DEX guard" ${RUN} -cp "${CLASSPATH}" com.voyemu.prepare.PassionPhoneGuardTest "${OEM}")
endif()
file(REMOVE_RECURSE "${WORK}")
message(STATUS "Passion phone checks passed; log ${LOG}; VM/Telecom/UI acceptance remains separate")
