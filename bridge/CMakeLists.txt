cmake_minimum_required(VERSION 3.22.1)
project(flowvid_libdovi)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The FlowVid JNI bridge + libdovi, packaged as a shared library.
# The bridge uses name-based JNI exports for com.flowvid.libdovi.DoviBridge.
add_library(flowvid_libdovi SHARED dovi_jni.cpp)

# Prebuilt libdovi C static library (.a) + its headers, passed by the CI workflow.
# Produced from quietvoid's dolby_vision crate (see .github/workflows/build-and-publish.yml).
set(DOVI_LIBDOVI_STATIC_LIB "" CACHE FILEPATH "Path to libdovi static archive (.a)")
set(DOVI_LIBDOVI_INCLUDE_DIR "" CACHE PATH "Path to libdovi C headers")

if(DOVI_LIBDOVI_STATIC_LIB AND DOVI_LIBDOVI_INCLUDE_DIR)
  target_include_directories(flowvid_libdovi PRIVATE "${DOVI_LIBDOVI_INCLUDE_DIR}")
  target_link_libraries(flowvid_libdovi PRIVATE "${DOVI_LIBDOVI_STATIC_LIB}")
  target_compile_definitions(flowvid_libdovi PRIVATE DOVI_REAL_LINKED=1)
endif()

# Rust staticlibs also need the C runtime (dl/m) — listed up front to save a first-run link round-trip.
target_link_libraries(flowvid_libdovi PRIVATE log dl m)

# 64-bit Android devices can use 16 KB memory pages. NDK r27 still links for 4 KB by default, so the
# segment alignment is set here; it has no effect on devices with 4 KB pages.
if(ANDROID_ABI STREQUAL "arm64-v8a" OR ANDROID_ABI STREQUAL "x86_64")
  target_link_options(flowvid_libdovi PRIVATE "-Wl,-z,max-page-size=16384")
endif()

# The app only needs the JNI entry points. Hiding the symbols of the static libraries lets the linker drop
# the code nothing uses.
target_link_options(flowvid_libdovi PRIVATE "-Wl,--exclude-libs,ALL" "-Wl,--gc-sections")

# Strip the release library.
#
# CMAKE_BUILD_TYPE=Release gives -O3 -DNDEBUG but does NOT strip on Android: the linked Rust
# staticlib brings its own debug info with it, and it all ships. Measured on a consumer APK
# (2026-09-07): this was the ONLY unstripped library of the fifteen in there --
#
#   arm64-v8a   6.10 MB  ->  1.87 MB
#   armeabi-v7a 5.10 MB  ->  ~1.6 MB expected
#
# about 7.8 MB, or 9% of a 90 MB APK, for debug info nobody can use in a shipped build. The
# consumer's own AGP strip step cannot do it either: it reports "Unable to strip the following
# libraries, packaging them as they are".
#
# --strip-unneeded, NOT --strip-all: it drops .symtab and the debug sections but keeps .dynsym,
# which is what name-based JNI lookup resolves against. Verified on the stripped output -- all
# three Java_com_flowvid_libdovi_DoviBridge_* exports survive, so nothing about Dolby Vision
# behaviour changes.
if(CMAKE_STRIP AND NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
  add_custom_command(TARGET flowvid_libdovi POST_BUILD
    COMMAND "${CMAKE_STRIP}" --strip-unneeded "$<TARGET_FILE:flowvid_libdovi>"
    COMMENT "Stripping flowvid_libdovi (keeps .dynsym / JNI exports)")
endif()
