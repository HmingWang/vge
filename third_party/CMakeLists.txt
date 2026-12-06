add_library(vge_third_party STATIC
    src/vma_impl.cpp
    src/stb_image_impl.cpp
    src/cgltf_impl.cpp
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
    "${CMAKE_CURRENT_SOURCE_DIR}/imgui"
    "${CMAKE_CURRENT_SOURCE_DIR}/imgui/backends"
)

target_link_libraries(vge_third_party PUBLIC
    Vulkan::Vulkan
    glfw
)

set_target_properties(vge_third_party PROPERTIES
    CXX_STANDARD 23
    CXX_MODULE_STD OFF
)

# Silence warnings from vendored third-party code
target_compile_options(vge_third_party PRIVATE -w)
