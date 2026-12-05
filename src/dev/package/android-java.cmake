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
# .local/toolchains/java/libraries and .local/toolchains/java-sdk. The recipe runs on Linux x64.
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
string(JSON compile_sdk GET "${pins}" sdk compileSdk)
set(jdk "${root}/${jdk}")
set(sdk "${root}/.local/toolchains/java-sdk")
set(libraries "${root}/.local/toolchains/java/libraries")
foreach(required IN ITEMS "${jdk}/bin/javac" "${jdk}/bin/java" "${sdk}/build-tools/${build_tools}/aapt2"
                          "${sdk}/build-tools/${build_tools}/lib/d8.jar"
                          "${sdk}/platforms/android-${compile_sdk}/android.jar")
    if(NOT EXISTS "${required}")
        message(FATAL_ERROR "The android-java recipe needs ${required}")
    endif()
endforeach()
file(GLOB library_jars "${libraries}/*.jar")
if(NOT library_jars)
    message(FATAL_ERROR "The android-java recipe needs the Maven libraries in ${libraries}")
endif()

set(classes "${output}/classes")
set(tree "${output}/tree")
file(MAKE_DIRECTORY "${output}")

function(fail message)
    file(REMOVE_RECURSE "${output}")
    message(FATAL_ERROR "${message}")
endfunction()

set(classpath "${libraries}/*:${sdk}/build-tools/${build_tools}/lib/*")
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
    com.voyemu.prepare.GuestJavaRecipe "${root}" "${sdk}" "${tree}" ${local}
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
