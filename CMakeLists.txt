cmake_minimum_required(VERSION 3.27)
project(hypr-supersize LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

# The pure layout tree: no Hyprland needed, so the tests build anywhere.
add_executable(tree_test tests/tree_test.cpp)
enable_testing()
add_test(NAME tree COMMAND tree_test)

option(SUPERSIZE_TESTS_ONLY "Build only the unit tests (no Hyprland headers needed)" OFF)
if(SUPERSIZE_TESTS_ONLY)
  return()
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(deps REQUIRED IMPORTED_TARGET hyprland)

add_library(hypr-supersize SHARED src/main.cpp src/SupersizeAlgorithm.cpp)
set_target_properties(hypr-supersize PROPERTIES PREFIX "")
target_link_libraries(hypr-supersize PRIVATE PkgConfig::deps)
target_compile_options(hypr-supersize PRIVATE -Wall -Wextra -Wno-unused-parameter -fno-gnu-unique)
