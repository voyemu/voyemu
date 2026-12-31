# Free 7.3.1 Phone producer tests

From the repository root, run `java src/prepare/test/phone-producer/Run.java . EXACT_PHONE_APK` with JDK 25. Replace `EXACT_PHONE_APK` with the path to the original Phone APK.

The optional third argument selects an isolated source overlay for review. The runner uses the libraries in `.local/toolchains/jar-<sha256>.jar`, Android SDK Platform 34, and D8 and apksigner from Build Tools 36.1.0; it downloads nothing and changes no canonical source or OEM input. It retains bounded evidence under a fresh `phone-producer-tests-UUID` directory in `$VOYEMU_WORK_DIR/tmp` when the workspace is exported, or `.local/work/tmp` otherwise.

Tests cover semantic owner/member inverse contracts independent of input acquisition pins; manifest ownership, provider permissions and binary XML preservation; wrong profile/API/theme/duplicate/truncated manifests; shared provider source integrity and own-only API30 D8 output; source metadata API matching; ordinary source ProfileRegistry and Artifacts peer/Phone graph, local platform signature and original code/asset byte preservation.

The signed package check reads the existing profile platform signing inputs and produces only a local review artifact. It does not install, start a guest, change host capability or prove runtime acceptance.
