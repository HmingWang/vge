#version 450

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inTangent;
layout(location = 4) in uvec4 inBoneIndices;
layout(location = 5) in vec4 inBoneWeights;

struct PointLight {
    vec4 positionRange;
    vec4 colorIntensity;
};

layout(set = 0, binding = 0) uniform SceneUBO {
    mat4 view;
    mat4 proj;
    mat4 viewProj;
    mat4 invViewProj;
    mat4 invProj;
    mat4 lightSpaceMatrices[3];
    vec4 cascadeSplits;
    vec4 cameraPos;
    vec4 sunDirection;
    vec4 sunColorIntensity;
    vec4 skyZenithColor;
    vec4 skyHorizonColor;
    vec4 fogColorDensity;
    vec4 fogHeightParams;
    vec4 params;
    PointLight pointLights[16];
    vec4 skyboxParams;
    vec4 giParams;
    vec4 shCoeffs[9];
    vec4 envStateParams;
} scene;

layout(std430, set = 0, binding = 2) readonly buffer BonePalette {
    mat4 matrices[];
} bones;

layout(push_constant) uniform MeshPush {
    mat4 model;
    uint boneOffset;
    uint boneCount;
    uint pad0;
    uint pad1;
} pc;

layout(location = 0) out vec3 outWorldPos;
layout(location = 1) out vec3 outNormal;
layout(location = 2) out vec2 outUV;
layout(location = 3) out vec4 outTangent;
layout(location = 4) out float outViewDepth;

mat4 computeSkinMatrix() {
    if (pc.boneCount == 0u) return mat4(1.0);
    float wSum = inBoneWeights.x + inBoneWeights.y + inBoneWeights.z + inBoneWeights.w;
    if (wSum <= 0.0001) return mat4(1.0);

    mat4 skin = mat4(0.0);
    if (inBoneWeights.x > 0.0 && inBoneIndices.x < pc.boneCount)
        skin += inBoneWeights.x * bones.matrices[pc.boneOffset + inBoneIndices.x];
    if (inBoneWeights.y > 0.0 && inBoneIndices.y < pc.boneCount)
        skin += inBoneWeights.y * bones.matrices[pc.boneOffset + inBoneIndices.y];
    if (inBoneWeights.z > 0.0 && inBoneIndices.z < pc.boneCount)
        skin += inBoneWeights.z * bones.matrices[pc.boneOffset + inBoneIndices.z];
    if (inBoneWeights.w > 0.0 && inBoneIndices.w < pc.boneCount)
        skin += inBoneWeights.w * bones.matrices[pc.boneOffset + inBoneIndices.w];
    return skin;
}

vec3 safeNormalize(vec3 v, vec3 fallback) {
    float l2 = dot(v, v);
    return (l2 > 1e-10) ? (v * inversesqrt(l2)) : fallback;
}

void main() {
    mat4 skinMat = computeSkinMatrix();
    mat4 modelSkin = pc.model * skinMat;

    vec4 worldPos = modelSkin * vec4(inPosition, 1.0);
    vec4 viewPos = scene.view * worldPos;

    mat3 m3 = mat3(modelSkin);
    mat3 normalMat = (abs(determinant(m3)) > 1e-7) ? transpose(inverse(m3)) : m3;

    outWorldPos = worldPos.xyz;
    outNormal = safeNormalize(normalMat * inNormal, vec3(0.0, 1.0, 0.0));
    outUV = inUV;
    outTangent = vec4(safeNormalize(normalMat * inTangent.xyz, vec3(1.0, 0.0, 0.0)), inTangent.w);
    outViewDepth = -viewPos.z;

    gl_Position = scene.proj * viewPos;
}
