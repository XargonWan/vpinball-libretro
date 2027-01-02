cmake_minimum_required(VERSION 3.20)
project(vpinball_libretro CXX)
set(CMAKE_CXX_STANDARD 20)
execute_process(COMMAND git -C ${CMAKE_SOURCE_DIR}/third-party/vpinball rev-parse --short=12 HEAD
  OUTPUT_VARIABLE VPX_REV OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
add_library(vpinball_libretro SHARED src/libretro.cpp)
target_include_directories(vpinball_libretro PRIVATE include)
if(ANDROID)
  target_link_libraries(vpinball_libretro PRIVATE ${CMAKE_DL_LIBS} log) # pthread is part of bionic's libc
else()
  target_link_libraries(vpinball_libretro PRIVATE ${CMAKE_DL_LIBS} pthread)
endif()
target_compile_definitions(vpinball_libretro PRIVATE VPX_REVISION="${VPX_REV}")
set_target_properties(vpinball_libretro PROPERTIES PREFIX "" CXX_VISIBILITY_PRESET hidden)
