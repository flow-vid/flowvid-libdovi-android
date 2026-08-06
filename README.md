# flowvid-libdovi-android

Dolby Vision **Profile 7 → 8.1** RPU conversion for Android, packaged as an AAR.

Bundles [libdovi](https://github.com/quietvoid/dovi_tool) (quietvoid's Dolby Vision RPU library,
**MIT**) behind a small JNI bridge so a **closed-source** app can convert dual-layer DV7 RPUs to
single-layer DV8.1 **on the fly during playback**.

## Why this exists

FlowVid is a closed-source, commercial streaming app (TV + phone). On devices that have a
**Dolby Vision display but a single-layer (Profile-8) decoder** — TCL/MediaTek TVs, Fire TV, Xiaomi
boxes, Chromecast with Google TV — a Profile 7 (dual-layer Blu-ray) stream cannot play natively.
Today FlowVid either strips it to HDR10 or routes it to libmpv. This library instead **rewrites the
DV metadata** (RPU) from Profile 7 to Profile 8.1 so ExoPlayer's hardware DV decoder can show
**real Dolby Vision**. It is a metadata rewrite, **not a re-encode**: pixels, bitrate and network
demand are unchanged; the per-frame cost is microseconds on the tiny RPU NALs only.

## Build

GitHub Actions builds the AAR on a version tag:

```sh
git tag v0.1.0 && git push --tags
```

The workflow installs the Android NDK (+ Rust + cargo-ndk), builds `libdovi.a` for each ABI from
quietvoid's `dolby_vision` crate at a pinned version, compiles the JNI bridge (`bridge/dovi_jni.cpp`,
plain C++, `RegisterNatives` — no package-name coupling), and attaches
`flowvid-libdovi-release.aar` to a GitHub Release.

| Setting      | Value |
| ------------ | ----- |
| libdovi      | pinned quietvoid/dovi_tool `dolby_vision` crate (see workflow) |
| ABIs         | arm64-v8a (mandatory), armeabi-v7a, x86, x86_64 |
| NDK          | `27.2.12479018` |
| JNI          | `JNI_OnLoad` + `RegisterNatives` (app-independent package path) |

> The exact libdovi build step is **reconciled on the first CI run** (Rust/cargo-ndk version vs the
> pinned crate). The same was true for the media3-ffmpeg first run — expect one or two iterations.

> The bridge's C API calls were reconciled against the pinned `rpu_parser.h` on the first real
> compile (v0.0.6): there is **no `dovi_has_error`** — libdovi stores parse/convert errors inside
> the opaque `DoviRpuOpaque` and you read them with `dovi_rpu_get_error()` (null on success). The
> length-delimited rewrite path re-prefixes each converted NAL with its AVCC length. Annex-B
> framing is still scaffold (returns 0 → app falls back to strip/mpv).

> **JNI signature (v0.0.9):** `nativeProcessVideoSample` is registered as `([BIII[BZIZ)[I` — three
> ints (`sampleLen, nalFormat, nalLengthFieldLength`) before the `outBuffer` byte array. The app's
> `com.flowvid.libdovi.DoviBridge` must declare exactly that.

> **Prebuilt libdovi model (2026-08-06):** commit `prebuilt/libdovi-<abi>.a` + `include/libdovi` to
> skip the ~5 min Rust build on every run (workflow auto-detects; see `prebuilt/README.md`). The
> workflow publishes the `.a` files as release assets to seed it.

## Usage

Download the `.aar` from [Releases](../../releases), place it in the app's `libs/`, and add:

```kotlin
implementation(files("libs/flowvid-libdovi.aar"))
```

The app declares a small Kotlin `DoviBridge` object that `System.loadLibrary("flowvid_libdovi")`
and calls the registered native methods (the class path is free-form because the bridge uses
`RegisterNatives`, not symbol-name matching):

```kotlin
object DoviBridge {
    init { System.loadLibrary("flowvid_libdovi") }
    external fun bridgeAvailable(): Boolean
    external fun convertDv7RpuToDv81(payload: ByteArray, mode: Int): ByteArray?
    external fun processVideoSample(
        sample: ByteArray, sampleLen: Int, nalFormat: Int, nalLengthFieldLength: Int,
        outBuffer: ByteArray, convertDovi: Boolean, doviMode: Int, stripDoviRpu: Boolean
    ): Int
}
```

When `bridgeAvailable()` is false (or a conversion returns a fallback code), the app falls back to
its existing strip-to-HDR10 / mpv paths — the conversion is strictly additive.

## License

- This repository's own build scripts, JNI bridge and documentation: **MIT** — see [LICENSE](LICENSE).
- Bundled **libdovi**: **MIT** (quietvoid) — see [NOTICE](NOTICE).

libdovi is permissive (no copyleft), so it may be linked into a closed-source commercial app; the
copyright notice must be preserved (ship it in the app's in-app licenses screen).
