# Builds the files of one asset kind of src/dev/ci/assets.json into the new directory OUTPUT with the recipe of
# that kind. The workflows of the assets workflow run it twice and compare both copies; assets-local.cmake runs it
# once for a developer. A recipe that runs a test executable of the launcher sources builds it in the build
# directory beside OUTPUT with PARALLEL jobs, 3 by default. The Java recipes, android-java and the development
# kernels run on Linux x64; a kernel kind builds the recipe that its "kernel" member in src/dev/ci/assets.json
# names in .local/build/kernel/work with the toolchain set of the kind name, which for an API 30 recipe extracts
# the kernel and ramdisk of the emulator image into .local/build/kernel/base.
# Usage: cmake -DKIND=<kind> -DOUTPUT=<directory> [-DPARALLEL=<jobs>] -P src/dev/ci/asset-build.cmake
cmake_minimum_required(VERSION 3.19)

get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)

if(NOT KIND OR NOT OUTPUT)
    message(FATAL_ERROR "Usage: cmake -DKIND=<kind> -DOUTPUT=<directory> [-DPARALLEL=<jobs>] -P src/dev/ci/asset-build.cmake")
endif()
get_filename_component(output "${OUTPUT}" ABSOLUTE)
if(EXISTS "${output}" OR IS_SYMLINK "${output}")
    message(FATAL_ERROR "OUTPUT already exists: ${output}")
endif()
get_filename_component(work "${output}" DIRECTORY)
if(NOT PARALLEL)
    set(PARALLEL 3)
endif()
file(READ "${root}/src/app/toolchain.json" pins)

function(run)
    execute_process(COMMAND ${ARGN} WORKING_DIRECTORY "${root}" COMMAND_ERROR_IS_FATAL ANY)
endfunction()

