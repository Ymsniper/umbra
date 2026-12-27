cmake_minimum_required(VERSION 3.16)
project(TheFinals CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ── Release build flags ────────────────────────────────────────────────────────
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
add_compile_options(-O2 -Wall -Wno-unused-variable)

# ── Sources ───────────────────────────────────────────────────────────────────
set(SOURCES
    src/main.cpp
    src/x11_overlay.cpp
    src/vmouse.cpp
    src/menu.cpp
    src/sonar.cpp)

add_executable(TheFinals ${SOURCES})
target_include_directories(TheFinals PRIVATE src)

# eframe owns the X11 window and OpenGL context. Keep Cargo output in the build tree.
find_program(CARGO_EXECUTABLE cargo)
if(NOT CARGO_EXECUTABLE)
    message(FATAL_ERROR "Install Rust and Cargo to build the egui overlay")
endif()
set(OVERLAY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/overlay")
set(OVERLAY_LIB "${CMAKE_CURRENT_BINARY_DIR}/cargo/release/libumbra_overlay.a")
file(GLOB_RECURSE OVERLAY_SOURCES CONFIGURE_DEPENDS "${OVERLAY_DIR}/src/*")
add_custom_command(OUTPUT "${OVERLAY_LIB}"
    COMMAND "${CARGO_EXECUTABLE}" build --release --locked
            --manifest-path "${OVERLAY_DIR}/Cargo.toml"
            --target-dir "${CMAKE_CURRENT_BINARY_DIR}/cargo"
    DEPENDS ${OVERLAY_SOURCES} "${OVERLAY_DIR}/Cargo.toml" "${OVERLAY_DIR}/Cargo.lock"
    VERBATIM)
add_custom_target(umbra_overlay DEPENDS "${OVERLAY_LIB}")
add_dependencies(TheFinals umbra_overlay)
target_link_libraries(TheFinals "${OVERLAY_LIB}")

# ── pthreads ──────────────────────────────────────────────────────────────────
find_package(Threads REQUIRED)
target_link_libraries(TheFinals Threads::Threads m dl)

# ── X11 ───────────────────────────────────────────────────────────────────────
find_package(X11 REQUIRED)
target_link_libraries(TheFinals X11::X11)

message(STATUS "Build type: ${CMAKE_BUILD_TYPE}")

include(CTest)
if(BUILD_TESTING)
    foreach(name hand squads settings ui_state)
        add_executable(${name}_test test/${name}_test.cpp)
        target_include_directories(${name}_test PRIVATE src)
        target_compile_options(${name}_test PRIVATE -UNDEBUG)
        add_test(NAME ${name} COMMAND ${name}_test)
    endforeach()
endif()
