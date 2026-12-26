# Shared selection of the OEM originals directory for the preparation checks: the same explicit
# OEM input selection as profile_originals_directory in the preparation tools and the OEM
# preparation cases of src/prepare/test/java/oem/run.cmake:
# VOYEMU_ORIGINALS_DIR - the exact payload originals directory of one fetched profile, or
# VOYEMU_FETCH_ROOT - the fetched kit library holding <profile>/payload/originals.
# The operator-selected root canonicalizes in the pinned input checks, so an ancestor link above
# the kit, such as /data, is accepted too. A selected kit must carry a matching fetch manifest;
# the executed tests verify the input pins. Without either selection the checks keep using the
# imported local originals of CI, and the OEM cases stay skipped when those imports are absent.
# An explicit selection is bound in place, never replaced by a fallback to the imported copies.
# Expects ROOT (project root). Sets FETCH_ROOT, EXTERNAL (the selected originals directory),
# EXTERNAL_PROFILE, EXTERNAL_KIT, ORIGINALS_SELECTED (whether an operator selection binds the
# directories, even when the selected library carries no kit of a requested profile) and the
# function select_originals(PROFILE): DIRECTORY (the originals directory of the profile, empty
# when the selection binds no verified source of it) and EXTERNAL_SELECTED (whether DIRECTORY
# comes from the operator-selected kit and is pinned by its fetch manifest).

set(FETCH_ROOT "$ENV{VOYEMU_FETCH_ROOT}")
set(EXTERNAL)
set(EXTERNAL_PROFILE)
set(EXTERNAL_KIT)
set(EXTERNAL_SELECTED)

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
    set(ORIGINALS_SELECTED YES)
elseif(NOT FETCH_ROOT STREQUAL "")
    if(NOT IS_DIRECTORY "${FETCH_ROOT}")
        message(FATAL_ERROR "Fetch root directory required: ${FETCH_ROOT}")
    endif()
    set(ORIGINALS_SELECTED YES)
else()
    set(ORIGINALS_SELECTED NO)
endif()

# The originals directory of one profile: the imported copies without an explicit selection, or
# the payload originals of the operator-selected kit. A kit whose fetch manifest names another
# profile is a substitution, not a source: its cases stay skipped, and the imported copies are
# never used in place of a selection. Sets DIRECTORY (empty when the profile has no verified
# external source) and EXTERNAL_SELECTED (whether the directory comes from an operator-selected
# kit and is pinned by its fetch manifest).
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
