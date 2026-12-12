cmake_minimum_required(VERSION 3.16)
project(qefir)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Debug flags
set(CMAKE_CXX_FLAGS_DEBUG "-O0 -g")

# Find ALSA
find_package(ALSA REQUIRED)
find_package(OpenGL REQUIRED)

# GLFW options
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_WAYLAND OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_X11 ON CACHE BOOL "" FORCE)

# Include directories
include_directories(
    .
    include
    include/nodes
    include/filters
    include/gui
)

add_subdirectory(externals/glfw)

add_library(imgui
    externals/imgui/imgui.cpp
    externals/imgui/imgui_draw.cpp
    externals/imgui/imgui_widgets.cpp
    externals/imgui/imgui_tables.cpp
    externals/imgui/backends/imgui_impl_glfw.cpp
    externals/imgui/backends/imgui_impl_opengl3.cpp
)

target_include_directories(imgui PUBLIC
    externals/imgui
    externals/imgui/backends
)

set(PFFFT_USE_TYPE_FLOAT ON)
set(PFFFT_USE_SIMD ON)
set(PFFFT_USE_SIMD_NEON ON)
set(PFFFT_USE_TYPE_DOUBLE OFF)

add_subdirectory(externals/pffft)

target_compile_definitions(PFFFT PRIVATE
    PFFFT_ENABLE_NEON=1
)

# Automatically collect all source files
file(GLOB SRC_FILES
    qefir.cpp
    src/*.cpp
    src/nodes/*.cpp
    src/filters/*.cpp
    src/gui/*.cpp
)

# Executable
add_executable(qefir ${SRC_FILES})

target_compile_options(qefir PRIVATE
    -O3
    -ffast-math
    -march=armv8-a+simd
)

target_link_libraries(qefir
    ALSA::ALSA
    imgui
    glfw
    OpenGL::GL
    PFFFT
)

#debug
add_executable(fft_test tests/fft_test.cpp)

target_link_libraries(fft_test PRIVATE
    PFFFT
)
#debug

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)