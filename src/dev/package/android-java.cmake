# Builds android-java.zip, the guest Java and component resources of the profiles, into the new
# directory OUTPUT: javac of the pinned JDK compiles the helper sources, GuestJavaRecipe compiles
# every guest Java unit and the UI observer with javac and D8 and links the resources of every APK
# component with aapt2, and the ZIP packer packs the tree. The java workflow runs this
# recipe, and a developer runs it to test a changed guest source or resource before the asset is
# published. LOCAL=ON also includes the profiles marked local, for an asset that is used only on the
# developer's machine. No OEM input is read.
#
# The JDK and 7-Zip are the linuxBuild pins of src/app/toolchain.json, installed by
# `cmake -P src/dev/toolchains/install.cmake`; the Maven libraries, the build tools with aapt2, D8
# and apksigner and android.jar are the source-fixture inputs of the linux CI set under
# .local/toolchains (pinned JARs, Android platform and native SDK). The recipe runs on Linux x64.
#
# Usage: cmake -DOUTPUT=<directory> [-DLOCAL=ON] -P src/dev/package/android-java.cmake
cmake_minimum_required(VERSION 3.19)

get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)

if(NOT CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "The android-java recipe runs on Linux x64")
endif()
if(NOT OUTPUT)
    message(FATAL_ERROR "Usage: cmake -DOUTPUT=<directory> [-DLOCAL=ON] -P src/dev/package/android-java.cmake")
endif()
get_filename_component(output "${OUTPUT}" ABSOLUTE)
if(EXISTS "${output}" OR IS_SYMLINK "${output}")
    message(FATAL_ERROR "OUTPUT already exists: ${output}")
endif()

file(READ "${root}/src/app/toolchain.json" pins)
string(JSON jdk GET "${pins}" developerTools linuxBuild jdk directory)
string(JSON build_tools GET "${pins}" sdk buildTools)
set(ROOT "${root}")
set(jdk "${root}/${jdk}")
if(MOUNTED_JAVA_INPUTS)
    set(sdk "${root}/.local/toolchains/java-sdk")
    set(MOUNTED_SDK_LIB "${sdk}/build-tools/${build_tools}/lib")
    set(MOUNTED_MAVEN "${root}/.local/toolchains/java/libraries")
    set(MOUNTED_PLATFORM "${sdk}/platforms/android-34/android.jar")
else()
    set(sdk "${root}/.local/toolchains/native-sdk")
endif()
set(ENV{JAVA_HOME} "${jdk}")
include("${root}/src/prepare/test/jdk.cmake")
include("${root}/src/prepare/test/java_source_dependencies.cmake")
prepare_android_platform(platform)
foreach(required IN ITEMS "${jdk}/bin/javac" "${jdk}/bin/java" "${sdk}/build-tools/${build_tools}/aapt2" "${platform}")
    if(NOT EXISTS "${required}" OR IS_SYMLINK "${required}")
        message(FATAL_ERROR "The android-java recipe needs ${required}")
    endif()
endforeach()

set(classes "${output}/classes")
set(tree "${output}/tree")
file(MAKE_DIRECTORY "${output}")

function(fail message)
    file(REMOVE_RECURSE "${output}")
    message(FATAL_ERROR "${message}")
endfunction()

set(classpath "${JAVA_SOURCE_CLASSPATH}")
file(GLOB_RECURSE sources "${root}/src/prepare/java/*.java")
list(SORT sources)
execute_process(COMMAND "${jdk}/bin/javac" -J-Xmx1g --release 25 -encoding UTF-8 -proc:none -nowarn
    -cp "${classpath}" -d "${classes}" ${sources}
    RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT result EQUAL 0)
    fail("javac of the helper sources failed: ${out}${err}")
endif()

set(local)
if(LOCAL)
    set(local local)
endif()
# The recipe output goes to the console of the caller; the workflow retries on HTTP 429 of a pinned
# external source.
execute_process(COMMAND "${jdk}/bin/java" -Xmx1g -cp "${classes}:${classpath}"
    com.voyemu.prepare.GuestJavaRecipe "${root}" "${sdk}" "${tree}" --platform "${platform}" ${local}
    RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    fail("GuestJavaRecipe failed: ${result}")
endif()

execute_process(COMMAND "${CMAKE_COMMAND}" "-DINPUT=${tree}/android-java" "-DOUTPUT=${output}/android-java.zip"
    -P "${root}/src/dev/package/zip.cmake"
    RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT result EQUAL 0)
    fail("Packing android-java.zip failed: ${out}${err}")
endif()
file(REMOVE_RECURSE "${classes}" "${tree}")
file(SHA256 "${output}/android-java.zip" sha256)
message(STATUS "android-java.zip ${sha256}")
