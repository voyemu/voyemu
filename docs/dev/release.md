# Release

A release is one version of the launcher, packed for each host together with the profiles of the same revision. The `release` workflow sets the version, builds the archives and drafts the GitHub release, see [releasing a version](#releasing-a-version).

## Version

`src/app/CMakeLists.txt` sets `VOYEMU_VERSION` and `VOYEMU_RELEASE_DATE` independently of the commit and build time. `voyemu --version`, the About panel of the [window](../how/window.md) and the `info` operation of the [Voyemu API](../how/api.md) report the version. If the date is set (`YYYY-MM-DD`), About shows it in the interface language and `info` returns `release_date`. Otherwise About shows only the version and `info` omits `release_date`. A date does not prove publication: check [GitHub Releases](https://github.com/voyemu/voyemu/releases).

A version with a suffix after `-`, such as `1.0.0-beta1`, is a prerelease: the `release` workflow marks it as a GitHub prerelease. A version without a suffix, such as `1.0.0`, is a stable release. The release notes are the section of the version in `CHANGELOG.md` under the heading `## <version> — <date>`.

The first `##` heading in both changelogs must match `VOYEMU_VERSION` and, if dated, `VOYEMU_RELEASE_DATE`. The [release version check](checks.md#release-version-check) requires an empty date for an undated heading. Open `## <version>` in both files, update `VOYEMU_VERSION` and clear `VOYEMU_RELEASE_DATE` in the same commit.

## Releasing a version

Use the `release` workflow for every release. Do not push release tags by hand.

1. Commit matching first sections in `CHANGELOG.md` and `CHANGELOG.ru.md` on `main` (`## <version> — YYYY-MM-DD`). Set the same date in `VOYEMU_RELEASE_DATE`.
2. Dispatch the workflow on `main` with the version, for example:

   ```sh
   gh workflow run release.yml --ref main -f version=1.0.0-beta8
   ```

3. The workflow stops if the version is malformed, its tag exists or a changelog heading is not `## <version> — <date>`. It sets `VOYEMU_VERSION`, `VOYEMU_RELEASE_DATE` and the release link of the Install section of `README.md` and `README.ru.md` with `src/dev/release/version.sh`, commits them to `main` as `Release <version>` when they change, checks and builds that commit, tags it `v<version>` and creates a draft release. Details are in [CI](ci.md#the-release-workflow).
4. Check the title `Voyemu <version>`, prerelease flag, English notes, three archives and `SHA256SUMS` in the draft. Then publish it.
5. Merge the [Homebrew](#homebrew) formula or update it manually as described in the run summary.

A failure does not roll back a commit already pushed to `main`. The workflow creates the tag before the draft and updates the Homebrew branch afterwards. Check which steps succeeded before retrying: an existing tag blocks a new dispatch. If only the tap update failed, use the formula from the `release` artifact after publication.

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

1. The directory of the resolved launcher if it contains `profiles/` or at least one of `.local/machines/`, `.local/toolchains/` and `.local/work/`.
2. The nearest ancestor of the launcher with both `profiles/` and `src/app/` (a source checkout).
3. The working directory if it contains one of the three `.local/` directories above.
4. On macOS, an existing installation with `voyemu` and `profiles/` in `~/Library/Application Support/Voyemu`.

Keep the archive together. A launcher on its own does not install the missing files. Links to the launcher or the installation directory work, but the directories used to identify the root must be ordinary directories. On macOS Voyemu resolves links in `HOME`, not in the installation path below it.

## Project files

`deps`, `build`, `export` and `check` read the content of a few files of the source tree: the pins of `src/app/toolchain.json` and `src/prepare/`, the QNX guest scripts, screen configuration and MCU layouts of `src/guest/qnx/`, the steering-wheel routes and the splash image. `src/app/project_files.cmake` embeds copies of exactly these files in the launcher at build time; a source checkout reads its tree, other installations read the copies. During a session the cluster adapter takes the MCU layouts from the copies in both cases. The Java helper takes the toolchain manifest from its request and the AudioPolicy helper sources from its own JAR.

Preparation uses the pinned Java helper and guest Java assets even in a source checkout. An unpublished asset stops preparation with `ASSET_MISSING` and starts no source build, see [installing release assets](ci.md#installing-release-assets). Prepared machines keep checksums of their embedded files, not compatibility checks against the current authoring sources. Preparation still detects changes to inputs during the operation and verifies external pins and output artifacts. Recipes that build CI assets from source run in a source checkout.

## Building the archives

On Linux, set `VERSION` to the version of the launcher built from `HEAD`.

```sh
cmake --install .local/work/example/build --component Runtime --prefix "$PWD/.local/work/example/stage"
src/dev/release/archive.sh "${VERSION:?}" linux-x64 .local/work/example/stage .local/work/example/release
```

The `Runtime` install component of CMake holds the launcher, `notices/` and the window artwork of `profiles/common/`. `archive.sh VERSION HOST STAGE OUTPUT` takes the launcher and `notices/` from it, adds the tracked files of `profiles/` and the root texts and writes the archive of `HOST` (`linux-x64` or `macos-arm64`) with its `.sha256` file to `OUTPUT`. Entries are sorted, directories have mode 755, files 644 and the launcher 755, owner and group are 0, and every time is 00:00 UTC of `VOYEMU_RELEASE_DATE` in the HEAD commit, or `SOURCE_DATE_EPOCH` when it is set, so a rerun writes the same bytes. The script runs on Linux with git, GNU tar and xz. The CTest `release_archive` builds the Linux archive twice, checks its layout and runs the extracted launcher without `src/`.

On Windows, `windows-native` verifies full LTO for the launcher and its inputs, rejects PDB files and installs `Runtime` from that build. `src/dev/release/windows.cmake` checks the checkout against `REVISION` and reads the vendor license pins from that commit. `WindowsArchive.java` uses the pinned Windows JDK to verify the notices and pack the installed executable, vendor licenses and exact Git blobs of the other notices, profiles and root texts. It writes file entries in path component order with the modes above, Deflate level 9 and UTC times rounded down to two seconds. For an undated development build without `SOURCE_DATE_EPOCH`, CI uses the commit time. A release requires a date and the requested version.

On a push to `main`, check the log for two byte-identical ZIPs and the entry count. The job verifies every entry, checks SHA-256 and modes independently, extracts the ZIP, compares the executable with the LTO build and runs `--version` and `--help`. During release, compare this job’s checksum in the release run with `SHA256SUMS` in the combined `release` artifact. `windows-archive` verifies that artifact on Windows before tagging.

## Homebrew

On macOS arm64 and Linux x64, `brew install voyemu/tap/voyemu` installs the host archive pinned in the tap, which may be a prerelease. The formula is `Formula/voyemu.rb` of the `voyemu/homebrew-tap` repository; `src/dev/release/homebrew/voyemu.rb.in` is its template, and `src/dev/release/homebrew.sh VERSION REPOSITORY SHA256SUMS OUTPUT` fills in the version, the archive URLs and their SHA-256. The `release` workflow pushes the formula of a draft to the branch `voyemu-<version>` of the tap, because its archive URLs work only after publication; the run summary gives the commands that merge it. When the bot has no access to the tap, the summary lists the `url` and `sha256` lines for a manual update, and the run artifact `release` holds the whole formula. The formula keeps the launcher and `profiles/` in the keg and copies both to `var/voyemu` of the Homebrew prefix after every installation; `bin/voyemu` runs the copied launcher, so `var/voyemu` is the installation root and its `.local/` and `machines/` outlive upgrades. The test of the formula runs `voyemu --version`.

## Release assets

Development kernels and the other CI-built inputs of preparation are published as GitHub release assets under their own tags by the assets workflow, see [CI](ci.md).
