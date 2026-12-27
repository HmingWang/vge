add_executable(vge_sandbox
    src/main.cpp
)

target_link_libraries(vge_sandbox PRIVATE vge)

set_target_properties(vge_sandbox PROPERTIES
    CXX_STANDARD 23
    CXX_MODULE_STD ON
)

target_compile_options(vge_sandbox PRIVATE
    -Wall
    -Wextra
    -Wno-unused-parameter
)

set(SANDBOX_SHADER_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders")
set(SANDBOX_ASSET_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/assets")

vge_add_shaders(vge_sandbox_shaders "${SANDBOX_SHADER_OUT_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/shadow.vert"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/pbr.vert"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/pbr.frag"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/water.vert"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/water.frag"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/sky.vert"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/sky.frag"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ssao.frag"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ssao_blur.frag"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ssgi.frag"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ssgi_blur.frag"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/bloom_downsample.frag"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/bloom_upsample.frag"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/tonemap.vert"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/tonemap.frag"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/fxaa.frag"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/vfx.vert"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/vfx.frag"
)

add_custom_target(vge_sandbox_assets ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/assets"
        "${SANDBOX_ASSET_OUT_DIR}"
    COMMENT "Copying sandbox assets"
)

add_dependencies(vge_sandbox vge_sandbox_shaders vge_sandbox_assets)

target_compile_definitions(vge_sandbox PRIVATE
    VGE_SHADER_DIR="${SANDBOX_SHADER_OUT_DIR}"
    VGE_ASSET_DIR="${SANDBOX_ASSET_OUT_DIR}"
)

add_executable(vge_wow_test
    src/wow_parser_test.cpp
)
target_link_libraries(vge_wow_test PRIVATE vge)
set_target_properties(vge_wow_test PROPERTIES
    CXX_STANDARD 23
    CXX_MODULE_STD ON
)
