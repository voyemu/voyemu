cmake_minimum_required(VERSION 3.19)
# Reads only the tool pins consumed directly by the workflows.
set(asset_pin_document "src/app/toolchain.json")
if(NOT PIN STREQUAL "linux-jdk-directory")
    message(FATAL_ERROR "Expected a supported workflow pin")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/asset-pin-json.cmake")
read_asset_pin_document("${asset_pin_document}" framed)

function(read_tool_directory output tool)
    read_asset_pin_string(directory developerTools linuxBuild "${tool}" directory)
    if(NOT directory MATCHES "^\\.local/toolchains/[A-Za-z0-9][A-Za-z0-9._+-]*$")
        message(FATAL_ERROR "Expected a relative Linux ${tool} toolchain directory")
    endif()
    set("${output}" "${directory}" PARENT_SCOPE)
endfunction()

read_tool_directory(result jdk)
execute_process(COMMAND "${CMAKE_COMMAND}" -E echo "${result}" COMMAND_ERROR_IS_FATAL ANY)
