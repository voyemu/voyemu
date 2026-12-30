# A private graph owns its scratch by default. An explicit workspace allows
# tmp/ beside build/, never a second graph sharing that same tmp/.
set(VOYEMU_WORK_DIR "" CACHE STRING "Absolute workspace containing build/ and tmp/")
set(voyemu_test_tmp "${CMAKE_BINARY_DIR}/tmp")
if(NOT VOYEMU_WORK_DIR STREQUAL "")
    file(TO_CMAKE_PATH "${VOYEMU_WORK_DIR}" workspace)
    file(REAL_PATH "${workspace}" resolved)
    cmake_path(GET resolved ROOT_PATH volume)
    if(NOT IS_ABSOLUTE "${workspace}" OR NOT workspace STREQUAL resolved
            OR resolved STREQUAL volume OR resolved STREQUAL voyemu_project_root
            OR resolved STREQUAL "${voyemu_project_root}/.local/work"
            OR NOT "${resolved}/build" STREQUAL CMAKE_BINARY_DIR OR IS_SYMLINK "${resolved}/build")
        message(FATAL_ERROR "Use an absolute private VOYEMU_WORK_DIR with -B <workspace>/build")
    endif()
    set(voyemu_test_tmp "${resolved}/tmp")
endif()
if(IS_SYMLINK "${voyemu_test_tmp}")
    message(FATAL_ERROR "Refusing linked test workspace: ${voyemu_test_tmp}")
endif()
if(BUILD_TESTING)
    file(MAKE_DIRECTORY "${voyemu_test_tmp}")
endif()

# Before project(): try_compile runs the Zig wrappers in disposable working
# directories. Use the same cache as Ninja in the parent build tree.
if("$ENV{ZIG_GLOBAL_CACHE_DIR}" STREQUAL "")
    set(ENV{ZIG_GLOBAL_CACHE_DIR} "${CMAKE_BINARY_DIR}/zig-cache")
endif()
if("$ENV{ZIG_LOCAL_CACHE_DIR}" STREQUAL "")
    set(ENV{ZIG_LOCAL_CACHE_DIR} "$ENV{ZIG_GLOBAL_CACHE_DIR}")
endif()
