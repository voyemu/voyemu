# Use only the candidate pins and a fresh offline cache in the private executor checkout.
cmake_minimum_required(VERSION 3.29)
get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
if(NOT KIND OR NOT IS_ABSOLUTE "${INPUT}" OR NOT PARALLEL OR NOT CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "Expected KIND, absolute INPUT and PARALLEL on Linux")
endif()
get_filename_component(work "${INPUT}" DIRECTORY)
set(build "${work}/acceptance")
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${root}/src/app" -B "${build}" -G Ninja
    "-DCMAKE_TOOLCHAIN_FILE=${root}/src/dev/toolchains/zig-linux-x64.cmake" -DBUILD_TESTING=ON -DVOYEMU_BUILD_GRAPHICS=OFF
    COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${build}" --target asset_candidate_test --parallel "${PARALLEL}" COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${build}/asset_candidate_test" "${root}" "${KIND}" "${INPUT}" COMMAND_ERROR_IS_FATAL ANY)
