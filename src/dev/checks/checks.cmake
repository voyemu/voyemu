# Runs the Java checks of src/dev/checks on the project and fails after all of them ran when any
# reported a finding; the lint target and the Lint job of CI run it. JAVA is the java launcher of
# JDK 25, java from PATH when empty.
# Usage: cmake [-DJAVA=<java>] -P src/dev/checks/checks.cmake
cmake_minimum_required(VERSION 3.19)
get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
if(NOT JAVA)
    set(JAVA java)
endif()
set(failed)
foreach(check IN ITEMS EditorConfigCheck CheckDocs CheckProfileIds CheckProfileDuplicates
                       CheckFirmwareNames CheckPins CheckPlatformMacros CheckReleaseVersion)
    execute_process(COMMAND "${JAVA}" "src/dev/checks/${check}.java" .
                    WORKING_DIRECTORY "${root}" RESULT_VARIABLE result)
    if(NOT result EQUAL 0)
        list(APPEND failed "${check}")
    endif()
endforeach()
if(failed)
    list(JOIN failed ", " failed)
    message(FATAL_ERROR "Checks with findings: ${failed}")
endif()
