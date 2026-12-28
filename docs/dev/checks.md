# Checks

Run `lint-fix` before committing. The pre-commit hook checks staged changes, not the full set of checks below. [CI](ci.md) runs checks in separate jobs. Each uses a pinned tool, tool configurations live in `config/`, and each finding is fixed or suppressed with a comment that gives the reason.

The `pre-commit` and `pre-push` hooks create a unique temporary directory for each run. If you export `VOYEMU_WORK_DIR`, both hooks use its `tmp/` even when `TMPDIR` is set. Use a canonical absolute path to a private directory. The checkout root and its shared `.local/work` are rejected regardless of the directory you run Git from. Without `VOYEMU_WORK_DIR`, the hooks use `TMPDIR` or, if unset or empty, `/tmp`.

| Check | Command | Tool and configuration |
| --- | --- | --- |
| Formatting and Checkstyle | `cmake --build .local/work/example/build --target format-check` | clang-format 23.1.3 with `config/config-clang-format.yaml`, Uncrustify 0.83.0 with `config/config-uncrustify.cfg`, `src/dev/format/JavaBlankLines.java`, google-java-format 2.0.0 in AOSP style, Checkstyle 12.3.1 with `config/config-checkstyle.xml` |
| clang-tidy | `cmake --build .local/work/example/build --target tidy-check` | clang-tidy 23.1.3 with `config/config-clang-tidy.yaml` |
| Error Prone | `cmake --build .local/work/example/build --target errorprone-check` | Error Prone 2.52.0 on the pinned JDK |
| EditorConfig | `java src/dev/checks/EditorConfigCheck.java .` | Line endings, final newline, trailing whitespace and indentation by `config/config-editor` |
| Documentation | `java src/dev/checks/CheckDocs.java .` | Page pairs, links, glossary terms and decision records |
| Platform macros | `java src/dev/checks/CheckPlatformMacros.java .` | Host and architecture conditions and per-host file names outside `src/app/os/`, with the remaining files in `config/config-platform-macros.txt` and `config/config-platform-files.txt` |
| Profile ids | `java src/dev/checks/CheckProfileIds.java .` | No profile directory name in the code of `src/` and the workflows of `.github/` |
| Profile duplicates | `java src/dev/checks/CheckProfileDuplicates.java .` | No file of a profile directory with the bytes of a file in another directory of `profiles/`, with the remaining paths in `config/config-profile-duplicates.txt` |
| Firmware names | `java src/dev/checks/CheckFirmwareNames.java .` | No firmware token in the code of `src/` and `.github/` or in the file names of `src/`, `.github/` and `profiles/`, with the remaining paths in `config/config-firmware-names.txt` |
| Pins | `java src/dev/checks/CheckPins.java .` | Every external pin names an asset of its mirror release with the SHA-256 of `src/app/mirror.json`, or starts with a prefix of `config/config-upstream-pins.txt` |
| Release version | `java src/dev/checks/CheckReleaseVersion.java .` | `VOYEMU_VERSION` and `VOYEMU_RELEASE_DATE` of `src/app/CMakeLists.txt` against the first heading of `CHANGELOG.md` and `CHANGELOG.ru.md` |

## lint and lint-fix

