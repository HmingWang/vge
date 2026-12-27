#version 450

layout(location = 0) in vec2 inUV;
// RGB = dynamic bounced indirect radiance, A = hit confidence
layout(location = 0) out vec4 outSsgi;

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

layout(set = 1, binding = 0) uniform sampler2D hdrColorTex;
layout(set = 1, binding = 1) uniform sampler2D depthTex;

layout(push_constant) uniform SsgiPush {
    float radius;
    float intensity;
    float thickness;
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

// 8 cosine-weighted Fibonacci hemisphere ray directions in tangent space
const vec3 HEMI_DIRS[8] = vec3[8](
    vec3( 0.278,  0.000,  0.961),
    vec3(-0.340,  0.321,  0.884),
    vec3( 0.044, -0.587,  0.808),
    vec3( 0.486,  0.486,  0.728),
    vec3(-0.735, -0.140,  0.663),
    vec3( 0.478, -0.680,  0.555),
    vec3(-0.072,  0.882,  0.466),
    vec3(-0.625,  0.642,  0.444)
);

void main() {
    if (pc.enabled < 0.5 || pc.intensity <= 0.001) {
        outSsgi = vec4(0.0);
        return;
    }

    float centerDepth = texture(depthTex, inUV).r;
    if (centerDepth >= 0.99998) {
        outSsgi = vec4(0.0);
        return;
    }

    vec3 P = reconstructViewPos(inUV, centerDepth);
    float viewDist = max(0.1, -P.z);
    if (viewDist > 95.0) {
        outSsgi = vec4(0.0);
        return;
    }
    vec2 texel = 1.0 / vec2(textureSize(depthTex, 0));

    vec3 Pdx = reconstructViewPos(inUV + vec2(texel.x, 0.0), texture(depthTex, inUV + vec2(texel.x, 0.0)).r) - P;
    vec3 Pdx2 = P - reconstructViewPos(inUV - vec2(texel.x, 0.0), texture(depthTex, inUV - vec2(texel.x, 0.0)).r);
    if (abs(Pdx2.z) < abs(Pdx.z)) Pdx = Pdx2;

    vec3 Pdy = reconstructViewPos(inUV + vec2(0.0, texel.y), texture(depthTex, inUV + vec2(0.0, texel.y)).r) - P;
    vec3 Pdy2 = P - reconstructViewPos(inUV - vec2(0.0, texel.y), texture(depthTex, inUV - vec2(0.0, texel.y)).r);
    if (abs(Pdy2.z) < abs(Pdy.z)) Pdy = Pdy2;

    vec3 N = cross(Pdx, Pdy);
    float nLen2 = dot(N, N);
    if (nLen2 < 1e-8) {
        outSsgi = vec4(0.0);
        return;
    }
    N *= inversesqrt(nLen2);
    if (dot(N, -P) < 0.0) N = -N;

    float ang = interleavedGradientNoise(gl_FragCoord.xy) * 6.2831853;
    vec3 randVec = vec3(cos(ang), sin(ang), 0.0);
    vec3 T = normalize(randVec - N * dot(randVec, N));
    vec3 B = cross(N, T);
    mat3 TBN = mat3(T, B, N);

    float maxRadius = clamp(pc.radius, 0.6, 10.0);
    float jitter = interleavedGradientNoise(gl_FragCoord.xy + vec2(13.7, 29.1));

    vec3 bounceSum = vec3(0.0);
    float hitCount = 0.0;

    float minDz = 0.05 + viewDist * 0.009;
    float maxDz = pc.thickness + viewDist * 0.04;
    for (int r = 0; r < 8; ++r) {
        vec3 rayDir = normalize(TBN * HEMI_DIRS[r]);
        float ndl = max(dot(N, rayDir), 0.0);
        if (ndl <= 0.02) continue;

        for (int s = 1; s <= 6; ++s) {
            float tNorm = (float(s) - 0.35 + jitter * 0.45) / 6.0;
            float dist = maxRadius * (tNorm * tNorm * 0.85 + tNorm * 0.15);
            vec3 marchPos = P + rayDir * dist;

            vec4 clip = scene.proj * vec4(marchPos, 1.0);
            if (clip.w <= 1e-5) break;
            vec2 suv = (clip.xy / clip.w) * 0.5 + 0.5;
            if (suv.x < 0.01 || suv.x > 0.99 || suv.y < 0.01 || suv.y > 0.99) break;

            float sd = texture(depthTex, suv).r;
            if (sd >= 0.99998) continue;

            vec3 geomPos = reconstructViewPos(suv, sd);
            float dz = geomPos.z - marchPos.z;
            if (dz > minDz && dz < maxDz) {
                vec3 hitCol = min(texture(hdrColorTex, suv).rgb, vec3(5.5));
                float distFade = 1.0 - smoothstep(0.15, 1.0, tNorm);
                float edgeFade = smoothstep(0.0, 0.08, suv.x) * smoothstep(1.0, 0.92, suv.x)
                               * smoothstep(0.0, 0.08, suv.y) * smoothstep(1.0, 0.92, suv.y);
                bounceSum += hitCol * (ndl * distFade * edgeFade);
                hitCount += 1.0;
                break;
            }
        }
    }

    float distFadeAll = 1.0 - smoothstep(52.0, 90.0, viewDist);
    outSsgi = vec4(bounceSum * (1.0 / 8.0) * distFadeAll, hitCount * (1.0 / 8.0) * distFadeAll);
}
