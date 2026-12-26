# Shared selection of the NXP originals directory for the NXP preparation checks: the same
# explicit OEM input selection as profile_originals_directory in the preparation tools and the
# OEM preparation cases of src/prepare/test/java/oem/run.cmake and src/prepare/test/canbus/run.cmake
# through the shared helper select_originals.cmake:
# VOYEMU_ORIGINALS_DIR - the exact payload originals directory of one fetched profile, or
# VOYEMU_FETCH_ROOT - the fetched kit library holding <profile>/payload/originals.
# A selected kit must carry a matching fetch manifest; the executed tests verify the input pins.
# Without either selection the checks keep using the imported local originals of CI, and the OEM
# cases stay skipped when those imports are absent. An explicit selection is bound in place,
# never replaced by a fallback to the imported copies. The operator-selected root canonicalizes
# in the pinned input checks, so an ancestor link above the kit, such as /data, is accepted too.
# Expects ROOT (project root); sets NXP_ORIGINALS (the directory of the NXP profile, the imports
# without a selection when they are present, empty when the imports are absent) and
# NXP_ORIGINALS_SELECTED (whether an operator selection binds the directory).
set(NXP_PROFILE "free-09-chinese-20221230-nxp-rc45")
include("${ROOT}/src/prepare/test/select_originals.cmake")
select_originals("${NXP_PROFILE}")
set(NXP_ORIGINALS "${DIRECTORY}")
set(NXP_ORIGINALS_SELECTED "${ORIGINALS_SELECTED}")
if(EXTERNAL)
    set(NXP_KIT "${EXTERNAL_KIT}")
else()
    set(NXP_KIT "${FETCH_ROOT}/${NXP_PROFILE}")
endif()

if(NXP_ORIGINALS_SELECTED)
    if(NXP_ORIGINALS STREQUAL "" AND IS_DIRECTORY "${NXP_KIT}/payload/originals")
        # The selected library carries an unpacked kit that its manifest fails to verify; the
        # same cases as a present kit with a wrong or absent manifest fail instead of skipping.
        set(NXP_ORIGINALS "${NXP_KIT}/payload/originals")
    endif()
    if(NOT NXP_ORIGINALS STREQUAL "")
        if(NOT EXISTS "${NXP_KIT}/fetch.json")
            message(FATAL_ERROR "Fetch manifest of the selected kit required: ${NXP_KIT}/fetch.json")
        endif()
        file(READ "${NXP_KIT}/fetch.json" NXP_FETCH_SPEC)
        string(JSON NXP_FETCH_SCHEMA GET "${NXP_FETCH_SPEC}" schema)
        string(JSON NXP_FETCH_FORMAT GET "${NXP_FETCH_SPEC}" format)
        string(JSON NXP_FETCH_PROFILE GET "${NXP_FETCH_SPEC}" profile)
        if(NOT NXP_FETCH_SCHEMA STREQUAL "1"
                OR NOT NXP_FETCH_FORMAT STREQUAL "voyemu-prepared-profile"
                OR NOT NXP_FETCH_PROFILE STREQUAL "${NXP_PROFILE}")
            message(FATAL_ERROR "Selected kit is not this profile: ${NXP_KIT}")
        endif()
        if(NOT IS_DIRECTORY "${NXP_ORIGINALS}")
            message(FATAL_ERROR "Originals of the selected kit required: ${NXP_ORIGINALS}")
        endif()
    endif()
else()
    if(NOT IS_DIRECTORY "${NXP_ORIGINALS}")
        set(NXP_ORIGINALS "")
    endif()
endif()