`lint` runs every check of the table without changing files; `src/dev/checks/checks.cmake` runs the Java checks of `src/dev/checks` and reports every check with findings. [CI](ci.md#the-ci-workflow) runs the same checks in its own jobs. `lint-fix` is the local command before a commit: it applies every automatic fix, then runs `lint`, which fails on the findings that remain. Fix those by hand.

```sh
cmake --build .local/work/example/build --target lint-fix
cmake --build .local/work/example/build --target lint
```

`lint-fix` first runs `tidy-fix`, which applies the clang-tidy fix-its of the checks that only restate the same code: braces around statements, `else` after `return`, redundant control flow, `nullptr` and `override`. Fix-its of the `bugprone` checks change behavior, so they stay manual. Then `lint-fix` runs the `format` target, which also formats the clang-tidy fixes. `lint-fix` invokes `cmake --build` for its steps; `CMAKE_BUILD_PARALLEL_LEVEL` bounds their parallel jobs.

## Formatting and Checkstyle

`format-check` checks C, C++ and Objective-C++ sources in `src/app/`, `src/dev/` and `src/guest/` and Java sources in `src/prepare/`, `src/guest/` and `profiles/`, then runs Checkstyle on the Java sources. Blank lines separate control statements (`if`, `for`, `while`, `do`, `switch` and `synchronized`) from their neighbors. They follow a whole `try` statement with its handlers, and in Java also precede it; they also precede a `return` that is not first in its block and follow the declarations at the top of a function. Uncrustify sets them between two clang-format passes, and `JavaBlankLines.java` sets them in Java before google-java-format. One blank line also separates function and method definitions from each other and from the declarations and other code around them at file, namespace and class scope: a comment directly above a definition stays with it, consecutive declarations stay together, and a namespace or `extern "C"` body neither starts nor ends with a blank line. google-java-format separates Java methods the same way. Before it checks the tree, the target runs `src/dev/format/format.test.cmake` on the fixtures in `src/dev/format/test/`: check mode must reject each unformatted fixture, and fix mode must turn it into its `.formatted` copy, which check mode then accepts. `cmake -P src/dev/format/uncrustify.cmake` installs the pinned Uncrustify: it downloads the executable for the host that the [uncrustify workflow](ci.md#the-uncrustify-workflow) builds and checks its SHA-256. With `-DVOYEMU_UNCRUSTIFY_FROM_SOURCE=ON` it builds Uncrustify from the pinned release tarball with the pinned Zig instead and checks the result against the same pin; only this build needs Python 3. Pinned third-party code, generated files and the formatter fixtures are excluded. The `format` target rewrites the files instead of checking them. The script needs no build tree:

```sh
cmake -DVOYEMU_FORMAT_MODE=check -P src/dev/format/format.cmake
```

## clang-tidy

`tidy-check` first builds every checked target, so generated headers exist, then runs clang-tidy on every Voyemu C, C++ and Objective-C++ source of the build tree through `compile_commands.json`. Profile components and pinned third-party code are outside its scope. `VOYEMU_TIDY_JOBS` bounds the parallel processes, 4 by default. Run it from a tree of each target platform, since each compiles its own host backends.

## Error Prone

`errorprone-check` compiles the preparation tools and their tests, guest Java code and the tests that run guest Java code on JVM doubles of Android with Error Prone; every Error Prone or javac warning fails the check. It needs the pinned Java libraries, D8, apksigner and `.local/toolchains/java-sdk/platforms/android-34/android.jar`. The script also runs without a build tree:

```sh
cmake -P src/app/errorprone.cmake
```

## EditorConfig check

`EditorConfigCheck` checks every tracked text file against `config/config-editor`: the line ending, exactly one final newline, no trailing whitespace and spaces in leading indentation. Files with NUL bytes are binary and skipped.

## Documentation check

`CheckDocs` checks `docs/` and the root `README`, `CHANGELOG`, `SECURITY` and `CONTRIBUTING` pairs: every page has an English and a Russian file with the same heading, table and code-block structure. Every docs page is reachable by links from `docs/index.md`, and every Russian page from `docs/index.ru.md`; these links give the reading order in which the Voyemu website publishes the documentation. Links and anchors must resolve, decision records must follow their five sections, and prose must contain no forbidden glossary variants, emoji or internal markers. It exits with a non-zero code on any finding.

```sh
java src/dev/checks/CheckDocs.java
```

## Profile id check

`CheckProfileIds` fails when the name of a profile directory appears in the C, C++, Objective-C++, Java or shell code of `src/` or in a workflow of `.github/`. The names come from `profiles/`, without the common directories. Behaviour follows the `platform`, `board` and `features` of [profile.json](../how/profiles-machines.md), so the code names no profile. Tests, which use profiles as data, and pinned third-party code are outside its scope.

```sh
java src/dev/checks/CheckProfileIds.java
```

## Profile duplicate check

`CheckProfileDuplicates` keeps a shared file in one copy under `profiles/common*`: a profile holds only its originals, pins and properties, and its components take shared sources through [sourceFiles](../how/components.md). The check fails when a tracked non-empty file in a profile directory has the same bytes as a tracked file in another directory of `profiles/`, common or not. Copies inside one profile and copies among the common directories pass. `config/config-profile-duplicates.txt` lists the files and directories that still hold copies, one path and its reason per line; a directory path ends with `/`. The check fails on a copy outside the list and on a listed path without copies, so the list only shrinks. It reads the tracked files with `git ls-files`, so a local profile that is not tracked stays outside the rule. Its own test on synthetic git trees runs in CTest.

```sh
java src/dev/checks/CheckProfileDuplicates.java .
```

## Firmware name check

`CheckFirmwareNames` keeps code, steps and files named by mechanism or platform, such as `qinggan09`, `qinggan11` or `sa8155`, and never by firmware. The tokens come from the tracked profile directories outside `profiles/common*`: `a` with the Android major of the name (`a9` for `free-09-...`), the firmware version without dots (`603`, `6111`, `21480`, `rc45`), its first two numbers without dots when they give three or more characters (`611`) and the `rc` tag with its number (`rc1`). A name is a run of letters, digits, `_` and `-` that contains a letter, so a numeric value such as an MCU field number stays outside the rule; a word is a run of letters and digits in a name. A token matches where it starts a word or starts at an upper-case letter after a lower-case letter or digit, or, for a number, follows a non-digit, and where no digit or lower-case letter follows it: `repair_a9_labels`, `guardA9Usb`, `Free731UsbGuard` and `policy-611` match, while `a11y`, `api30`, `nxp` and `sa8155` do not. Words that start with `0x`, such as the CAN id `0x3A9`, and hex runs of 16 or more digits are skipped. The check reads the names of the tracked files of `src/`, `.github/` and `profiles/` below the profile directory, which include step and component names, and the text of the C, C++, Objective-C++, Java, shell and CMake code of `src/` and the workflows of `.github/`. Tests, which use firmware as data, and pinned third-party code are outside the text rule. `config/config-firmware-names.txt` lists the files and directories that still use firmware names, one path and its reason per line; a directory path ends with `/`. A finding outside the list and a listed path without findings fail the check, so the list only shrinks. Its own test on synthetic git trees runs in CTest.

```sh
java src/dev/checks/CheckFirmwareNames.java .
```

## Platform macro check

`CheckPlatformMacros` keeps host code in the thin `os/` backends of the [single implementation](../why/single-implementation.md): no C, C++ or Objective-C++ source under `src/` outside `src/app/os/` may test a host or architecture macro such as `_WIN32`, `__APPLE__`, `__linux__` or `__aarch64__` in `#if`, `#ifdef`, `#ifndef` or `#elif`. Pinned third-party code and the formatter fixtures are excluded. `config/config-platform-macros.txt` lists the files that still do, one path and its reason per line; the check fails on a finding in any other file and on a listed file without findings, so the list only shrinks. It prints `file:line` for every finding and the totals. Its own test on synthetic trees runs in CTest.

The same check keeps feature logic out of per-host files. A C, C++ or Objective-C++ source under `src/` outside `src/app/os/` whose name starts with `windows_`, `posix_`, `linux_` or `macos_` or ends with `_windows`, `_posix`, `_linux` or `_macos` before its `.cpp`, `.hpp` or `.mm` extension is a platform file. `config/config-platform-files.txt` lists every such file with a one-line reason: a thin backend names the host API that it wraps, and `TODO unify` names shared logic that the file still implements for its host alone. An unlisted platform file and a listed path that is no platform file fail the check, so a new per-host implementation of shared logic needs an explicit reason. Tests such as `x_windows.test.cpp` exercise one host and are outside this rule.

```sh
java src/dev/checks/CheckPlatformMacros.java .
```

Tool paths default to the pins in `src/app/toolchain.json`; `VOYEMU_CLANG_FORMAT`, `VOYEMU_GOOGLE_JAVA_FORMAT` and `VOYEMU_CLANG_TIDY` select other binaries of the same version.

## Pin check

`CheckPins` reads every JSON object with a `url` in the JSON files of `src/` and `profiles/` outside tests. A URL of `voyemu/voyemu-deps` passes; one of a mirror release must name an asset that the manifest lists in the release `mirror-<h>` of the first digit `<h>` of its SHA-256 and the SHA-256 that the manifest records for it, in `sha256` or `archive_sha256`. Every other URL must start with a prefix of `config/config-upstream-pins.txt`, where each prefix gives its reason. The check also requires each manifest entry to be named by its SHA-256 and upstream file name, to have the text of each license it uses and to be pinned, and each upstream prefix to match a pin; see [pins](pins.md#mirror-of-third-party-files).

## Release version check

`CheckReleaseVersion` keeps the version of the launcher equal to the version of the changelogs, see [release](release.md#version). The first `## ` heading of `CHANGELOG.md` and `CHANGELOG.ru.md` must be `## <version>` or `## <version> — <YYYY-MM-DD>`, the same in both files. `<version>` must equal `VOYEMU_VERSION` of `src/app/CMakeLists.txt`, and a date must equal its `VOYEMU_RELEASE_DATE`. A heading without a date is a release in preparation and requires `VOYEMU_RELEASE_DATE` to be empty, so a new changelog section raises `VOYEMU_VERSION` in the same commit; a dated heading with an empty or differing CMake date fails. Its own test on synthetic trees runs in CTest.

```sh
java src/dev/checks/CheckReleaseVersion.java .
```
