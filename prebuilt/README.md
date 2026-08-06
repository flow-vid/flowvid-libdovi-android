# Prebuilt libdovi — optional CI speed-up

Committing the four `libdovi.a` static libraries (and the C headers) here lets the CI workflow skip
the ~5 min Rust/cargo-c build on every run — the workflow auto-detects these files and only builds
from source when they're missing.

## Layout

```
prebuilt/
  libdovi-arm64-v8a.a
  libdovi-armeabi-v7a.a
  libdovi-x86.a
  libdovi-x86_64.a
  include/libdovi/rpu_parser.h   (headers are identical across ABIs — one copy)
```

## How to seed

1. Build locally with the Android NDK + Rust, or grab `libdovi-*.a` and `include/libdovi` from the
   assets of any release that built from source (the workflow publishes them).
2. Put them in the layout above.
3. Commit and push. Next tag → the workflow's "Check for prebuilt libdovi.a files" step finds them
   and skips the Rust build (CMake compiles only the small JNI bridge).

## Keep it in sync

The prebuilt files must match the pinned `dolby_vision` crate (see `LIBDOVI_REF` in
`.github/workflows/build-and-publish.yml`). When bumping `LIBDOVI_REF`, rebuild and re-commit these
files, or temporarily delete them so CI builds from source for that release.
