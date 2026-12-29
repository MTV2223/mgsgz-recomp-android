# Ground Zeroes, recompiled with ReXGlue.
cmake_minimum_required(VERSION 3.25)
project(mgsgz LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(rexglue 0.16.0 REQUIRED CONFIG)
rexglue_project(mgsgz OUTPUT_DIR generated/mgsgz)
include(../common/recomp.cmake)
recomp_game(mgsgz LABEL "MGS GZ Recomp" VERSION 0.14 VERSION_CODE 14)
