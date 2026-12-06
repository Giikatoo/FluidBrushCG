cmake_minimum_required(VERSION 3.24)
project(FluidBrushCG LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Vulkan 1.3 REQUIRED)
find_program(GLSLC_EXECUTABLE glslc HINTS "$ENV{VULKAN_SDK}/Bin" REQUIRED)

# GLFW is fetched at configure time so the project has no machine-specific paths.
include(FetchContent)
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    glfw
    GIT_REPOSITORY https://github.com/glfw/glfw.git
    GIT_TAG 3.4
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(glfw)

FetchContent_Declare(
    stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG 6b5799bae8a1fe3792691ef4b72ae26434c3e799
)
FetchContent_MakeAvailable(stb)

add_executable(FluidBrushCG
    src/main.cpp
    src/app/Application.cpp
    src/app/Window.cpp
    src/brush/BrushRenderer.cpp
    src/vulkan/Swapchain.cpp
    src/vulkan/VulkanContext.cpp
)

set(SHADER_SOURCES
    shaders/marble.comp
    shaders/fullscreen.vert
    shaders/fullscreen.frag
)
set(SHADER_OUTPUTS)
foreach(SHADER_SOURCE IN LISTS SHADER_SOURCES)
    get_filename_component(SHADER_FILENAME "${SHADER_SOURCE}" NAME)
    set(SHADER_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/shaders/${SHADER_FILENAME}.spv")
    add_custom_command(
        OUTPUT "${SHADER_OUTPUT}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
        COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.3
                "${CMAKE_CURRENT_SOURCE_DIR}/${SHADER_SOURCE}" -o "${SHADER_OUTPUT}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${SHADER_SOURCE}"
        VERBATIM
    )
    list(APPEND SHADER_OUTPUTS "${SHADER_OUTPUT}")
endforeach()
add_custom_target(FluidBrushShaders DEPENDS ${SHADER_OUTPUTS})
add_dependencies(FluidBrushCG FluidBrushShaders)

target_include_directories(FluidBrushCG PRIVATE src)
target_include_directories(FluidBrushCG SYSTEM PRIVATE "${stb_SOURCE_DIR}")
target_link_libraries(FluidBrushCG PRIVATE Vulkan::Vulkan glfw)
target_compile_definitions(FluidBrushCG PRIVATE
    FLUIDBRUSH_SHADER_DIR="${CMAKE_CURRENT_BINARY_DIR}/shaders"
)

if(MSVC)
    target_compile_options(FluidBrushCG PRIVATE /W4 /permissive-)
else()
    target_compile_options(FluidBrushCG PRIVATE -Wall -Wextra -Wpedantic)
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(FluidBrushGpuTest
        tests/test_gpu_brush.cpp
        src/app/Window.cpp
        src/brush/BrushRenderer.cpp
        src/vulkan/Swapchain.cpp
        src/vulkan/VulkanContext.cpp
    )
    add_dependencies(FluidBrushGpuTest FluidBrushShaders)
    target_include_directories(FluidBrushGpuTest PRIVATE src)
    target_include_directories(FluidBrushGpuTest SYSTEM PRIVATE "${stb_SOURCE_DIR}")
    target_link_libraries(FluidBrushGpuTest PRIVATE Vulkan::Vulkan glfw)
    target_compile_definitions(FluidBrushGpuTest PRIVATE
        FLUIDBRUSH_SHADER_DIR="${CMAKE_CURRENT_BINARY_DIR}/shaders"
    )
    add_test(NAME gpu_brush_radius COMMAND FluidBrushGpuTest)
endif()
