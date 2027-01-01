# Runs src/dev/toolchains/install.cmake against a private root with local file:// archives: a wrapped
# archive loses its top-level directory, an unwrapped one keeps its layout, a file pin lands at its
# name, a repeated run downloads nothing and a SHA-256 mismatch installs nothing. The wrapper
# pinned-download.cmake of shell and PowerShell steps downloads a pin, refuses a mismatch and leaves the
# check of an empty SHA-256 to its caller.
# Usage: cmake -DWORK=<empty directory> -P src/dev/toolchains/install.test.cmake
cmake_minimum_required(VERSION 3.19)

get_filename_component(source_root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
if(NOT WORK)
    message(FATAL_ERROR "WORK is required")
endif()
file(REMOVE_RECURSE "${WORK}")
set(root "${WORK}/root")
file(MAKE_DIRECTORY "${root}/src/app" "${root}/src/dev/toolchains" "${WORK}/inputs")
foreach(script install.cmake download.cmake pinned-download.cmake)
    configure_file("${source_root}/src/dev/toolchains/${script}" "${root}/src/dev/toolchains/${script}"
                   COPYONLY)
endforeach()

# A wrapped archive: one top-level directory with bin/zig inside.
file(MAKE_DIRECTORY "${WORK}/inputs/wrapped/zig-wrapper/bin")
file(WRITE "${WORK}/inputs/wrapped/zig-wrapper/bin/zig" "zig\n")
execute_process(COMMAND "${CMAKE_COMMAND}" -E tar cf "${WORK}/inputs/zig.tar.gz" --format=gnutar
                        zig-wrapper WORKING_DIRECTORY "${WORK}/inputs/wrapped" COMMAND_ERROR_IS_FATAL ANY)
# An unwrapped archive: the ninja binary alone.
file(MAKE_DIRECTORY "${WORK}/inputs/plain")
file(WRITE "${WORK}/inputs/plain/ninja" "ninja\n")
execute_process(COMMAND "${CMAKE_COMMAND}" -E tar cf "${WORK}/inputs/ninja.zip" --format=zip ninja
                        WORKING_DIRECTORY "${WORK}/inputs/plain" COMMAND_ERROR_IS_FATAL ANY)
file(WRITE "${WORK}/inputs/checkstyle.jar" "jar\n")

foreach(name zig.tar.gz ninja.zip checkstyle.jar)
    file(SHA256 "${WORK}/inputs/${name}" sha_${name})
endforeach()

if(CMAKE_HOST_WIN32)
    set(build windowsBuild)
elseif(CMAKE_HOST_APPLE)
    set(build macosBuild)
else()
    set(build linuxBuild)
endif()

function(write_pins zig_sha)
    set(url "file://${WORK}/inputs")
    file(WRITE "${root}/src/app/toolchain.json" "{\"developerTools\":{\"${build}\":{
\"zig\":{\"directory\":\".local/toolchains/zig\",\"url\":\"${url}/zig.tar.gz\",\"sha256\":\"${zig_sha}\"},
\"ninja\":{\"directory\":\".local/toolchains/ninja\",\"url\":\"${url}/ninja.zip\",\"sha256\":\"${sha_ninja.zip}\"}},
\"checkstyle\":{\"directory\":\".local/toolchains/checkstyle\",\"jar\":\"checkstyle.jar\",
\"url\":\"${url}/checkstyle.jar\",\"sha256\":\"${sha_checkstyle.jar}\"}}}\n")
endfunction()

function(install expect_success)
    execute_process(COMMAND "${CMAKE_COMMAND}" -DTOOLS=zig,ninja,checkstyle
                            -P "${root}/src/dev/toolchains/install.cmake"
                    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(expect_success AND NOT result EQUAL 0)
        message(FATAL_ERROR "Installation failed: ${output}${error}")
    elseif(NOT expect_success AND result EQUAL 0)
        message(FATAL_ERROR "Installation accepted a mismatched pin: ${output}")
    endif()
    set(log "${output}${error}" PARENT_SCOPE)
endfunction()

function(expect_file path content)
    if(NOT EXISTS "${root}/${path}")
        message(FATAL_ERROR "Missing ${path}")
    endif()
    file(READ "${root}/${path}" actual)
    if(NOT actual STREQUAL content)
        message(FATAL_ERROR "${path} differs")
    endif()
endfunction()

# A mismatched pin installs nothing and keeps no partial download.
write_pins("0000000000000000000000000000000000000000000000000000000000000000")
install(FALSE)
if(EXISTS "${root}/.local/toolchains/zig")
    message(FATAL_ERROR "A mismatched archive was installed")
endif()
file(GLOB partial "${root}/.local/toolchains/*.partial")
if(partial)
    message(FATAL_ERROR "A partial download was kept: ${partial}")
endif()

write_pins("${sha_zig.tar.gz}")
install(TRUE)
expect_file(.local/toolchains/zig/bin/zig "zig\n")
expect_file(.local/toolchains/ninja/ninja "ninja\n")
expect_file(.local/toolchains/checkstyle/checkstyle.jar "jar\n")
if(EXISTS "${root}/.local/toolchains/zig/zig-wrapper")
    message(FATAL_ERROR "The wrapper directory was kept")
endif()

if(EXISTS "${root}/.local/toolchains/downloads")
    message(FATAL_ERROR "Nested cache appeared")
endif()
# Even the first formatter transfer must respect the final store lock.
set(store "${root}/.local/toolchains")
if(CMAKE_HOST_WIN32)
    set(host win32-x64)
elseif(CMAKE_HOST_APPLE)
    set(host darwin-arm64)
else()
    set(host linux-x64)
endif()
file(READ "${root}/src/app/toolchain.json" pins)
string(JSON pins SET "${pins}" developerTools googleJavaFormat
       "{\"directory\":\".local/toolchains/format\",\"binary\":\"format\",\"binaries\":{\"${host}\":{\"url\":\"file://${WORK}/inputs/checkstyle.jar\",\"sha256\":\"${sha_checkstyle.jar}\"}}}")
file(WRITE "${root}/src/app/toolchain.json" "${pins}")
file(WRITE "${WORK}/formatter-sentinel" "foreign-data")
file(CREATE_LINK "${WORK}/formatter-sentinel" "${store}/download.lock")
execute_process(COMMAND "${CMAKE_COMMAND}" -DTOOLS=googleJavaFormat -P "${root}/src/dev/toolchains/install.cmake"
                RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(result EQUAL 0 OR output MATCHES "Downloading" OR EXISTS "${store}/format")
    message(FATAL_ERROR "Formatter published or transferred before rejecting a linked lock")
endif()
expect_file(.local/toolchains/download.lock "foreign-data")
file(REMOVE "${store}/download.lock")
# A different role at the same digest must fail even with a valid lock.
execute_process(COMMAND "${CMAKE_COMMAND}" -DTOOLS=googleJavaFormat -P "${root}/src/dev/toolchains/install.cmake"
                RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(result EQUAL 0 OR output MATCHES "Downloading" OR NOT error MATCHES "Conflicting tool address" OR EXISTS "${store}/format")
    message(FATAL_ERROR "Formatter reused a versioned JAR pin")
endif()
write_pins("${sha_zig.tar.gz}")

# A repeated run finds every pin installed.
install(TRUE)
if(log MATCHES "Downloading|Installed")
    message(FATAL_ERROR "A repeated run installed again: ${log}")
endif()

# INCLUDE here flows check_tool_mode into the damaged-record scenario below.
include("${root}/src/dev/toolchains/download.cmake")

# A tree restored from an earlier store layout carries no installation record.
# The installer never overwrites its unattributed bytes and names what to remove.
file(REMOVE "${root}/.local/toolchains/zig/.voyemu-install")
file(WRITE "${root}/.local/toolchains/zig/foreign" "old layout\n")
install(FALSE)
if(NOT log MATCHES "Unattributed installation of zig at .local/toolchains/zig")
    message(FATAL_ERROR "An unattributed tree was not named: ${log}")
endif()
expect_file(.local/toolchains/zig/foreign "old layout\n")
# A restored cache of the earlier layout carries no receipts either: with the
# stale tree removed the pin installs from scratch.
file(REMOVE_RECURSE "${root}/.local/toolchains/zig")
file(REMOVE "${store}/install-zig-${sha_zig.tar.gz}.sha256")
install(TRUE)
expect_file(.local/toolchains/zig/bin/zig "zig\n")

# A damaged record of the current layout stays a conflict, not a reinstall.
file(WRITE "${root}/.local/toolchains/zig/.voyemu-install" "foreign")
install(FALSE)
if(NOT log MATCHES "Conflicting installation record" OR NOT log MATCHES "zig/[.]voyemu-install")
    message(FATAL_ERROR "A damaged record was not refused: ${log}")
endif()
expect_file(.local/toolchains/zig/bin/zig "zig\n")
string(SHA256 zig_origin "voyemu-install:zig:${sha_zig.tar.gz}")
check_tool_mode("${root}/.local/toolchains/zig/.voyemu-install" "600")
file(WRITE "${root}/.local/toolchains/zig/.voyemu-install" "${zig_origin}\n")
file(CHMOD "${root}/.local/toolchains/zig/.voyemu-install" PERMISSIONS OWNER_READ OWNER_WRITE)
install(TRUE)
if(log MATCHES "Downloading|Installed")
    message(FATAL_ERROR "A repaired record reinstalled: ${log}")
endif()
# A crash after directory publication leaves an authenticated payload but
# no final receipt. Only the receipt may be completed.
set(marker "${store}/install-ninja-${sha_ninja.zip}.sha256")
include("${root}/src/dev/toolchains/download.cmake")
set(archive "${store}/archive-${sha_ninja.zip}.blob")
foreach(member "${marker}" "${store}/ninja/.voyemu-install" "${archive}" "${store}/checkstyle/checkstyle.jar")
    check_tool_mode("${member}" "600")
endforeach()
if(CMAKE_HOST_UNIX)
    file(CHMOD "${archive}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_WRITE
         GROUP_EXECUTE WORLD_READ WORLD_WRITE WORLD_EXECUTE)
    install(FALSE)
    check_tool_mode("${archive}" "777")
    file(CHMOD "${archive}" PERMISSIONS OWNER_READ OWNER_WRITE)
endif()
file(REMOVE "${marker}")
install(TRUE)
expect_file(".local/toolchains/install-ninja-${sha_ninja.zip}.sha256" "${sha_ninja.zip}\n")
file(WRITE "${store}/ninja/ninja" "foreign")
install(FALSE)
expect_file(.local/toolchains/ninja/ninja "foreign")
file(WRITE "${store}/ninja/ninja" "ninja\n")
file(WRITE "${store}/ninja/extra" "foreign")
install(FALSE)
expect_file(.local/toolchains/ninja/extra "foreign")
file(REMOVE "${store}/ninja/extra")
set(jar "${store}/checkstyle/checkstyle.jar")
file(CREATE_LINK "${jar}" "${WORK}/second-name")
install(FALSE)
expect_file(.local/toolchains/checkstyle/checkstyle.jar "jar\n")
file(REMOVE "${WORK}/second-name")
foreach(lock install-ninja.lock download.lock)
    file(WRITE "${WORK}/${lock}" "foreign-data")
    file(CREATE_LINK "${WORK}/${lock}" "${store}/${lock}")
    install(FALSE)
    expect_file(".local/toolchains/${lock}" "foreign-data")
    file(REMOVE "${store}/${lock}")
endforeach()
install(TRUE)

function(download sha file expect_success)
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DURL=file://${WORK}/inputs/checkstyle.jar"
                            "-DSHA256=${sha}" "-DFILE=${file}"
                            -P "${root}/src/dev/toolchains/pinned-download.cmake"
                    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(expect_success AND NOT result EQUAL 0)
        message(FATAL_ERROR "Pinned download failed: ${output}${error}")
    elseif(NOT expect_success AND (result EQUAL 0 OR EXISTS "${file}"))
        message(FATAL_ERROR "Pinned download accepted a mismatched pin: ${output}")
    endif()
endfunction()

download("0000000000000000000000000000000000000000000000000000000000000000" "${WORK}/fetched/bad.jar" FALSE)
foreach(first jar archive)
    set(directory "${WORK}/${first}/.local/toolchains")
    set(jar "${directory}/jar-${sha_checkstyle.jar}.jar")
    set(archive "${directory}/archive-${sha_checkstyle.jar}.blob")
    if(first STREQUAL "jar")
        set(second archive)
    else()
        set(second jar)
    endif()
    download("${sha_checkstyle.jar}" "${${first}}" TRUE)
    download("${sha_checkstyle.jar}" "${${second}}" FALSE)
    download("${sha_checkstyle.jar}" "${${first}}" TRUE)
endforeach()
# Independent calls in either order. A foreign claim must not start a transfer.
download("${sha_checkstyle.jar}" "${store}/jar-${sha_checkstyle.jar}.jar" FALSE)
set(other "${WORK}/jar")
file(MAKE_DIRECTORY "${other}/src/app" "${other}/src/dev/toolchains")
file(COPY "${root}/src/app/toolchain.json" DESTINATION "${other}/src/app")
file(COPY "${root}/src/dev/toolchains/" DESTINATION "${other}/src/dev/toolchains")
execute_process(COMMAND "${CMAKE_COMMAND}" -DTOOLS=checkstyle -P "${other}/src/dev/toolchains/install.cmake"
                RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(result EQUAL 0 OR output MATCHES "Downloading" OR NOT error MATCHES "Conflicting tool address" OR
   EXISTS "${other}/.local/toolchains/checkstyle")
    message(FATAL_ERROR "Versioned tool duplicated a shared JAR")
endif()
set(claimed "${WORK}/claim/.local/toolchains")
file(WRITE "${claimed}/.publish-${sha_checkstyle.jar}/archive-${sha_checkstyle.jar}.blob" "foreign")
execute_process(COMMAND "${CMAKE_COMMAND}" "-DURL=file://${WORK}/inputs/checkstyle.jar"
                        "-DSHA256=${sha_checkstyle.jar}" "-DFILE=${claimed}/jar-${sha_checkstyle.jar}.jar"
                        -P "${root}/src/dev/toolchains/pinned-download.cmake"
                RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(result EQUAL 0 OR output MATCHES "Downloading" OR NOT error MATCHES "Conflicting publication" OR
   EXISTS "${claimed}/download.lock" OR EXISTS "${claimed}/jar-${sha_checkstyle.jar}.jar")
    message(FATAL_ERROR "Late or missing claim rejection")
endif()
download("${sha_checkstyle.jar}" "${WORK}/fetched/pinned.jar" TRUE)
download("" "${WORK}/fetched/unchecked.jar" TRUE)
foreach(name pinned unchecked)
    file(READ "${WORK}/fetched/${name}.jar" content)
    if(NOT content STREQUAL "jar\n")
        message(FATAL_ERROR "Pinned download ${name} differs")
    endif()
endforeach()
# The 7-Zip release tarball holds 7zz and its manual without a top-level
# directory, repeating one basename across manual subdirectories. Its layout
# is installed as extracted, not flattened. The pin exists for Linux x64 alone.
if(NOT CMAKE_HOST_APPLE AND NOT CMAKE_HOST_WIN32)
    file(MAKE_DIRECTORY "${WORK}/inputs/sevenzip/MANUAL/cmdline" "${WORK}/inputs/sevenzip/MANUAL/gui")
    file(WRITE "${WORK}/inputs/sevenzip/7zz" "7zz\n")
    file(WRITE "${WORK}/inputs/sevenzip/MANUAL/cmdline/index.htm" "cmd\n")
    file(WRITE "${WORK}/inputs/sevenzip/MANUAL/gui/index.htm" "gui\n")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E tar cf "${WORK}/inputs/7zip.tar.gz" --format=gnutar
                            MANUAL 7zz WORKING_DIRECTORY "${WORK}/inputs/sevenzip"
                    COMMAND_ERROR_IS_FATAL ANY)
    file(SHA256 "${WORK}/inputs/7zip.tar.gz" sha_7zip.tar.gz)
    file(READ "${root}/src/app/toolchain.json" pins)
    string(JSON pins SET "${pins}" developerTools linuxBuild sevenZip
           "{\"directory\":\".local/toolchains/7zip\",\"binary\":\"7zz\",\"url\":\"file://${WORK}/inputs/7zip.tar.gz\",\"sha256\":\"${sha_7zip.tar.gz}\"}")
    file(WRITE "${root}/src/app/toolchain.json" "${pins}")
    execute_process(COMMAND "${CMAKE_COMMAND}" -DTOOLS=sevenZip -P "${root}/src/dev/toolchains/install.cmake"
                    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "A 7-Zip manual with repeated basenames was not installed: ${output}${error}")
    endif()
    expect_file(.local/toolchains/7zip/7zz "7zz\n")
    expect_file(.local/toolchains/7zip/MANUAL/cmdline/index.htm "cmd\n")
    expect_file(.local/toolchains/7zip/MANUAL/gui/index.htm "gui\n")
    check_tool_mode("${root}/.local/toolchains/7zip/7zz" "755")
    execute_process(COMMAND "${CMAKE_COMMAND}" -DTOOLS=sevenZip -P "${root}/src/dev/toolchains/install.cmake"
                    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(NOT result EQUAL 0 OR output MATCHES "Downloading|Installed")
        message(FATAL_ERROR "A repeated 7-Zip run installed again: ${output}${error}")
    endif()
endif()

message(STATUS "Developer tool installer passed")
