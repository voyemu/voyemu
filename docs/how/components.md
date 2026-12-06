# Components and recipes

A profile changes the OEM firmware only through declared recipes and components. Preparation applies them to exact OEM bytes and stops on any mismatch, so a machine is the same wherever it is prepared. APK and DEX work runs in Java without a user JDK, see [Java preparation](../why/java-preparation.md).

## Components

A component is a directory `components/<name>/` with `component.json`, inside a profile or, as a [shared file](profiles-machines.md#shared-files), in `profiles/common/` or `profiles/common-<platform>/`. `profile.json` lists the components it uses under `components` as a name and a path. The `type` field of `component.json` says what preparation builds:

| Type | Result |
| --- | --- |
| `apk` | An Android application built from sources, signed with the declared key |
| `jar` | A Java library for the guest framework |
| `native` | A native guest executable or library, built in CI with the pinned NDK and downloaded by its pin |
| `native-library-archive` | Native libraries taken from a pinned archive |

Third-party sources and archives inside a component are pinned by URL and SHA-256 in its `component.json`, see [pins](../why/pins.md).

Several profiles can build one component from shared sources. Their `component.json` lists under `sourceFiles` which files of a component in `profiles/common/`, or in `profiles/common-<platform>/` when only profiles of one platform share them, the build takes, including the variant files of their firmware generation, and `sourceEdits` names exact text edits that adapt the shared sources to their firmware, for example by removing an API that their firmware does not declare. An edit whose original text is not found stops preparation. A `native` component takes shared C sources through `sourceFiles` too, without edits.

Every `native` component is built in CI and pinned by `<profile>/<component>` in `androidNativeComponents` of `src/app/toolchain.json`, also when another profile builds the same bytes; its `component.json` carries no pin. The x86_64 output of a profile with an x86_64 guest has its own pin `<profile>/<component>/x86_64`; a library that an ARM64 OEM process loads through Native Bridge declares `abi` `arm64-v8a` and keeps the ARM64 pin on every guest. Preparation downloads the published file and never compiles a component, see [the android-native workflow](../dev/ci.md#the-android-native-workflow).

The `abi` field of a native library names the architecture of the process that loads it. Preparation checks the ELF architecture and SHA-256 before installing the library in the machine.

## Recipes and guards

A recipe is an entry under `patches` in `profile.json`. It names its input, such as `original:Launcher` for an OEM APK, the components it uses, the list of steps and the signing key. A step is a JSON file in `patches/` of the profile or a [shared](profiles-machines.md#shared-files) one, with a list of operations: line edits in decompiled sources, added DEX files, removed entries, library declarations and class merges.

The guard is the exact original bytes: each OEM input is pinned by SHA-256 in `profile.json`, and a line edit also pins the SHA-256 of its result. Any difference stops preparation before a changed file reaches a machine. OEM package identities stay unchanged; Voyemu's own Android components and the Java classes of preparation use `com.voyemu.*`.

For an Android 11 x86_64 target with Native Bridge, recipes for original ARM64 OEM APKs and JARs, and their ARM64 library archives, retain the ABI of the OEM recipe. Recipes for the SDK system image use the guest ABI. File hashes and the expected instructions in each recipe are checked for both ABIs.

A pinned recipe for a translated ARM64 APK can place an ARM64 JNI library inside that APK so its own class loader resolves the library. The native guest recipes keep their existing layout.

## Installation and guest configuration

After recipes, three sections of `profile.json` finish the guest:

- `install` places artifacts into the guest image: OEM originals, patched files, components and pinned `files/` entries, each with a target path and mode. A file with `merge` set to `lines` keeps the file of the Android base and adds each line of its source that the file lacks, such as one mount rule in the fstab of the base. Every component that `components` declares must be reached from `install`, directly, through the input or `uses` of a patch, or through the definition of another reached component; otherwise preparation stops with `PREPARATION_COMPONENT_UNUSED` instead of building a machine without it.
- `configure` sets boot properties, Android settings, the home activity and the services that start with the guest.
- `verify` lists the services, activities and home priorities that a verification boot must observe before `runtime.json` is written.

A file of `files/` adds to the guest only what the car has and the Android base lacks. The car declares the feature `android.software.activities_on_secondary_displays` in its vendor image, but a machine runs the vendor image of the emulator: the Android 11 base declares the feature and the Android 9 base does not, so only the Android 9 profiles of the Free/Dreamer platform install `android.software.activities_on_secondary_displays.xml` from `profiles/common-qinggan-09/files/`.

## Development kernels

Some profiles replace the emulator kernel with a development kernel for their Android generation. The recipe lives in `profiles/common-qinggan-09/components/kernel/` or `profiles/common-qinggan-11/components/kernel/`, and Passion uses the variant in `profiles/common-passion/components/kernel/`, the `qinggan-11` recipe with 802.1Q VLAN support; the `kernels` workflow builds it from pinned sources and publishes the image as a release asset `kernel-<name>-<key8>`. A profile can name the recipe under `android.development_kernel`; a [build target](profiles-machines.md#build-targets) of another guest ABI names it explicitly under `developmentKernel`. The launcher resolves the recipe by the guest ABI into the full pin in `developmentKernels` of `src/app/toolchain.json` before preparation. Inline pins still work, and prepared machines keep their exact descriptor. The release of an image for an ABI other than that of the base recipe is `kernel-<name>-<abi>-<sha8>`. See [CI](../dev/ci.md); the reasons are in [development kernels built in CI](../why/guest-kernels.md).
