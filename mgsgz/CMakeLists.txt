# Ground Zeroes, recompiled with ReXGlue.
cmake_minimum_required(VERSION 3.25)
project(mgsgz LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(rexglue 0.16.0 REQUIRED CONFIG)
rexglue_project(mgsgz OUTPUT_DIR generated/mgsgz)
include(../common/recomp.cmake)
recomp_game(mgsgz LABEL "MGS GZ Recomp" VERSION 0.36 VERSION_CODE 37)

# The native renderer: Fox-Metal's (GPL-3.0) for Vulkan, see fox/ and README.
if (NOT ANDROID)
  find_package(SDL3 REQUIRED CONFIG COMPONENTS Headers PATHS "${rexglue_DIR}/../SDL3")
  set(PLUME_SDL3_VULKAN_ENABLED ON CACHE BOOL "" FORCE)
endif ()
add_subdirectory(../plume plume EXCLUDE_FROM_ALL)
set_target_properties(plume PROPERTIES POSITION_INDEPENDENT_CODE ON)
set(FOX "${CMAKE_CURRENT_SOURCE_DIR}/../fox")
add_library(mgsgz_fox OBJECT ${FOX}/support.cpp ${FOX}/stubs.cpp ${FOX}/gpu_fence_wait.cpp
            ${FOX}/native/backend.cpp ${FOX}/native/renderer.cpp ${FOX}/native/capture.cpp
            ${FOX}/native/shaders.cpp ${FOX}/native/shader_compiler.cpp ${FOX}/native/textures.cpp
            ${FOX}/native/deferred_list.cpp ${FOX}/native/write_watch.cpp ${FOX}/native/draw_guard.cpp
            ${FOX}/native/d3d_hooks.cpp ${FOX}/native/stats.cpp)
target_include_directories(mgsgz_fox BEFORE PRIVATE ../fox-shim ../fox-shaders ${FOX} ${FOX}/native
                           ${CMAKE_CURRENT_SOURCE_DIR} ../third_party_fmt ../third_party_xxhash)
target_compile_definitions(mgsgz_fox PRIVATE FMT_HEADER_ONLY XXH_INLINE_ALL)
target_compile_options(mgsgz_fox PRIVATE -w)
rexglue_setup_host_library(mgsgz_fox)
target_link_libraries(mgsgz_fox PRIVATE plume)
target_include_directories(mgsgz PRIVATE ${FOX})
target_include_directories(mgsgz_common PRIVATE ${FOX})
target_link_libraries(mgsgz PRIVATE mgsgz_fox plume "${rexglue_DIR}/../../libSDL3.so")
if (NOT ANDROID)
  target_link_libraries(mgsgz PRIVATE atomic)
  target_compile_definitions(mgsgz_common PRIVATE MGS2_AUDIO_DUMP)  # gamepad from /tmp/pad.txt
endif ()

# The converted game code, built with what a played mission says of it: which branches and functions run.
# The counts come from a PC build of the same generated files (PGO_GENERATE), for every target.
option(PGO_GENERATE "Count what the game's code runs" OFF)
set(PGO_PROFILE "${CMAKE_CURRENT_SOURCE_DIR}/mgsgz.profdata" CACHE FILEPATH "What PGO_GENERATE counted")
if (PGO_GENERATE)
  target_compile_options(mgsgz_recompiled PRIVATE -fprofile-instr-generate -O2)
  target_link_options(mgsgz PRIVATE -fprofile-instr-generate)
elseif (EXISTS "${PGO_PROFILE}")
  target_compile_options(mgsgz_recompiled PRIVATE "-fprofile-instr-use=${PGO_PROFILE}" -Wno-profile-instr-unprofiled
                         -Wno-profile-instr-out-of-date)
  # What ran often next to each other, what never ran out of the way.
  target_link_options(mgsgz PRIVATE -fuse-ld=lld -Wl,-z,keep-text-section-prefix)
endif ()
