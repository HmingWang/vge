#version 450

layout(location = 0) in vec2 inUV;
// R = Horizon GTAO ambient occlusion, G = 8-step Screen-Space Sun Contact Shadow
layout(location = 0) out vec2 outAoContact;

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

layout(set = 1, binding = 0) uniform sampler2D depthTex;

layout(push_constant) uniform SsaoPush {
    float radius;
    float bias;
    float intensity;
    float enabled;
} pc;

float interleavedGradientNoise(vec2 px) {
    return fract(52.9829189 * fract(dot(px, vec2(0.06711056, 0.00583715))));
}

vec3 reconstructViewPos(vec2 uv, float depth) {
    vec2 ndc = uv * 2.0 - 1.0;
    vec4 vp = scene.invProj * vec4(ndc, depth, 1.0);
    return vp.xyz / max(vp.w, 1e-6);
}

const vec3 KERNEL[16] = vec3[16](
    vec3( 0.5381,  0.1856,  0.4319), vec3( 0.1379,  0.2486,  0.4430),
    vec3( 0.3371,  0.5679,  0.0857), vec3(-0.6999, -0.0451,  0.1292),
    vec3( 0.0689, -0.1598,  0.8547), vec3( 0.0560,  0.0069,  0.1843),
    vec3(-0.0146,  0.1402,  0.0762), vec3( 0.0100, -0.1924,  0.3444),
    vec3(-0.3577, -0.5301,  0.4358), vec3(-0.3169,  0.1063,  0.3158),
    vec3( 0.0103, -0.5869,  0.1464), vec3(-0.0897, -0.4940,  0.3287),
    vec3( 0.7119, -0.0154,  0.0918), vec3(-0.0533,  0.0596,  0.5411),
    vec3( 0.0352, -0.0631,  0.5460), vec3(-0.4776,  0.2847,  0.0271)
);

void main() {
    if (pc.enabled < 0.5) {
        outAoContact = vec2(1.0, 1.0);
        return;
    }

    float centerDepth = texture(depthTex, inUV).r;
    if (centerDepth >= 0.99998) {
        outAoContact = vec2(1.0, 1.0);
        return;
    }

    vec3 P = reconstructViewPos(inUV, centerDepth);
    float viewDist = max(0.1, -P.z);
    if (viewDist > 82.0) {
        outAoContact = vec2(1.0, 1.0);
        return;
    }
    vec2 texel = 1.0 / vec2(textureSize(depthTex, 0));

    // Reconstruct crisp view-space normal from nearest depth neighbor differences
    vec3 Pdx = reconstructViewPos(inUV + vec2(texel.x, 0.0), texture(depthTex, inUV + vec2(texel.x, 0.0)).r) - P;
    vec3 Pdx2 = P - reconstructViewPos(inUV - vec2(texel.x, 0.0), texture(depthTex, inUV - vec2(texel.x, 0.0)).r);
    if (abs(Pdx2.z) < abs(Pdx.z)) Pdx = Pdx2;

    vec3 Pdy = reconstructViewPos(inUV + vec2(0.0, texel.y), texture(depthTex, inUV + vec2(0.0, texel.y)).r) - P;
    vec3 Pdy2 = P - reconstructViewPos(inUV - vec2(0.0, texel.y), texture(depthTex, inUV - vec2(0.0, texel.y)).r);
    if (abs(Pdy2.z) < abs(Pdy.z)) Pdy = Pdy2;

    vec3 N = cross(Pdx, Pdy);
    float nLen2 = dot(N, N);
    if (nLen2 < 1e-8) {
        outAoContact = vec2(1.0, 1.0);
        return;
    }
    N *= inversesqrt(nLen2);
    if (dot(N, -P) < 0.0) N = -N;

    float ang = interleavedGradientNoise(gl_FragCoord.xy) * 6.2831853;
    vec3 randVec = vec3(cos(ang), sin(ang), 0.0);
    vec3 T = normalize(randVec - N * dot(randVec, N));
    vec3 B = cross(N, T);
    mat3 TBN = mat3(T, B, N);

    // 1. 16-tap Rotated Hemisphere GTAO with distance-scaled bias & smooth far fade
    float rad = max(0.08, pc.radius);
    float dynBias = pc.bias + viewDist * 0.0065;
    float occlusion = 0.0;
    for (int i = 0; i < 16; ++i) {
        vec3 sampleDir = TBN * KERNEL[i];
        vec3 samplePos = P + sampleDir * rad;
        vec4 offset = scene.proj * vec4(samplePos, 1.0);
        if (offset.w <= 1e-5) continue;
        vec2 suv = (offset.xy / offset.w) * 0.5 + 0.5;
        if (suv.x < 0.0 || suv.x > 1.0 || suv.y < 0.0 || suv.y > 1.0) continue;

        float sampleDepth = texture(depthTex, suv).r;
        vec3 geomPos = reconstructViewPos(suv, sampleDepth);
        float rangeCheck = smoothstep(0.0, 1.0, rad / max(abs(P.z - geomPos.z), 0.001));
        occlusion += (geomPos.z >= samplePos.z + dynBias ? 1.0 : 0.0) * rangeCheck;
    }
    float ao = clamp(1.0 - (occlusion / 16.0) * pc.intensity * 0.92, 0.18, 1.0);
    ao = mix(ao, 1.0, smoothstep(42.0, 78.0, viewDist));

    // 2. 8-step Screen-Space Sun Contact Shadow (guarded to near/mid field to avoid depth-quantization stripes!)
    float contact = 1.0;
    vec3 viewSunDir = normalize(mat3(scene.view) * normalize(scene.sunDirection.xyz));
    if (viewDist < 38.0 && dot(N, viewSunDir) > 0.05) {
        float marchLen = 0.65;
        float minDz = 0.035 + viewDist * 0.0045;
        float maxDz = 0.28 + viewDist * 0.015;
        float jitter = interleavedGradientNoise(gl_FragCoord.xy + vec2(17.3, 9.1));
        for (int s = 1; s <= 8; ++s) {
            float t = (float(s) - 0.35 + jitter * 0.35) / 8.0;
            vec3 rayPos = P + viewSunDir * (marchLen * t);
            vec4 clip = scene.proj * vec4(rayPos, 1.0);
            if (clip.w <= 1e-5) continue;
            vec2 suv = (clip.xy / clip.w) * 0.5 + 0.5;
            if (suv.x < 0.002 || suv.x > 0.998 || suv.y < 0.002 || suv.y > 0.998) break;

            float sd = texture(depthTex, suv).r;
            vec3 gPos = reconstructViewPos(suv, sd);
            float dz = gPos.z - rayPos.z;
            if (dz > minDz && dz < maxDz) {
                contact = mix(0.35, 1.0, t * 0.65);
                break;
            }
        }
        contact = mix(contact, 1.0, smoothstep(20.0, 36.0, viewDist));
    }

    outAoContact = vec2(ao, contact);
}
