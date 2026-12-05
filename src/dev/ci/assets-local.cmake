# Builds each asset kind of the list KIND with the recipe of src/dev/ci/asset-build.cmake into
# .local/build/<kind>/asset, which it replaces, and runs AssetPins local with the pinned JDK of the host: the pins of
# each kind name the release that the assets workflow publishes for the same inputs, and
# .local/build/assets/SHA256SUMS lists the local files for the launcher of the source checkout. Rebuild the launcher
# afterwards. An empty KIND only removes the list.
# Usage: cmake -DKIND=<kind>[;<kind>...] [-DPARALLEL=<jobs>] -P src/dev/ci/assets-local.cmake
cmake_minimum_required(VERSION 3.19)

get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)

if(NOT PARALLEL)
    set(PARALLEL 3)
endif()
file(READ "${root}/src/app/toolchain.json" pins)
if(CMAKE_HOST_WIN32)
    set(host windowsBuild)
elseif(CMAKE_HOST_APPLE)
    set(host macosBuild)
else()
    set(host linuxBuild)
endif()
string(JSON jdk GET "${pins}" developerTools ${host} jdk directory)
set(java "${root}/${jdk}")
if(CMAKE_HOST_APPLE)
    # The macOS archive wraps the JDK home in Contents/Home.
    string(APPEND java "/Contents/Home")
endif()
string(APPEND java "/bin/java")
if(CMAKE_HOST_WIN32)
    string(APPEND java ".exe")
endif()
if(NOT EXISTS "${java}")
    message(FATAL_ERROR "${java} not found; install the developerTools.${host}.jdk pin from src/app/toolchain.json")
endif()

foreach(kind IN LISTS KIND)
    set(output "${root}/.local/build/${kind}/asset")
    file(REMOVE_RECURSE "${output}")
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DKIND=${kind}" "-DOUTPUT=${output}" "-DPARALLEL=${PARALLEL}"
                            -P "${root}/src/dev/ci/asset-build.cmake"
                    WORKING_DIRECTORY "${root}" COMMAND_ERROR_IS_FATAL ANY)
endforeach()
execute_process(COMMAND "${java}" "${root}/src/dev/ci/AssetPins.java" "${root}" local ${KIND}
                WORKING_DIRECTORY "${root}" COMMAND_ERROR_IS_FATAL ANY)
