cmake_minimum_required(VERSION 3.22)
get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../.." ABSOLUTE)
include("${ROOT}/src/prepare/test/workspace.cmake")
include("${ROOT}/src/prepare/test/jdk.cmake")
include("${ROOT}/src/prepare/test/nxp_originals.cmake")
# Without an explicit OEM selection Run.java runs the OEM cases only when the imported local
# originals exist; the selected kit of the operator passes its originals in place, labeled the
# same way as the OEM preparation cases, and the cases then run from that kit.
set(NXP_SOURCE_ARGUMENT)
if(NOT NXP_ORIGINALS STREQUAL "")
    set(NXP_SOURCE_ARGUMENT "${NXP_PROFILE}::${NXP_ORIGINALS}")
endif()
execute_process(COMMAND "${JAVA}" "${CMAKE_CURRENT_LIST_DIR}/Run.java" "${ROOT}" ${NXP_SOURCE_ARGUMENT}
    TIMEOUT 120 RESULT_VARIABLE RESULT OUTPUT_VARIABLE OUTPUT ERROR_VARIABLE ERROR)
if(NOT RESULT EQUAL 0)
    message(FATAL_ERROR "NXP phone contracts: ${RESULT} ${OUTPUT} ${ERROR}")
endif()
message(STATUS "${OUTPUT}")
