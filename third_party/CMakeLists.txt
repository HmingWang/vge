# -----------------------------------------------------------------------------
# Jolt Physics v5.3.0 (static library, no C++ module scanning)
# -----------------------------------------------------------------------------
set(OVERRIDE_CXX_FLAGS OFF CACHE BOOL "" FORCE)
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(CPP_EXCEPTIONS_ENABLED ON CACHE BOOL "" FORCE)
set(CPP_RTTI_ENABLED ON CACHE BOOL "" FORCE)
set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(PROFILER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(ENABLE_OBJECT_STREAM OFF CACHE BOOL "" FORCE)
set(ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(TARGET_UNIT_TESTS OFF CACHE BOOL "" FORCE)
set(TARGET_HELLO_WORLD OFF CACHE BOOL "" FORCE)
set(TARGET_PERFORMANCE_TEST OFF CACHE BOOL "" FORCE)
set(TARGET_SAMPLES OFF CACHE BOOL "" FORCE)
set(TARGET_VIEWER OFF CACHE BOOL "" FORCE)

set(_VGE_SAVED_MODULE_STD "${CMAKE_CXX_MODULE_STD}")
set(CMAKE_CXX_MODULE_STD 0)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
add_subdirectory(JoltPhysics/Build)
set_target_properties(Jolt PROPERTIES
    CXX_STANDARD 23
    CXX_EXTENSIONS ON
    CXX_MODULE_STD OFF
    CXX_SCAN_FOR_MODULES OFF
)
# Keep -pthread private to Jolt so it does not trigger a Clang C++23 std.pcm config mismatch
get_target_property(_JOLT_IFACE_OPTS Jolt INTERFACE_COMPILE_OPTIONS)
if(_JOLT_IFACE_OPTS)
    list(REMOVE_ITEM _JOLT_IFACE_OPTS "-pthread")
    set_target_properties(Jolt PROPERTIES INTERFACE_COMPILE_OPTIONS "${_JOLT_IFACE_OPTS}")
endif()
target_compile_options(Jolt PRIVATE -w)
set(CMAKE_CXX_MODULE_STD "${_VGE_SAVED_MODULE_STD}")
set(CMAKE_CXX_SCAN_FOR_MODULES ON)

# -----------------------------------------------------------------------------
# VMA, stb_image, cgltf, miniaudio, Dear ImGui
# -----------------------------------------------------------------------------
add_library(vge_third_party STATIC
    src/vma_impl.cpp
    src/stb_image_impl.cpp
    src/cgltf_impl.cpp
    src/miniaudio_impl.cpp
    imgui/imgui.cpp
    imgui/imgui_draw.cpp
    imgui/imgui_tables.cpp
    imgui/imgui_widgets.cpp
    imgui/backends/imgui_impl_glfw.cpp
    imgui/backends/imgui_impl_vulkan.cpp
)

target_include_directories(vge_third_party SYSTEM PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/vma"
    "${CMAKE_CURRENT_SOURCE_DIR}/stb"
    "${CMAKE_CURRENT_SOURCE_DIR}/cgltf"
    "${CMAKE_CURRENT_SOURCE_DIR}/entt"
    "${CMAKE_CURRENT_SOURCE_DIR}/miniaudio"
    "${CMAKE_CURRENT_SOURCE_DIR}/imgui"
    "${CMAKE_CURRENT_SOURCE_DIR}/imgui/backends"
    "${CMAKE_CURRENT_SOURCE_DIR}/JoltPhysics"
)

if(APPLE AND EXISTS "/opt/homebrew/include")
    target_include_directories(vge_third_party SYSTEM PUBLIC "/opt/homebrew/include")
endif()

target_link_libraries(vge_third_party PUBLIC
    Vulkan::Vulkan
    glfw
    Jolt
)

if(APPLE)
    target_link_libraries(vge_third_party PUBLIC
        "-framework CoreFoundation"
        "-framework CoreAudio"
        "-framework AudioToolbox"
    )
endif()

set_target_properties(vge_third_party PROPERTIES
    CXX_STANDARD 23
    CXX_MODULE_STD OFF
    CXX_SCAN_FOR_MODULES OFF
)

# Silence warnings from vendored third-party code
target_compile_options(vge_third_party PRIVATE -w)
