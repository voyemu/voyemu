# Build

Voyemu builds with CMake and Ninja from `src/app/`, always in Release and always with the pinned Zig compiler. One source tree builds for macOS, Windows and Linux; the reasons are in [the Zig toolchain](../why/zig-toolchain.md), [Ninja only](../why/ninja-only.md) and [Release only](../why/release-only.md). The host is written in C++20 and the QNX guest code in C11; [C++ for the host](../why/cpp.md) explains the choice. The sources live in `src/app/` for the C++ host, `src/prepare/` for the Java preparation and its tests, `src/guest/` for the Android and QNX guest code, `src/dev/` for the developer tools, the QNX diagnostics of `src/dev/qnx/` among them, and `src/licenses/` for the third-party notices.

## Tools

`src/app/toolchain.json` pins Zig 0.15.2, CMake 3.31.10, Ninja 1.13.1 and JDK 25.0.5+8 by build host under `developerTools.macosBuild`, `developerTools.windowsBuild` and `developerTools.linuxBuild`. The wrappers in `src/dev/toolchains/` run the pinned Zig instead of a system compiler. By default, CMake compiler probes, Ninja and the nested HTTP dependency test share `<build>/zig-cache/` within each build tree. To override it, export an absolute `ZIG_GLOBAL_CACHE_DIR` before configuring, building and testing. `ZIG_LOCAL_CACHE_DIR` defaults to the same path.

