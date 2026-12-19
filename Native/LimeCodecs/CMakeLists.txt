cmake_minimum_required(VERSION 3.20)
cmake_policy(SET CMP0091 NEW)

project(LimeCodecs LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Force static CRT (/MT in Release, /MTd in Debug) so both DLLs are completely
# self-contained with zero dependency on vcruntime140.dll / msvcp140.dll.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

find_package(OpenEXR CONFIG REQUIRED)
find_package(directxtex CONFIG REQUIRED)

set(LIME_OUT_DIR "${CMAKE_BINARY_DIR}/out")

# Shared static codec library linked into both LimeNativeCodecs.dll and LimeThumbnails.dll
add_library(lime_codecs_core STATIC
    codec_common.h
    codec_common.cpp
    exr_decoder.cpp
    dds_decoder.cpp
)

target_compile_definitions(lime_codecs_core PUBLIC
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

if (MSVC)
    target_compile_options(lime_codecs_core PRIVATE /W4 /EHsc /utf-8)
endif()

target_link_libraries(lime_codecs_core PUBLIC
    OpenEXR::OpenEXRCore
    Microsoft::DirectXTex
    ole32
)

# 1) LimeNativeCodecs.dll — P/Invoke native EXR/DDS decoder for LimeView.exe
add_library(LimeNativeCodecs SHARED
    lime_native_codecs.cpp
    LimeNativeCodecs.def
)

if (MSVC)
    target_compile_options(LimeNativeCodecs PRIVATE /W4 /EHsc /utf-8)
endif()

target_link_libraries(LimeNativeCodecs PRIVATE
    lime_codecs_core
)

set_target_properties(LimeNativeCodecs PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${LIME_OUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${LIME_OUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${LIME_OUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${LIME_OUT_DIR}"
)

# 2) LimeThumbnails.dll — Standalone Windows Explorer IThumbnailProvider COM server
add_library(LimeThumbnails SHARED
    lime_thumbnails.cpp
    LimeThumbnails.def
)

if (MSVC)
    target_compile_options(LimeThumbnails PRIVATE /W4 /EHsc /utf-8)
endif()

target_link_libraries(LimeThumbnails PRIVATE
    lime_codecs_core
    gdi32
    ole32
)

set_target_properties(LimeThumbnails PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${LIME_OUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${LIME_OUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${LIME_OUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${LIME_OUT_DIR}"
)
