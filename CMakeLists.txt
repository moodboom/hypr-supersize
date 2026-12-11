cmake_minimum_required(VERSION 3.27)
project(hypr-supersize LANGUAGES C CXX)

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
pkg_check_modules(deps REQUIRED IMPORTED_TARGET hyprland wayland-server)

# The session-management protocol (src/session.cpp): server code from its XML.
set(SESSION_XML ${CMAKE_SOURCE_DIR}/protocols/xx-session-management-v1.xml)
set(GEN ${CMAKE_BINARY_DIR}/gen)
file(MAKE_DIRECTORY ${GEN})
add_custom_command(OUTPUT ${GEN}/xx-session.h ${GEN}/xx-session.c
  COMMAND wayland-scanner server-header ${SESSION_XML} ${GEN}/xx-session.h
  COMMAND wayland-scanner private-code ${SESSION_XML} ${GEN}/xx-session.c
  DEPENDS ${SESSION_XML})

add_library(hypr-supersize SHARED src/main.cpp src/SupersizeAlgorithm.cpp src/session.cpp ${GEN}/xx-session.c)
target_include_directories(hypr-supersize PRIVATE ${GEN})
set_target_properties(hypr-supersize PROPERTIES PREFIX "")
target_link_libraries(hypr-supersize PRIVATE PkgConfig::deps)
target_compile_options(hypr-supersize PRIVATE -Wall -Wextra -Wno-unused-parameter -fno-gnu-unique)