# The pinned JDK of Linux x64, which the Java recipes require.
function(linux_jdk output)
    if(NOT CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
        message(FATAL_ERROR "The ${KIND} recipe runs on Linux x64")
    endif()
    string(JSON directory GET "${pins}" developerTools linuxBuild jdk directory)
    set("${output}" "${root}/${directory}/bin" PARENT_SCOPE)
endfunction()

# Builds the test executable target of the launcher sources with the toolchain of the host and returns its path.
function(recipe_runner output target)
    if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
        set(toolchain zig-macos-arm64)
    elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Windows")
        set(toolchain zig-windows-x64)
    else()
        set(toolchain zig-linux-x64)
    endif()
    run("${CMAKE_COMMAND}" -S "${root}/src/app" -B "${work}/build" -G Ninja
        "-DCMAKE_TOOLCHAIN_FILE=${root}/src/dev/toolchains/${toolchain}.cmake" -DBUILD_TESTING=ON
        -DVOYEMU_BUILD_CLUSTER=OFF)
    run("${CMAKE_COMMAND}" --build "${work}/build" --target "${target}" --parallel "${PARALLEL}")
    if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Windows")
        set(target "${target}.exe")
    endif()
    set("${output}" "${work}/build/${target}" PARENT_SCOPE)
endfunction()

if(KIND STREQUAL "android-java")
    run("${CMAKE_COMMAND}" "-DOUTPUT=${output}" -P "${root}/src/dev/package/android-java.cmake")
elseif(KIND STREQUAL "android-native")
    recipe_runner(runner native_component_test)
    run("${runner}" --recipe "${root}" "${output}" --online)
elseif(KIND STREQUAL "e2fs-helpers")
    string(JSON count LENGTH "${pins}" e2fsprogs helpers)
    math(EXPR last "${count} - 1")
    foreach(index RANGE ${last})
        string(JSON target MEMBER "${pins}" e2fsprogs helpers ${index})
        run("${CMAKE_COMMAND}" "-DVOYEMU_E2FS_TARGET=${target}" "-DVOYEMU_E2FS_OUTPUT=${output}"
            -P "${root}/src/app/prepare/e2fsprogs_build.cmake")
    endforeach()
elseif(KIND STREQUAL "java-helper")
    linux_jdk(jdk)
    run("${jdk}/javac" --release 25 -d "${work}/recipe" "${root}/src/prepare/java/com/voyemu/prepare/Json.java"
        "${root}/src/prepare/JavaHelperBuild.java")
    run("${jdk}/java" -cp "${work}/recipe" com.voyemu.prepare.JavaHelperBuild asset "${root}"
        "${root}/.local/toolchains/java/libraries" "${output}")
elseif(KIND STREQUAL "java-runtime")
    linux_jdk(jdk)
    run("${jdk}/javac" --release 25 -d "${work}/recipe" "${root}/src/prepare/java/com/voyemu/prepare/Json.java"
        "${root}/src/prepare/JavaRuntimeBuild.java")
    run("${jdk}/java" -cp "${work}/recipe" com.voyemu.prepare.JavaRuntimeBuild "${root}" "${work}/downloads"
        "${output}")
elseif(KIND MATCHES "^kernel-")
    linux_jdk(jdk)
    get_filename_component(jdk "${jdk}" DIRECTORY)
    set(ENV{JAVA_HOME} "${jdk}")
    file(READ "${root}/src/dev/ci/assets.json" assets)
    string(JSON kernel GET "${assets}" kinds "${KIND}" kernel)
    set(recipe "profiles/common-${kernel}/components/kernel")
    file(READ "${root}/${recipe}/component.json" component)
    string(JSON type GET "${component}" kind)
    if(type STREQUAL "development-kernel-variant")
        # A variant builds the source of its base recipe.
        string(JSON base GET "${component}" base)
        file(READ "${root}/profiles/${base}/components/kernel/component.json" component)
    endif()
    string(JSON api GET "${component}" android_api)
    set(workspace "${root}/.local/build/kernel/work")
    set(images "")
    if(api EQUAL 30)
        set(images "${root}/.local/build/kernel/base")
    endif()
    file(REMOVE_RECURSE "${workspace}")
    set(tool bash "${root}/src/prepare/kernel/kernel-tool.sh" "${recipe}")
    run(${tool} prepare "${root}" "${workspace}" ${images})
    run(${tool} build "${root}" "${workspace}" "${PARALLEL}")
    run(${tool} publish "${root}" "${workspace}")
    file(READ "${workspace}/development-kernel.json" descriptor)
    string(JSON sha GET "${descriptor}" sha256)
    set(published "${root}/.local/profiles/common/development-kernel/${sha}")
    file(MAKE_DIRECTORY "${output}")
    file(COPY_FILE "${published}/Image" "${output}/Image")
    file(COPY_FILE "${published}/build.json" "${output}/build.json")
    file(COPY_FILE "${workspace}/development-kernel.json" "${output}/development-kernel.json")
elseif(KIND STREQUAL "qnx-guest")
    recipe_runner(runner qnx_guest_build_test)
    run("${runner}" --recipe "${root}" "${output}")
elseif(KIND STREQUAL "uncrustify")
    # Each pinned host names its binary by the file of its URL.
    string(JSON count LENGTH "${pins}" developerTools uncrustify binaries)
    math(EXPR last "${count} - 1")
    foreach(index RANGE ${last})
        string(JSON target MEMBER "${pins}" developerTools uncrustify binaries ${index})
        string(JSON url GET "${pins}" developerTools uncrustify binaries "${target}" url)
        get_filename_component(file "${url}" NAME)
        run("${CMAKE_COMMAND}" "-DVOYEMU_UNCRUSTIFY_TARGET=${target}" "-DVOYEMU_UNCRUSTIFY_OUTPUT=${output}/${file}"
            -P "${root}/src/dev/format/uncrustify.cmake")
    endforeach()
else()
    message(FATAL_ERROR "Unknown asset kind ${KIND}")
endif()
