cmake_minimum_required(VERSION 3.30)

# Enable experimental C++23 `import std;` support in CMake (required by vulkan.cppm)
if(CMAKE_VERSION VERSION_GREATER_EQUAL "4.0.0")
    set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD "d0edc3af-4c50-42ea-a356-e2862fe7a444")
elseif(CMAKE_VERSION VERSION_GREATER_EQUAL "3.30.0")
    set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD "0e5b6991-d74f-4b3d-a41c-cf096e0b2508")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)
set(CMAKE_CXX_MODULE_STD 1)

# Auto-locate Homebrew LLVM libc++.modules.json on macOS before project() runs compiler inspection
if(APPLE AND NOT DEFINED CMAKE_CXX_STDLIB_MODULES_JSON AND DEFINED CMAKE_CXX_COMPILER)
    get_filename_component(_LLVM_BIN_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
    get_filename_component(_LLVM_ROOT "${_LLVM_BIN_DIR}" DIRECTORY)
    if(EXISTS "${_LLVM_ROOT}/lib/c++/libc++.modules.json")
        set(CMAKE_CXX_STDLIB_MODULES_JSON "${_LLVM_ROOT}/lib/c++/libc++.modules.json")
    endif()
endif()

project(vge LANGUAGES CXX)

# Ensure Homebrew LLVM libc++ runtime is found on macOS
if(APPLE AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    get_filename_component(_LLVM_BIN_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
    get_filename_component(_LLVM_ROOT "${_LLVM_BIN_DIR}" DIRECTORY)
    if(EXISTS "${_LLVM_ROOT}/lib/c++")
        add_link_options("-L${_LLVM_ROOT}/lib/c++" "-Wl,-rpath,${_LLVM_ROOT}/lib/c++")
    endif()
endif()

# Dependencies
find_package(Vulkan REQUIRED)
find_package(glfw3 REQUIRED)

find_program(GLSLC_EXECUTABLE NAMES glslc HINTS "$ENV{VULKAN_SDK}/bin" /usr/local/bin /opt/homebrew/bin REQUIRED)

# -----------------------------------------------------------------------------
# Vulkan-Hpp C++20 Named Module (`import vulkan;`)
# -----------------------------------------------------------------------------
set(VULKAN_CPPM_PATH "${Vulkan_INCLUDE_DIR}/vulkan/vulkan.cppm")
set(VULKAN_VIDEO_CPPM_PATH "${Vulkan_INCLUDE_DIR}/vulkan/vulkan_video.cppm")

if(NOT EXISTS "${VULKAN_CPPM_PATH}")
    message(FATAL_ERROR "vulkan.cppm not found at ${VULKAN_CPPM_PATH}. Please install a recent Vulkan SDK.")
endif()

# Workaround for Vulkan SDK 1.4.335 bugs on macOS with C++23 modules:
# 1. vulkan_video.cppm declares `export module vulkan_hpp:video;` instead of `export module vulkan:video;`.
# 2. vulkan.hpp calls unqualified `getenv()` on macOS without `#include <stdlib.h>` under `VULKAN_HPP_CXX_MODULE`.
file(READ "${VULKAN_CPPM_PATH}" _VULKAN_CPPM_CONTENT)
string(REPLACE "module;\n" "module;\n#include <stdlib.h>\n" _VULKAN_CPPM_PATCHED "${_VULKAN_CPPM_CONTENT}")
set(VULKAN_CPPM_GENERATED "${CMAKE_BINARY_DIR}/generated/vulkan.cppm")
file(WRITE "${VULKAN_CPPM_GENERATED}" "${_VULKAN_CPPM_PATCHED}")

file(READ "${VULKAN_VIDEO_CPPM_PATH}" _VULKAN_VIDEO_CONTENT)
string(REPLACE "module;\n" "module;\n#include <stdlib.h>\n" _VULKAN_VIDEO_PATCHED "${_VULKAN_VIDEO_CONTENT}")
string(REPLACE "export module vulkan_hpp:video;" "export module vulkan:video;" _VULKAN_VIDEO_PATCHED "${_VULKAN_VIDEO_PATCHED}")
set(VULKAN_VIDEO_CPPM_GENERATED "${CMAKE_BINARY_DIR}/generated/vulkan_video.cppm")
file(WRITE "${VULKAN_VIDEO_CPPM_GENERATED}" "${_VULKAN_VIDEO_PATCHED}")

add_library(VulkanHppModule STATIC)
target_sources(VulkanHppModule
    PUBLIC
        FILE_SET CXX_MODULES
        BASE_DIRS "${CMAKE_BINARY_DIR}/generated"
        FILES
            "${VULKAN_CPPM_GENERATED}"
            "${VULKAN_VIDEO_CPPM_GENERATED}"
)
target_link_libraries(VulkanHppModule PUBLIC Vulkan::Vulkan)
target_compile_definitions(VulkanHppModule PUBLIC
    VULKAN_HPP_CXX_MODULE_EXPERIMENTAL_WARNING
    VULKAN_HPP_NO_STRUCT_CONSTRUCTORS=1
)
set_target_properties(VulkanHppModule PROPERTIES
    CXX_STANDARD 23
    CXX_MODULE_STD ON
)

# -----------------------------------------------------------------------------
# Shader compilation helper (GLSL -> SPIR-V via glslc)
# -----------------------------------------------------------------------------
function(vge_add_shaders TARGET_NAME OUTPUT_DIR)
    set(_SPV_OUTPUTS "")
    foreach(_SHADER_SRC ${ARGN})
        get_filename_component(_SHADER_ABS "${_SHADER_SRC}" ABSOLUTE)
        get_filename_component(_SHADER_NAME "${_SHADER_SRC}" NAME)
        set(_SPV_FILE "${OUTPUT_DIR}/${_SHADER_NAME}.spv")
        add_custom_command(
            OUTPUT "${_SPV_FILE}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${OUTPUT_DIR}"
            COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.3 "${_SHADER_ABS}" -o "${_SPV_FILE}"
            DEPENDS "${_SHADER_ABS}"
            COMMENT "Compiling GLSL shader ${_SHADER_NAME} -> ${_SHADER_NAME}.spv"
            VERBATIM
        )
        list(APPEND _SPV_OUTPUTS "${_SPV_FILE}")
    endforeach()
    add_custom_target(${TARGET_NAME} DEPENDS ${_SPV_OUTPUTS})
endfunction()

# -----------------------------------------------------------------------------
# Third-party libraries, Engine & Sandbox targets
# -----------------------------------------------------------------------------
add_subdirectory(third_party)
add_subdirectory(engine)
add_subdirectory(sandbox)
