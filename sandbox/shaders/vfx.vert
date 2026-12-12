#version 450

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec4 inColor;
layout(location = 2) in vec2 inUv;

layout(set = 0, binding = 0) uniform SceneUBO {
    mat4 view;
    mat4 proj;
    mat4 viewProj;
    mat4 lightSpace;
    vec4 cameraPos;
    vec4 sunDirIntensity;
    vec4 sunColorAmbient;
    vec4 fogColorDensity;
    uvec4 lightCountFlags;
} scene;

layout(location = 0) out vec4 fragColor;
layout(location = 1) out vec2 fragUv;

void main() {
    fragColor = inColor;
    fragUv = inUv;
    gl_Position = scene.viewProj * vec4(inPosition, 1.0);
}
