# Contributing

- Follow [CONTRIBUTING.md](CONTRIBUTING.md); keep AGENTS.md to mandatory rules only
- English for commits, comments, reviews, and PR descriptions
- One commit = one logical change with its code, tests, and docs
- Review the final diff; keep it scoped; no unrelated refactors, cleanup or formatting; no speculative abstractions, settings or error handling
- Preserve user changes; regenerate artifacts through their sources
- Keep OEM files out of the repository, CI and releases; keep machine disks and secrets out of the repository

# Documentation

- Canonical docs in `docs/`, claims verified against code; concise Markdown: no emoji, no hard wraps, one line per paragraph
- Update English and Russian page pairs together; link each page from its language index in reading order; follow the [docs structure](docs/index.md), [EN](docs/GLOSSARY.md)/[RU](docs/GLOSSARY.ru.md) glossaries, and [RU prose rules](docs/GLOSSARY.ru.md#русская-проза)
- Describe each feature once for all hosts, link its explanation, and report untested hosts as verification gaps
- Shared profile behavior in `docs/how/`; profile pages hold only firmware differences; README stays short and names the OEM files users import
- No acceptance logs, check counts, candidate SHAs, private hosts or processes, or unpublished profiles in public docs

# Implementation

- Run exactly what the car runs; add only what the emulator needs, with a stated reason; reuse original firmware implementations everywhere, emulating only missing hardware and its interfaces, never firmware logic
- One profile and recipe per firmware; every feature on all supported hosts and guest architectures
- Authoring profiles come from `profiles/`; each prepared machine embeds its launch profile and resources and runs on compatible hosts without rebuilding, the original checkout, or build inputs
- Follow the [local layout](docs/how/local-roots.md); share one canonical copy of pinned host tools; `voyemu check` stays read-only: no installation, downloads, or guest startup
- Keep a live vehicle and its update archive equivalent, self-sufficient fetch sources
- Before 1.0.0: no legacy readers, migrations, or fallbacks; schema version 1
- Share feature logic across hosts; isolate host differences in [thin backends](docs/why/single-implementation.md); select behavior by profile properties, never by concrete profile IDs in production code or CI
- Name code, steps, and files by mechanism or platform, never by firmware like `a9` or `731`; profile-shared content lives once, in `profiles/common*` or shared code; a profile holds only originals, pins, and properties
- Pin built assets once by content, OEM inputs only in profile data; pin external downloads, device imports, and third-party code via [pins](docs/dev/pins.md); never pin repository files; new dependencies at latest release unless a reason is documented
- Build Release without debug symbols; concept-first type names; configure tools only through `config/config-*`
- CMake for build logic; [Java](docs/why/java-preparation.md) for APK/JAR/DEX preparation and input acquisition; C++ for the rest of the launcher; Java, CMake, or C++ for checks and generators; shell only for short glue
- Failures report [VoyemuError codes](docs/why/error-codes.md); `_UNKNOWN` only for unknown outcomes
- Define observable behavior, failure handling, and regression tests before changing persistent state, recovery, protocols, or trust boundaries

# Verification

- C++ tests next to their code; Java preparation tests under `src/prepare/test`; update affected tests, mocks, and fixtures when behavior or types change
- Test behavior, not source text or repository file hashes; reproduce bugs with a failing test first, when practical; build affected targets, run relevant tests, and report skipped checks and why
- Isolate concurrent tests from each other and user data. Clean up their processes and temporary files even on failure. Testing real images on a dedicated machine is allowed
- Verify guest changes on a running machine, not just with synthetic tests. Report untested scenarios and hosts
- CI portability: start a copied, stopped machine in a clean compatible installation with only destination host dependencies; every enabled guest reaches readiness
- Enable the [pre-commit hook](CONTRIBUTING.md#checks-before-commit); fix its [lint findings](docs/dev/checks.md) or document the suppression reason; serialize builds sharing a build directory
- After a destructive operation without a clear result, check what changed before retrying
- Reclaim only reproducible test outputs with no active or pending consumers; check shared backing files first and keep diagnostics

# Releases

- Each release changelog keeps unresolved known issues and limitations in their own section
