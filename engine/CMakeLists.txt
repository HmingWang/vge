add_library(vge STATIC
    src/ecs_impl.cpp
    src/audio_impl.cpp
    src/jolt_physics_impl.cpp
    src/scene_io_impl.cpp
    src/gizmo_impl.cpp
    src/environment_impl.cpp
)

target_sources(vge
    PUBLIC
        FILE_SET CXX_MODULES
        BASE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/src"
        FILES
            src/vge.cppm
            src/math.cppm
            src/window.cppm
            src/context.cppm
            src/allocator.cppm
            src/buffer.cppm
            src/image.cppm
            src/environment.cppm
            src/swapchain.cppm
            src/descriptor.cppm
            src/pipeline.cppm
            src/renderer.cppm
            src/render_graph.cppm
            src/skeleton.cppm
            src/physics.cppm
            src/jolt_physics.cppm
            src/traversal.cppm
            src/combat.cppm
            src/vfx.cppm
            src/audio.cppm
            src/job_system.cppm
            src/wow_blp.cppm
            src/asset.cppm
            src/resource_manager.cppm
            src/wow_m2.cppm
            src/wow_world.cppm
            src/wuxia_world.cppm
            src/wuxia_character.cppm
            src/open_world.cppm
            src/ecs.cppm
            src/imgui_layer.cppm
            src/pbr_renderer.cppm
            src/scene_io.cppm
            src/gizmo.cppm
            src/app.cppm
)

target_link_libraries(vge
    PUBLIC
        VulkanHppModule
        vge_third_party
        glfw
)

set_target_properties(vge PROPERTIES
    CXX_STANDARD 23
    CXX_MODULE_STD ON
)

target_compile_options(vge PRIVATE
    -Wall
    -Wextra
    -Wno-unused-parameter
)
