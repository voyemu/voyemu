# Release

A release is one version of the launcher, packed for each host together with the profiles of the same revision. The `release` workflow sets the version, builds the archives and drafts the GitHub release, see [releasing a version](#releasing-a-version).

## Version

`src/app/CMakeLists.txt` is the only place that names the version and release date of the launcher: `VOYEMU_VERSION`, such as `1.0.0-beta1` or `1.0.0`, and `VOYEMU_RELEASE_DATE` as `YYYY-MM-DD` of a released version, or empty for a release in preparation. The build takes neither from the commit or the build time. `voyemu --version`, the About panel of the [window](../how/window.md) and the `info` operation of the [Voyemu API](../how/api.md) report the version; for a released version About shows the release date in the interface language and `info` returns it as `release_date`, while a release in preparation shows the version alone and `info` omits `release_date`. The archive names, the Homebrew formula and the release notes use the same version. The tag of a release is `v` and the same version, such as `v1.0.0-beta1`.

A version with a suffix after `-`, such as `1.0.0-beta1`, is a prerelease: the `release` workflow marks it as a GitHub prerelease. A version without a suffix, such as `1.0.0`, is a stable release. The release notes are the section of the version in `CHANGELOG.md` under the heading `## <version> — <date>`.

The first heading of `CHANGELOG.md` and `CHANGELOG.ru.md` names the version of `VOYEMU_VERSION`, and a dated heading the date of `VOYEMU_RELEASE_DATE`; the [release version check](checks.md#release-version-check) fails otherwise. An undated heading keeps `VOYEMU_RELEASE_DATE` empty until the release dates it. Open the section of the next version with the heading `## <version>` and raise `VOYEMU_VERSION` in the same commit, leaving `VOYEMU_RELEASE_DATE` empty.

## Releasing a version

Every release goes through the `release` workflow; push no release tag by hand.

1. Date the first section of both changelogs: `## 1.0.0-beta8 — 2026-12-07`, and set the same date in `VOYEMU_RELEASE_DATE`.
2. Dispatch the workflow on `main` with the version:

   ```sh
   gh workflow run release.yml --ref main -f version=1.0.0-beta8
   ```

3. The workflow stops if the version is malformed, its tag exists or a changelog heading is not `## <version> — <date>`. It sets `VOYEMU_VERSION`, `VOYEMU_RELEASE_DATE` and the release link of the Install section of `README.md` and `README.ru.md` with `src/dev/release/version.sh`, commits them to `main` as `Release <version>` when they change, checks and builds that commit, tags it `v<version>` and creates a draft release. Details are in [CI](ci.md#the-release-workflow).
4. Check the draft on the release page: the title `Voyemu <version>`, the prerelease mark for a version with a suffix, the notes of the changelog section and the three archives with `SHA256SUMS`. Then publish it.
5. Merge the Homebrew formula as the summary of the run says, see [Homebrew](#homebrew).

A failed run leaves no tag and no release; fix the cause and dispatch again. Its release commit stays on `main`, and the next run uses it unchanged. If a run fails after it created the tag, delete the tag and the draft before the next run.

## Archives

| Host | Archive |
| --- | --- |
| macOS arm64 | `voyemu-<version>-macos-arm64.tar.xz` |
| Linux x64 | `voyemu-<version>-linux-x64.tar.xz` |
| Windows x64 | `voyemu-<version>-windows-x64.zip` |

`SHA256SUMS` next to them lists their SHA-256. Each archive holds one directory, `voyemu-<version>/`:

| Path | Content |
| --- | --- |
| `voyemu` or `voyemu.exe` | The launcher: CLI, supervisor, window and graphics worker |
| `profiles/` | Every profile of the revision of the launcher |
| `notices/` | The Voyemu license, third-party licenses and `dependencies.lock.json` |
| `README.md`, `CHANGELOG.md`, `SECURITY.md`, their Russian versions and `LICENSE` | The texts of the project root |

OEM inputs and images derived from them are never part of a release.

## Installation root

The extracted directory is the installation root: `deps`, `build` and `export` create `.local/` in it, and `build` creates `machines/`, see [local roots](../how/local-roots.md). The launcher selects the root from its own location, so commands need no root option. It takes the first of:

1. The directory of the launcher when it holds `profiles/` or `.local/`, as an extracted archive does.
2. The nearest directory above the launcher that holds `profiles/` and `src/app/`, a source checkout.
3. The working directory when it holds `.local/`.
4. On macOS, `~/Library/Application Support/Voyemu`.

## Project files

`deps`, `build`, `export` and `check` read the content of a few files of the source tree: the pins of `src/app/toolchain.json` and `src/prepare/`, the QNX guest scripts, screen configuration and MCU layouts of `src/guest/qnx/`, the steering-wheel routes and the splash image. `src/app/project_files.cmake` embeds copies of exactly these files in the launcher at build time; a root with `src/` reads its tree, an installation without `src/` reads the copies. During a session the cluster adapter takes the MCU layouts from the copies in both cases. The Java helper takes the toolchain manifest from its request and the AudioPolicy helper sources from its own JAR.

Preparation uses the pinned Java helper and guest Java assets even in a source checkout. An unpublished asset stops preparation with `ASSET_MISSING` and starts no source build, see [installing release assets](ci.md#installing-release-assets). Prepared machines keep checksums of their embedded files, not compatibility checks against the current authoring sources. Preparation still detects changes to inputs during the operation and verifies external pins and output artifacts. Recipes that build CI assets from source run in a source checkout.

## Building the archives

```sh
cmake --install .local/build/native --component Runtime --prefix "$PWD/.local/build/stage"
src/dev/release/archive.sh 1.0.0-beta1 linux-x64 .local/build/stage .local/build/release
```

The `Runtime` install component of CMake holds the launcher, `notices/` and the window artwork of `profiles/common/`. `archive.sh VERSION HOST STAGE OUTPUT` takes the launcher and `notices/` from it, adds the tracked files of `profiles/` and the root texts and writes the archive of `HOST` with its `.sha256` file to `OUTPUT`. Entries are sorted, directories have mode 755, files 644 and the launcher 755, owner and group are 0, and every time is 00:00 UTC of `VOYEMU_RELEASE_DATE` in the HEAD commit, or `SOURCE_DATE_EPOCH` when it is set, so a rerun writes the same bytes. The script runs on Linux with git, GNU tar and xz; the [ZIP packer](ci.md#packing-zip-archives) packs the Windows zip with the CMake in `CMAKE`, by default `cmake`, and the pinned 7-Zip, so its entries follow the path components and its times the 2-second steps of a DOS time. The CTest `release_archive` builds the Linux and Windows archives twice, compares them, checks their layout and runs the extracted Linux launcher without `src/`.

## Homebrew

On macOS arm64 and Linux x64, `brew install voyemu/tap/voyemu` installs the archive of the host from the latest release published for all hosts, including prereleases. The formula is `Formula/voyemu.rb` of the `voyemu/homebrew-tap` repository; `src/dev/release/homebrew/voyemu.rb.in` is its template, and `src/dev/release/homebrew.sh VERSION REPOSITORY SHA256SUMS OUTPUT` fills in the version, the archive URLs and their SHA-256. The `release` workflow pushes the formula of a draft to the branch `voyemu-<version>` of the tap, because its archive URLs work only after publication; the run summary gives the commands that merge it. When the bot has no access to the tap, the summary lists the `url` and `sha256` lines for a manual update, and the run artifact `release` holds the whole formula. The formula keeps the launcher and `profiles/` in the keg and copies both to `var/voyemu` of the Homebrew prefix after every installation; `bin/voyemu` runs the copied launcher, so `var/voyemu` is the installation root and its `.local/` and `machines/` outlive upgrades. The test of the formula runs `voyemu --version`.

## Release assets

Development kernels and the other CI-built inputs of preparation are published as GitHub release assets under their own tags by the assets workflow, see [CI](ci.md).
