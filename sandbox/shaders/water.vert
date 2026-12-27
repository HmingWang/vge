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

layout(push_constant) uniform WaterPush {
    mat4 model;
    vec4 playerWake; // xyz = player world pos, w = wake intensity [0..1]
} pc;

layout(location = 0) out vec3 outWorldPos;
layout(location = 1) out vec3 outNormal;
layout(location = 2) out vec2 outUV;
layout(location = 3) out float outWaveCrest;
layout(location = 4) out float outViewDepth;

void applyGerstnerWave(
    vec2 baseXZ, float t, vec2 dir, float wavelength, float amplitude, float steepness,
    inout vec3 disp, inout vec3 tangent, inout vec3 bitangent, inout float crestAccum
) {
    vec2 d = normalize(dir);
    float k = 6.2831853 / wavelength;
    float c = sqrt(9.81 / k);
    float f = k * (dot(d, baseXZ) - c * t);
    float sf = sin(f);
    float cf = cos(f);
    float q = steepness / max(k * amplitude, 1e-4);
    q = min(q, 1.0); // Guarantee no wave self-intersection loops

    disp.x += d.x * (q * amplitude * cf);
    disp.y += amplitude * sf;
    disp.z += d.y * (q * amplitude * cf);

    float wa = k * amplitude;
    tangent += vec3(
        -d.x * d.x * (q * wa * sf),
         d.x * (wa * cf),
        -d.x * d.y * (q * wa * sf)
    );
    bitangent += vec3(
        -d.x * d.y * (q * wa * sf),
         d.y * (wa * cf),
        -d.y * d.y * (q * wa * sf)
    );
    crestAccum += max(0.0, sf) * amplitude;
}

void main() {
    vec3 worldBase = (pc.model * vec4(inPosition, 1.0)).xyz;
    float t = scene.skyHorizonColor.w;

    vec3 disp = vec3(0.0);
    vec3 T = vec3(1.0, 0.0, 0.0);
    vec3 B = vec3(0.0, 0.0, 1.0);
    float crest = 0.0;

    // 4 non-orthogonal Gerstner waves for organic multi-directional lake swells
    applyGerstnerWave(worldBase.xz, t, vec2( 1.00,  0.35), 16.0, 0.095, 0.30, disp, T, B, crest);
    applyGerstnerWave(worldBase.xz, t, vec2(-0.62,  0.78),  9.5, 0.058, 0.32, disp, T, B, crest);
    applyGerstnerWave(worldBase.xz, t, vec2( 0.28, -0.96),  5.8, 0.032, 0.35, disp, T, B, crest);
    applyGerstnerWave(worldBase.xz, t, vec2(-0.88, -0.46),  3.4, 0.018, 0.36, disp, T, B, crest);

    vec3 worldPos = worldBase + disp;
    vec3 N = normalize(cross(B, T));
    if (N.y < 0.0) N = -N;

    vec4 viewPos = scene.view * vec4(worldPos, 1.0);
    outWorldPos = worldPos;
    outNormal = N;
    outUV = inUV;
    outWaveCrest = clamp(crest / 0.16, 0.0, 1.0);
    outViewDepth = -viewPos.z;
    gl_Position = scene.proj * viewPos;
}
