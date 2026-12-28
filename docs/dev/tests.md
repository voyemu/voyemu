# Tests

All tests run through CTest from a build tree configured with `BUILD_TESTING=ON`, see [build](build.md). Tests check behavior: they run code and compare results, and never read source files or pin repository files by hash; see [tests check behavior](../why/behavior-tests.md).

The full suite includes tests that require OEM files and additional dependencies. For host-only checks, see the [build commands](build.md#configure-and-build).

```sh
ctest --test-dir .local/work/example/build --output-on-failure --parallel 1 --no-tests=error
```

The Windows startup fence test needs KornShell on POSIX hosts. On Linux it runs the KornShell pinned under `developerTools.linuxBuild.ksh` in `src/app/toolchain.json`, which `cmake -P src/dev/toolchains/install.cmake` installs; `-DVOYEMU_TEST_KSH=<path>` at configuration selects another one. macOS uses its `/bin/ksh`. A configured shell that does not exist fails the test.

On Linux, `portable_runtime_cross_filesystem` tests initial binding of a synthetic Android machine across two filesystems and rollback after a publication conflict. Set `VOYEMU_TEST_EXTERNAL_MACHINE_VOLUME` to a writable directory on a second persistent filesystem. The test skips when the variable is unset.

## C and C++ tests

A C++ test lives next to the code it tests as `<name>.test.cpp`, for example `src/app/api/api.test.cpp` beside `api.cpp`. CMake finds exactly one adjacent test source for each registered name and fails configuration otherwise. Tests of guest C code live next to it in `src/guest/qnx/` as `<name>.test.c`. Doubles of guest interfaces, such as `guest_android_fake.hpp`, stay beside the interface they replace.

Test executables are built in the same Release configuration as the product, but with assertions enabled: every target whose name ends in `_test` is compiled without `NDEBUG`, so `assert` checks run.

## Registration and labels

Every test is registered with `voyemu_add_test` in `src/app/CMakeLists.txt`; labels and a timeout in seconds are mandatory, and configuration fails for a test registered otherwise.

```cmake
voyemu_add_test(java_helper_installed_asset LABELS deps TIMEOUT 60 COMMAND java_toolchain_test --installed-asset-fixture "${CMAKE_CURRENT_SOURCE_DIR}/../..")
```

| Label | The test needs |
| --- | --- |
| `host` | Only the build tree and the pinned build tools, including the JDK |
| `deps` | Toolchains that `deps` installs, such as the Android SDK or Java libraries |
| `oem` | Imported OEM inputs |
| `source-fixture` | Together with `deps`: only public pinned tools, so the build jobs of [CI](ci.md) run it |

Select tests by label with `ctest --label-regex` and `--label-exclude`; [CI](ci.md) runs the tests without the `oem` and `deps` labels in the Linux, macOS and Windows native build jobs (the host-only layer):

```sh
ctest --test-dir .local/work/example/build --label-exclude 'oem|deps' --output-on-failure --no-tests=error --parallel 1
```

## Java tests

The native build jobs of [CI](ci.md) run the public Java behavior suites and native component handoff on Linux, macOS and Windows in the tree they have built. The pinned toolchain action installs Java libraries, Android 34, Build Tools 36.1.0, NDK 29 from repository URL/SHA-256 pins; the handoff downloads the published native components of Free 6.0.3, and the recipe of the native components runs with that NDK. This test setup downloads tools separately from the `build --source` and `export` commands that import OEM inputs; it does not install an emulator or build QEMU. The step selects the `source-fixture` label, excludes `oem` explicitly and requires every selected suite to run successfully without skips. Guest Java compiles with `--release 8` on the same pinned JDK 25 used for host tests.

`passion_carsettings_source`, `canbus_source` and `prepare_java_android_stubs_source` explicitly select repository-owned fixtures with `TEST_OEM=OFF`. Their separate `_oem` suites select `TEST_OEM=ON` and require the imported Passion CarSettings/Multimedia/Camera APKs, the Free 7.3.1 QGAPI/Launcher originals or the CanBus donor APKs of Free 6.0.3, 6.11.1 and 7.3.1 used by their assertions. Missing OEM inputs fail those suites; they are excluded from the public job by the `oem` label.

Java tests live under `src/prepare/test/`:

| Directory | Content |
| --- | --- |
| `java/com/voyemu/prepare/` | Tests of single classes of the preparation tools |
| `java/host-unit/` | The CTest runner for source-only Java classes |
| `java/android-stubs/` | Tests of guest Java code on JVM doubles of Android |
| `java/oem/` | Recipe tests per profile group that need OEM inputs |
| `java/guest-units/` | The CTest runner for the tests of `src/guest/android/api/` and of guest components with JVM doubles of Android and OEM interfaces |
| Other directories | Scenario tests of one recipe or component, each with its own `run.cmake` or `run.sh` |

Java tests run on the pinned JDK of the host; `VOYEMU_JDK` selects another JDK home.

## Tests that need inputs

Some legacy tests that need OEM inputs, a real ANGLE build or other pinned inputs exit with code `77` when those inputs are absent, and CTest reports them as skipped. Strict phone and native handoff tests fail on missing prerequisites. The Free 7.3.1 Settings test fails if it cannot find the required APK in the default location. With an explicit originals selection, it returns 77 if no verified source matches the selection. Legacy CMake test scripts that skip exit with `cmake_language(EXIT 77)`. A skipped test is not a pass: the report of a check run names every skip and its reason. For grouped `prepare_java_oem_*` suites, run `ctest --test-dir .local/work/example/build --verbose -R '^prepare_java_oem_'` to see individual case outcomes. A group reports a pass if at least one case passed and no case failed, even when some cases skipped. Record those cases and the missing inputs from the verbose output in the verification report. Host tests do not replace acceptance of a guest scenario on a running machine.

## Temporary files

CTest sets its working directory and `TMPDIR`, `TEMP` and `TMP` to the private scratch directory selected at [configuration](build.md#configure-and-build).
