cmake_minimum_required(VERSION 3.22.1)
project(flowvid_libdovi)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The FlowVid JNI bridge + libdovi, packaged as a shared library.
# The bridge uses JNI_OnLoad + RegisterNatives (no app-package-name coupling).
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