From the project root, run `cmake -P src/dev/toolchains/install.cmake` with CMake 3.19 or newer. The script checks downloaded archives against their SHA-256 pins and installs tools under `.local/toolchains/`. By default it also installs the tools for [checks](checks.md) and, on Linux, KornShell for [tests](tests.md) and 7-Zip for [ZIP packaging](ci.md#packing-zip-archives). For APK work, run `cmake -DTOOLS=profile -P src/dev/toolchains/install.cmake` separately to install apktool, smali and baksmali.

Before configuring, prepend `.local/toolchains/ninja-1.13.1` and the CMake binary directory to `PATH`: `.local/toolchains/cmake-3.31.10/CMake.app/Contents/bin` on macOS or `.local/toolchains/cmake-3.31.10/bin` on Linux and Windows.

On macOS the build also needs the Command Line Tools SDK, which `xcode-select --install` installs; Xcode is not required. The macOS toolchain file takes the SDK from `xcrun --sdk macosx --show-sdk-path`, and `-DVOYEMU_MACOS_SDK=<path>` selects another `MacOSX.sdk`. By default, machine preparation runs on the Java runtime that `deps` installs.

## Configure and build

From the project root, run the configure command for your host. To reuse pinned tools in another worktree, point `CMAKE_TOOLCHAIN_FILE` at the matching file in the checkout with the tools and set `VOYEMU_JDK` to its JDK home. Use a different build directory for each checkout. For standalone preparation tests, Git hooks and packaging scripts, export `VOYEMU_WORK_DIR` as the canonical absolute path of an existing private directory. They use its `tmp/` even if `TMPDIR` is unset. CTest exports the selected workspace itself. Without a workspace the Bash scripts allocate unique directories under `TMPDIR` or the system temporary directory, and standalone preparation runners use the checkout’s `.local/work/tmp`.

macOS (arm64):

```sh
cmake -S src/app -B .local/work/example/build -G Ninja -DCMAKE_TOOLCHAIN_FILE="$PWD/src/dev/toolchains/zig-macos-arm64.cmake" -DBUILD_TESTING=ON
```

Linux (x86-64):

```sh
cmake -S src/app -B .local/work/example/build -G Ninja -DCMAKE_TOOLCHAIN_FILE="$PWD/src/dev/toolchains/zig-linux-x64.cmake" -DBUILD_TESTING=ON
```

Windows (x64, PowerShell):

```powershell
cmake -S src/app -B .local/work/example/build -G Ninja "-DCMAKE_TOOLCHAIN_FILE=$PWD/src/dev/toolchains/zig-windows-x64.cmake" -DBUILD_TESTING=ON
```

Then build and run the [host tests](tests.md):

```sh
cmake --build .local/work/example/build
ctest --test-dir .local/work/example/build --label-exclude 'oem|deps' --output-on-failure --no-tests=error --parallel 1
```

`-DBUILD_TESTING=OFF` disables test builds. Every configuration passes `-G Ninja` and a Zig toolchain file; CMake rejects another generator, so a tree configured with another generator needs a fresh build directory, and the build type is forced to Release. Each concurrent build needs its own `-B` directory, including builds from separate Git worktrees. The launcher and test scratch (`tmp/`) stay there by default. To keep scratch beside the graph, pass `-B "$WORK/build" -DVOYEMU_WORK_DIR="$WORK"` with an absolute private directory. To place the launcher in the checkout, pass `-DVOYEMU_EXECUTABLE_OUTPUT_DIRECTORY="$PWD"` to one build only.

| Toolchain file | Target |
| --- | --- |
| `zig-macos-arm64.cmake` | macOS on Apple Silicon with the Command Line Tools SDK |
| `zig-windows-x64.cmake` | Windows x64 with MinGW-w64, natively on Windows or cross-built on Linux |
| `zig-linux-x64.cmake` | Linux x86-64 with a glibc 2.34 baseline |

The glibc 2.34 baseline is the oldest glibc of the supported Linux distributions: RHEL 9 has 2.34, Ubuntu 22.04 has 2.35 and Debian 12 has 2.36. Each of them ships a CA bundle, which the HTTPS downloads of the launcher trust, and OpenSSL 3, which the launcher loads at run time for APK signing; see [deps](../how/preparation.md#deps). The launcher links the pinned curl, nghttp2 and Mbed TLS statically on every host.

The toolchain files turn off debug information and PDB files. Diagnose with [logs](../how/logs.md), not a debugger.

### Compiler cache

`install.cmake` also installs ccache 4.14.4, pinned under the same `developerTools` entries. Configure with `-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache`, on macOS also with `-DCMAKE_OBJC_COMPILER_LAUNCHER=ccache -DCMAKE_OBJCXX_COMPILER_LAUNCHER=ccache`, put the ccache directory on `PATH` and set `CCACHE_CONFIGPATH` to `config/config-ccache.conf`. The file tells ccache that the Zig wrappers run clang and makes it hash the content of a wrapper, which names the pinned Zig, instead of its modification time. ccache keys an object by the compiler, its arguments and the preprocessed source, so it reuses an object only for the same input. `CCACHE_DIR` selects one cache for several build trees. Leave `CCACHE_BASEDIR` unset: it makes the source paths of the compiler relative, and tests that find the source tree through `__FILE__` then fail; a checkout at another path therefore compiles its own entries. [CI](ci.md#tool-caches) uses these settings.

## Optimization

Release compiles every target with `-Os`, the pinned third-party sources included; `src/app/CMakeLists.txt` sets the flags. Every function and data object gets its own section (`-ffunction-sections -fdata-sections`), so the linkers drop what nothing references: ld.lld through the `--gc-sections` that Zig always passes, lld-link through its default `/OPT:REF`, and the Zig Mach-O linker per symbol. lld-link also folds identical functions by default (`/OPT:ICF`). On Linux and macOS the C sources, which are only the pinned SDL3, curl, nghttp2, Mbed TLS, miniz and zstd, compile without unwind tables (`-fno-asynchronous-unwind-tables -fno-unwind-tables`): no exception may unwind through them, so every C++ callback that they call is `noexcept` or catches its exceptions.

C++ and Objective-C++ compile without RTTI (`-fno-rtti`), the pinned third-party sources included: no source uses `dynamic_cast` or `typeid`, and the `catch` block that receives an exception tells its kind, because thrown and caught types keep their type information without RTTI.

Sources that touch every pixel or byte of a frame compile with `-O2`. `voyemu_frame_path_sources` lists the QNX frame conversion, the graphics worker, the Android frame stream, the PNG decoder of the window, the boot animation and the startup videos; the SDL3 sources of stb_image, surfaces, pixel formats and blitters follow them. Every source on the per-frame path of the window belongs to this list. A build configured with `-DBUILD_TESTING=OFF`, as the release builds the launcher, compiles and links with full link-time optimization (`-flto=full`) on Linux and Windows; test builds and macOS link without it, see [size-optimized Release](../why/size-optimized-release.md).

The data that the launcher embeds, the profile catalog, the project files of `src/app/project_files.cmake` and the images of the window, is stored as raw deflate streams that `src/app/embedded_deflate.cmake` writes with the deflate of CMake; the launcher inflates each with miniz on first use.

## Options

| Option | Default | Effect |
| --- | --- | --- |
| `BUILD_TESTING` | `ON` | Builds the tests and registers them with CTest |
| `VOYEMU_BUILD_CLUSTER` | `ON` | Builds the SDL3 window |
| `VOYEMU_BUILD_GRAPHICS` | `ON` | Builds the QNX graphics worker with ANGLE |
| `VOYEMU_EXECUTABLE_OUTPUT_DIRECTORY` | See above | Where the launcher is written |
| `VOYEMU_JDK` | Pinned JDK of the host | JDK home for Java tests and checks |

## Source dependencies

Third-party sources are downloaded at configure time into the build cache, never into the source tree. Dear ImGui, nlohmann/json, miniz, lzokay and zstd are pinned in `src/app/dependencies.lock.json`, SDL3 in `src/app/platform/component.json`. On Linux the same file pins under `window_linux` the X11, Wayland, xkbcommon and libdecor sources whose headers the X11 and Wayland drivers of SDL3 compile against, and expat for the `wayland-scanner` that the configuration builds from the Wayland sources; SDL3 loads the libraries of the system when the window opens, so the build takes nothing from the build host. CMake verifies every file against its pin before building; see [pins](pins.md).

The build of Voyemu does not compile guest kernels. Development kernels are CI-built release assets that `build` and `export` download by their pins on every host; see [the kernels workflow](ci.md#the-kernels-workflow).

The QNX engine, the e2fsprogs image helpers, the QNX guest binaries and the native Android components are CI-built release assets as well. `deps` downloads the engine by the `qnxEngines` pin and never builds it; preparation downloads the helpers by the `e2fsprogs.helpers` pins, the guest binaries by the `qnxGuestModules` pins and the native components by the `androidNativeComponents` pins in `src/app/toolchain.json`. See [the qnx-host workflow](ci.md#the-qnx-host-workflow), [the e2fs-helpers workflow](ci.md#the-e2fs-helpers-workflow), [the qnx-guest workflow](ci.md#the-qnx-guest-workflow) and [the android-native workflow](ci.md#the-android-native-workflow).

## Windows cross-build

`zig-windows-x64.cmake` cross-builds `voyemu.exe` on Linux with the same commands and the tools of `developerTools.linuxBuild`, for example into `.local/work/windows`. CI runs selected tests of this build on Linux under Wine and also runs tests in a native Windows job; Wine does not replace native Windows acceptance, see [CI](ci.md).
