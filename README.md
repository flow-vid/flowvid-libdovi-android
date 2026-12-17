# flowvid-libdovi-android

Android AAR for Dolby Vision Profile 7 to Profile 8.1 RPU conversion. It bundles the MIT-licensed
[`libdovi`](https://github.com/quietvoid/dovi_tool) library behind a small JNI bridge for FlowVid's
Media3 playback path.

## Scope and limitation

The bridge rewrites Dolby Vision metadata. It does not decode or re-encode video.

- Profile 7 MEL can be converted to a single-layer Profile 8.1 metadata path without enhancement
  layer picture data loss.
- Profile 7 FEL contains real enhancement-layer picture data. This bridge drops enhancement-layer
  NAL units, so it cannot preserve full FEL output. FlowVid uses its HDR10 fallback for detected FEL.
- Length-delimited samples are supported. Annex-B sample processing is currently a fail-closed
  fallback in `bridge/dovi_jni.cpp`.

The JNI methods use exported `Java_com_flowvid_libdovi_DoviBridge_*` names. `JNI_OnLoad` does not
perform class lookup or `RegisterNatives`, which avoids class-loader failures on some 32-bit TVs.

## Reproducible release build

The tag-triggered workflow builds every release from pinned source and toolchain inputs. A release
is populated as a draft, checked by digest, and only then published under GitHub immutability.

| Input | Pin |
| --- | --- |
| libdovi | `d1abe0e27ff2c7ab3339614d06db9f8a058af6b2` (tag `libdovi-3.4.0`) |
| Rust | `1.92.0` |
| cargo-c | `0.10.21` |
| Android NDK | `27.2.12479018` |
| Android platform | API 21 |
| ABIs | arm64-v8a, armeabi-v7a, x86, x86_64 |

From v0.1.5 on the 64-bit libraries are linked for 16 KB memory pages. The workflow checks the
alignment and the GNU build-id of the stripped libraries before it publishes.

A release contains the versioned AAR, four static `libdovi` archives, `build-manifest.txt`,
`SHA256SUMS.txt` and a GitHub build-provenance attestation. GitHub Actions dependencies are pinned to
full commit SHAs.

The current immutable release is [`v0.1.4`](../../releases/tag/v0.1.4). Its AAR SHA-256 is
`a80328c83e60843390278e2fd0522d9fef76d3048543bb965e8116ef2e0f141c`. It is the same build as the earlier v0.1.3 (GitHub reserves the tag names of immutable
releases permanently, so it was republished under a new tag after the repository was recreated). From v0.1.3 on the JNI
library is stripped (`--strip-unneeded`, dynamic symbols kept), which took the AAR from 7.7 MB to 3.1 MB.

Maintainers create a later release by running the workflow with a `version` input (which tags and
publishes in one run), or by pushing a new semantic-version tag, after reviewing the pinned
inputs. The workflow rejects a tag that does not match the Gradle artifact version.

```sh
git tag vX.Y.Z
git push origin main
git push origin vX.Y.Z
```

## Usage

Download the AAR from [Releases](../../releases), place it in the Android client's `libs` directory
as `flowvid-libdovi.aar`, and reference it with Gradle:

```kotlin
implementation(files("libs/flowvid-libdovi.aar"))
```

The consuming class is `com.flowvid.libdovi.DoviBridge`. Conversion failures return control to the
client so it can use its normal HDR10 or alternate-player fallback.

## License

- Build scripts, JNI bridge and documentation: MIT, see [LICENSE](LICENSE).
- Bundled libdovi: MIT, see [NOTICE](NOTICE).

Keep the libdovi copyright notice and source link in the consuming application's license screen.
