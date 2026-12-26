#version 450

layout(location = 0) out vec2 outUV;

void main() {
    vec2 positions[3] = vec2[3](
        vec2(-1.0, -1.0),
        vec2( 3.0, -1.0),
        vec2(-1.0,  3.0)
    );
    vec2 p = positions[gl_VertexIndex];
    outUV = p * 0.5 + 0.5;
    // Place sky dome at far plane z = 1.0 (Vulkan depth [0, 1]) so it only fills background pixels
    gl_Position = vec4(p, 1.0, 1.0);
}
