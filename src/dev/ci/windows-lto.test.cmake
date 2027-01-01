cmake_minimum_required(VERSION 3.22)
# Keep LTO out of both the test executables and the static libraries they link.
execute_process(COMMAND ninja -C "${BUILD}" -t compdb-targets -x all
    OUTPUT_VARIABLE tests COMMAND_ERROR_IS_FATAL ANY)
if(tests MATCHES " -flto")
    message(FATAL_ERROR "Unexpected LTO in the test build")
endif()

# Query a small Ninja graph without running the compiler. Include an archive dependency
# and put the flags in response files, as Ninja can do on Windows.
string(RANDOM LENGTH 16 token)
set(probe "${CMAKE_CURRENT_BINARY_DIR}/lto-${token}")
set(graph "${probe}/.local/work/windows-lto")
if(EXISTS "${probe}" OR IS_SYMLINK "${probe}")
    message(FATAL_ERROR "Fixture collision: ${probe}")
endif()
file(MAKE_DIRECTORY "${graph}")
set(checker "${CMAKE_CURRENT_LIST_DIR}/windows-lto.cmake")
execute_process(COMMAND "${CMAKE_COMMAND}" -DBUILD= -P "${checker}"
    RESULT_VARIABLE status ERROR_VARIABLE error)
if(status EQUAL 0 OR NOT error MATCHES "Expected BUILD directory")
    file(REMOVE_RECURSE "${probe}")
    message(FATAL_ERROR "Expected rejection of empty BUILD, got ${status}: ${error}")
endif()
function(check library link expected)
    file(WRITE "${graph}/build.ninja" "rule driver
  command = zig-c++ @$out.rsp
  rspfile = $out.rsp
  rspfile_content = $flags $in -o $out
rule archive
  command = zig-ar qc $out $in
build core.obj: driver core.cpp
  flags = ${library} -c
build core.a: archive core.obj
build main.obj: driver main.cpp
  flags = -flto=full -c
build voyemu.exe: driver main.obj core.a
  flags = ${link}
")
    if(CMAKE_HOST_WIN32)
        # Exercise the same PowerShell argument parsing as the native CI step.
        set(ENV{LTO_CHECKER} "${checker}")
        execute_process(COMMAND pwsh -NoProfile -Command
            [=[cmake "-DBUILD=.local/work/windows-lto" -P $env:LTO_CHECKER; exit $LASTEXITCODE]=]
            WORKING_DIRECTORY "${probe}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error)
    else()
        execute_process(COMMAND "${CMAKE_COMMAND}" "-DBUILD=.local/work/windows-lto" -P "${checker}"
            WORKING_DIRECTORY "${probe}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error)
    endif()
    if(expected STREQUAL "pass" AND status EQUAL 0)
        return()
    elseif(NOT status EQUAL 0 AND error MATCHES "Expected -flto=full for ${expected},")
        return()
    endif()
    file(REMOVE_RECURSE "${probe}")
    message(FATAL_ERROR "Expected ${expected}, got ${status}: ${output}${error}")
endfunction()
check(-flto=full -flto=full pass)
check("" -flto=full core.obj)
check(-flto=full "" voyemu.exe)
check(-flto=full -flto=thin voyemu.exe)
check("-flto=full -fno-lto" -flto=full core.obj)
file(REMOVE_RECURSE "${probe}")
