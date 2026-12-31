cmake_minimum_required(VERSION 3.20)
project(Delight LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(EMBEDDED_SHADER_HEADER "${CMAKE_BINARY_DIR}/generated/embedded_shader.h")
add_custom_command(
    OUTPUT "${EMBEDDED_SHADER_HEADER}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/generated"
    COMMAND ${CMAKE_COMMAND}
        "-DINPUT_FILE=${CMAKE_SOURCE_DIR}/shaders/delight.hlsl"
        "-DOUTPUT_FILE=${EMBEDDED_SHADER_HEADER}"
        -P "${CMAKE_SOURCE_DIR}/cmake/embed_shader.cmake"
    DEPENDS "${CMAKE_SOURCE_DIR}/shaders/delight.hlsl" "${CMAKE_SOURCE_DIR}/cmake/embed_shader.cmake"
    COMMENT "Embedding shaders/delight.hlsl into embedded_shader.h"
)

add_executable(Delight WIN32
    src/main.cpp
    src/settings.cpp
    src/overlay_window.cpp
    src/desktop_capture.cpp
    src/renderer.cpp
    src/delight.rc
    "${EMBEDDED_SHADER_HEADER}"
)

if (MSVC)
    target_compile_options(Delight PRIVATE /utf-8)
endif()

target_include_directories(Delight PRIVATE
    "${CMAKE_BINARY_DIR}/generated"
)

target_compile_definitions(Delight PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

target_link_libraries(Delight PRIVATE
    d3d11
    dxgi
    dcomp
    d3dcompiler
    user32
    gdi32
    advapi32
    ole32
    shell32
)

add_custom_command(TARGET Delight POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:Delight>/shaders"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/shaders/delight.hlsl"
        "$<TARGET_FILE_DIR:Delight>/shaders/delight.hlsl"
    COMMENT "Copying shaders/delight.hlsl to output directory"
)
