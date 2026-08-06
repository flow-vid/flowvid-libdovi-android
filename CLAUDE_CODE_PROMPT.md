# Claude Code prompt — flowvid-libdovi-android (paste the block below)

You are working on a Windows machine. Do not ask me questions — everything you need is below.
Use the `gh` CLI for GitHub and iterate autonomously until it works.

## CONTEXT (why this exists)
FlowVid is a CLOSED-SOURCE, COMMERCIAL Android TV app (`com.flowvid.tv`, owner `FxPandaa`, public
build repos under the `flow-vid` GitHub org). On devices with a Dolby Vision display but a
single-layer (Profile-8) decoder (TCL/MediaTek, Fire TV, Xiaomi boxes, Chromecast with Google TV),
a dual-layer Dolby Vision **Profile 7** stream cannot play natively — FlowVid currently strips it to
HDR10 or routes it to libmpv. This repo builds the piece that converts **DV7 RPU → DV8.1 on the
fly** (libdovi) so ExoPlayer's hardware DV decoder shows real Dolby Vision. It is a **metadata
rewrite, not a re-encode**.

## HARD CONSTRAINTS (never violate)
1. **libdovi only (MIT).** Use quietvoid's `dolby_vision` crate / C-compatible libdovi. Do NOT touch
   GPL/AGPL code. **Do NOT copy any code from NuvioTV/NuvioMobile** (their app is GPL-3.0) — the JNI
   bridge and CMake here are OUR OWN implementation. libdovi's MIT header is fine to call; nothing else
   may be copied.
2. The JNI bridge is plain C++ (no Rust). It must use `JNI_OnLoad` + `RegisterNatives` so the `.so` is
   NOT coupled to a specific app package path (the consuming app's Kotlin class can live anywhere).
3. **Never re-encode video.** The bridge only: parses NAL units, drops the DV enhancement layer
   (NAL type 63 / layer id > 0), converts the RPU (NAL type 62) via `dovi_convert_rpu_with_mode`,
   and rewrites the codec string to `dvhe.08`. Base-layer bytes are passed through untouched.
4. arm64-v8a is MANDATORY (the TV is arm64). armeabi-v7a, x86, x86_64 are nice-to-have (phone).
5. When the bridge is unavailable OR a conversion fails, return a fallback code so the app can drop
   back to its existing strip-to-HDR10 / mpv path. The conversion must be strictly additive.
6. The app repo (FlowVidTV) stays PRIVATE/closed-source. This build repo is PUBLIC under the
   `flow-vid` org (build tooling + MIT upstream — that does NOT make the app open-source).

## A SCAFFOLD ALREADY EXISTS — use it
Path: `C:\Users\nandi\Desktop\codeprojects\FlowVid\build-repos\flowvid-libdovi-android\`
Contains `README.md`, `LICENSE`, `NOTICE`, `CLAUDE_CODE_PROMPT.md`,
`.github/workflows/build-and-publish.yml`, `bridge/CMakeLists.txt`, `bridge/dovi_jni.cpp`. The
workflow/CMake are a strong starting point, but the exact libdovi build step (Rust `cargo-ndk`
version vs the pinned `dolby_vision` crate, NDK version, AAR assembly) is version-specific —
expect to reconcile it against the pinned crate's own build docs on the first run.

## DO THIS (autonomously, iterate until green)
1. Create a NEW PUBLIC GitHub repo under the `flow-vid` org: `gh repo create flow-vid/flowvid-libdovi-android --public`.
   (If you lack org permissions, fall back to `FxPandaa/flowvid-libdovi-android` and tell me.)
2. Initialize it from the scaffold folder (all files at the repo root). Commit + push to `main`.
3. Trigger a build: `git tag v0.1.0 && git push --tags`.
4. Watch the run: `gh run watch` (or `gh run list` / `gh run view --log-failed`).
5. If it FAILS: read the logs and reconcile (common fixes: Rust/cargo-ndk version, NDK version,
   the `dolby_vision` crate's C-build feature flags, missing apt deps like nasm, the AAR zip layout
   `jni/<abi>/libflowvid_libdovi.so` + `AndroidManifest.xml`). Commit, push a new tag (v0.1.1, -2, ...),
   retry. Repeat until the workflow SUCCEEDS and produces `flowvid-libdovi-release.aar` on a GitHub
   Release. Keep the HARD CONSTRAINTS intact.
6. Download the AAR to: `C:\Users\nandi\Desktop\codeprojects\FlowVid\FlowVidTV\app\libs\flowvid-libdovi.aar`
7. In `C:\Users\nandi\Desktop\codeprojects\FlowVid\FlowVidTV\app\build.gradle.kts` dependencies, add:
   `implementation(files("libs/flowvid-libdovi.aar"))`
8. Build FlowVidTV: `cd C:\Users\nandi\Desktop\codeprojects\FlowVid\FlowVidTV ; .\gradlew.bat :app:assembleStaging`
   Confirm BUILD SUCCESSFUL and the AAR's `libflowvid_libdovi.so` is packaged with no duplicate-lib
   errors.
9. In `FlowVidTV/app/src/main/java/com/flowvid/tv/ui/screens/SettingsScreen.kt`, add a `LicenseEntry`
   for libdovi to the `OpenSourceLicensesOverlay` list (name "libdovi", license "MIT",
   sources = listOf("github.com/quietvoid/dovi_tool")).
10. Do NOT modify any other part of FlowVidTV, do NOT touch the mpv/media3-ffmpeg dependencies, do
    NOT change renderer code.
11. When done, report: the repo URL, the Release/AAR URL, that FlowVidTV builds, and that the
    licenses entry was added. The in-player wiring (DolbyVisionPolicy CONVERT_TO_DV81 + extractor
    convert mode + PlayerSourceRecoveryPolicy) is a SEPARATE later step — do not implement it here.
