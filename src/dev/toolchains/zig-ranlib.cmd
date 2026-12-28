@rem Runs the pinned Zig ranlib; the target triple comes from the CMake toolchain file.
@rem Ninja runs each tool in its build tree.
@setlocal
@if not defined ZIG_GLOBAL_CACHE_DIR set "ZIG_GLOBAL_CACHE_DIR=%CD%\zig-cache"
@if not defined ZIG_LOCAL_CACHE_DIR set "ZIG_LOCAL_CACHE_DIR=%ZIG_GLOBAL_CACHE_DIR%"
@"%~dp0..\..\..\.local\toolchains\zig-0.15.2\zig.exe" ranlib %*
