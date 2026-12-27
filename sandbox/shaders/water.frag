#version 450

const float PI = 3.14159265359;

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in float inWaveCrest;
layout(location = 4) in float inViewDepth;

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

layout(set = 0, binding = 1) uniform sampler2D shadowAtlas;
layout(set = 0, binding = 3) uniform samplerCube skyboxCube;
layout(set = 0, binding = 4) uniform samplerCube prefilterCube;

layout(set = 1, binding = 0) uniform MaterialUBO {
    vec4 baseColorFactor;
    vec4 emissiveFactor;
    float metallicFactor;
    float roughnessFactor;
    float normalScale;
    float aoStrength;
    float clearcoatFactor;
    float clearcoatRoughness;
    float subsurfaceStrength;
    float rimStrength;
} mat;

layout(set = 2, binding = 0) uniform sampler2D opaqueSceneTex;
layout(set = 2, binding = 1) uniform sampler2D sceneDepthTex;

layout(push_constant) uniform WaterPush {
    mat4 model;
    vec4 playerWake; // xyz = player world pos, w = wake intensity [0..1]
} pc;

layout(location = 0) out vec4 outWaterColor;

vec3 rotateY(vec3 v, float rad) {
    float c = cos(rad);
    float s = sin(rad);
    return vec3(v.x * c + v.z * s, v.y, -v.x * s + v.z * c);
}

float hash21(vec2 p) {
    p = fract(p * vec2(127.1, 311.7));
    p += dot(p, p + 34.23);
    return fract(p.x * p.y);
}

float vnoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

// Smooth heightfield for multi-scale non-repeating capillary ripples & shoreline foam
float rippleHeight(vec2 p, float t) {
    mat2 r1 = mat2( 0.80, -0.60,  0.60,  0.80);
    mat2 r2 = mat2(-0.54,  0.84, -0.84, -0.54);
    float h = 0.0;
    h += (vnoise(p * 0.24 + vec2( t * 0.14,  t * 0.08)) - 0.5) * 0.42;
    h += (vnoise(r1 * p * 0.48 + vec2(-t * 0.21,  t * 0.16)) - 0.5) * 0.28;
    h += (vnoise(r2 * p * 1.05 + vec2( t * 0.34, -t * 0.26)) - 0.5) * 0.16;
    h += (vnoise(r1 * p * 2.15 + vec2(-t * 0.48, -t * 0.38)) - 0.5) * 0.085;
    h += (vnoise(r2 * p * 4.10 + vec2( t * 0.62,  t * 0.52)) - 0.5) * 0.042;
    h += (vnoise(p * 7.80 + vec2(-t * 0.82,  t * 0.68)) - 0.5) * 0.020;
    return h;
}

float waterFbmFoam(vec2 p, float t) {
    mat2 rot = mat2(0.82, -0.57, 0.57, 0.82);
    float v = 0.0;
    float a = 0.52;
    vec2 q = p * 0.72 + vec2(t * 0.18, -t * 0.11);
    for (int i = 0; i < 4; ++i) {
        v += a * vnoise(q);
        q = rot * q * 2.04 + vec2(4.7, 9.2);
        a *= 0.5;
    }
    return v;
}

vec3 reconstructViewPos(vec2 uv, float depth) {
    vec2 ndc = uv * 2.0 - 1.0;
    vec4 vp = scene.invProj * vec4(ndc, depth, 1.0);
    return vp.xyz / max(vp.w, 1e-6);
}

vec3 reconstructWorldPos(vec2 uv, float depth) {
    vec2 ndc = uv * 2.0 - 1.0;
    vec4 wp = scene.invViewProj * vec4(ndc, depth, 1.0);
    return wp.xyz / max(wp.w, 1e-6);
}

float distributionGGX(vec3 N, vec3 H, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float nh = max(dot(N, H), 0.0);
    float denom = nh * nh * (a2 - 1.0) + 1.0;
    return a2 / max(PI * denom * denom, 1e-6);
}

float sampleWaterShadow(vec3 worldPos, float viewDepth, vec3 N, vec3 L) {
    if (scene.params.y < 0.5) return 1.0;
    int c = 0;
    if (viewDepth > scene.cascadeSplits.y) c = 2;
    else if (viewDepth > scene.cascadeSplits.x) c = 1;

    float rScale = max(1.0, scene.cascadeSplits.x / 16.0);
    float nOff = ((c == 0) ? 0.04 : ((c == 1) ? 0.12 : 0.35)) * rScale;
    vec4 sc = scene.lightSpaceMatrices[c] * vec4(worldPos + N * nOff, 1.0);
    vec3 proj = sc.xyz / sc.w;
    vec2 luv = proj.xy * 0.5 + 0.5;
    if (luv.x < 0.005 || luv.x > 0.995 || luv.y < 0.005 || luv.y > 0.995 || proj.z < 0.0 || proj.z > 1.0) {
        return 1.0;
    }

    vec2 uvMin, uvScale;
    float biasScale;
    if (c == 0) { uvMin = vec2(0.0, 0.0); uvScale = vec2(0.5, 1.0); biasScale = 0.8; }
    else if (c == 1) { uvMin = vec2(0.5, 0.0); uvScale = vec2(0.25, 0.5); biasScale = 1.5; }
    else { uvMin = vec2(0.5, 0.5); uvScale = vec2(0.25, 0.5); biasScale = 3.0; }

    vec2 atlasUv = uvMin + luv * uvScale;
    vec2 texel = 1.0 / vec2(textureSize(shadowAtlas, 0));
    float bias = max(scene.sunDirection.w * 0.45 * biasScale, 0.0006);

    const vec2 offs[4] = vec2[4](
        vec2(-1.2, -0.8), vec2(1.2, -0.8),
        vec2(-0.8,  1.2), vec2(0.8,  1.2)
    );
    float lit = 0.0;
    for (int i = 0; i < 4; ++i) {
        vec2 suv = clamp(atlasUv + offs[i] * texel, uvMin + texel, uvMin + uvScale - texel);
        lit += (proj.z - bias <= texture(shadowAtlas, suv).r) ? 1.0 : 0.0;
    }
    float s = lit * 0.25;
    return mix(s, 1.0, smoothstep(scene.cascadeSplits.z * 0.80, scene.cascadeSplits.z, viewDepth));
}

void main() {
    float t = scene.skyHorizonColor.w;
    vec2 screenSize = vec2(textureSize(opaqueSceneTex, 0));
    vec2 screenUV = clamp(gl_FragCoord.xy / max(screenSize, vec2(1.0)), vec2(0.001), vec2(0.999));

    // 1. Exact View-Space & Vertical Water Depth Reconstruction
    float bgDepth = texture(sceneDepthTex, screenUV).r;
    bool bgIsSky = (bgDepth >= 0.99998);
    vec3 waterViewPos = reconstructViewPos(screenUV, gl_FragCoord.z);
    float viewWaterDist = 32.0;
    float verticalDepth = 16.0;
    vec3 bgWorldPos = inWorldPos - vec3(0.0, 16.0, 0.0);
    if (!bgIsSky) {
        vec3 bgViewPos = reconstructViewPos(screenUV, bgDepth);
        viewWaterDist = max(0.0, waterViewPos.z - bgViewPos.z);
        bgWorldPos = reconstructWorldPos(screenUV, bgDepth);
        verticalDepth = clamp(inWorldPos.y - bgWorldPos.y, 0.0, 40.0);
    }

    // 2. Multi-Scale Organic Capillary Ripple Normals + Player Wake Rings (distance anti-aliased!)
    float detailFade = exp(-inViewDepth * 0.0085);
    float eps = mix(0.24, 0.06, detailFade);
    float hC = rippleHeight(inWorldPos.xz, t);
    float hX = rippleHeight(inWorldPos.xz + vec2(eps, 0.0), t);
    float hZ = rippleHeight(inWorldPos.xz + vec2(0.0, eps), t);
    float rippleStrength = 0.24 * detailFade + 0.06;
    vec2 rippleGrad = vec2(hX - hC, hZ - hC) / eps * rippleStrength;

    // Concentric dynamic wake rings around swimming/wading/low-flying player
    float wakeFoam = 0.0;
    if (pc.playerWake.w > 0.01) {
        vec2 toP = inWorldPos.xz - pc.playerWake.xz;
        float distP = length(toP);
        if (distP < 14.0 && distP > 0.05) {
            float env = exp(-distP * 0.28) * pc.playerWake.w * smoothstep(14.0, 8.0, distP);
            float phase = distP * 5.2 - t * 6.5;
            float wakeSlope = cos(phase) * env * 0.42;
            rippleGrad += (toP / distP) * wakeSlope;
            wakeFoam = smoothstep(0.55, 0.98, sin(phase)) * env * smoothstep(4.8, 0.3, distP) * 0.65;
        }
    }

    vec3 N = normalize(inNormal + vec3(-rippleGrad.x, 0.0, -rippleGrad.y));
    bool fromBelow = !gl_FrontFacing;
    if (fromBelow) N = -N;

    vec3 V = normalize(scene.cameraPos.xyz - inWorldPos);
    vec3 L = normalize(scene.sunDirection.xyz);
    vec3 H = normalize(V + L);
    float ndv = clamp(dot(N, V), 0.0, 1.0);
    float sunDim = clamp(scene.envStateParams.w, 0.04, 1.0);
    float shadow = sampleWaterShadow(inWorldPos, inViewDepth, N, L);

    // 3. Underwater Snell's Window & Total Internal Reflection when viewed from below
    if (fromBelow) {
        float cosCrit = 0.62;
        float snellMask = smoothstep(cosCrit - 0.14, cosCrit + 0.16, ndv);
        vec2 refrUv = clamp(screenUV + N.xz * 0.024, vec2(0.002), vec2(0.998));
        vec3 aboveSky = textureLod(skyboxCube, rotateY(refract(-V, N, 1.333), -scene.skyboxParams.x), 0.0).rgb * max(0.1, scene.skyboxParams.y);
        vec3 tirColor = mix(vec3(0.02, 0.24, 0.32), texture(opaqueSceneTex, refrUv).rgb * vec3(0.45, 0.88, 0.95), 0.42);
        vec3 uwCol = mix(tirColor, aboveSky * vec3(0.82, 0.98, 1.0) + scene.sunColorIntensity.rgb * pow(max(dot(-V, L), 0.0), 16.0) * 0.55, snellMask);
        outWaterColor = vec4(max(uwCol, vec3(0.0)), 0.88);
        return;
    }

    // 4. Depth-Safe Screen-Space Refraction + Shallow Submerged Caustics
    vec2 refrOffset = N.xz * clamp(viewWaterDist * 0.016, 0.0015, 0.028);
    vec2 refrUV = clamp(screenUV + refrOffset, vec2(0.002), vec2(0.998));
    float refrDepth = texture(sceneDepthTex, refrUV).r;
    if (refrDepth < gl_FragCoord.z - 1e-5) {
        refrUV = screenUV; // Foreground object leaked -> fall back cleanly
        refrDepth = bgDepth;
    }
    vec3 refrCol = texture(opaqueSceneTex, refrUV).rgb;
    if (!bgIsSky && verticalDepth < 6.0) {
        float c1 = sin(bgWorldPos.x * 1.45 + t * 1.9) * cos(bgWorldPos.z * 1.35 - t * 1.5);
        float c2 = sin((bgWorldPos.x - bgWorldPos.z) * 1.05 - t * 1.7);
        float caust = pow(clamp(0.5 + 0.5 * (c1 + c2) * 0.5, 0.0, 1.0), 4.0);
        float shallowMask = (1.0 - smoothstep(1.2, 6.0, verticalDepth)) * smoothstep(0.0, 0.25, verticalDepth);
        refrCol += scene.sunColorIntensity.rgb * vec3(0.45, 0.98, 0.95) * caust * shallowMask * (0.25 + 0.75 * shadow) * sunDim * 0.55;
    }

    // 5. Beer-Lambert Optical Depth Absorption + Backlit Wave-Crest Subsurface Scattering
    vec3 absorbCoeff = vec3(0.42, 0.14, 0.085);
    vec3 transmittance = exp(-absorbCoeff * min(viewWaterDist, 28.0));
    vec3 deepScatter = mix(vec3(0.015, 0.10, 0.15), mat.baseColorFactor.rgb * vec3(0.18, 0.55, 0.58), 0.35)
                     * (0.38 + 0.62 * sunDim) * (0.48 + 0.52 * shadow);
    vec3 underwaterCol = refrCol * transmittance + deepScatter * (vec3(1.0) - transmittance);

    // Emerald-jade SSS glowing through wave crests backlit by the sun
    float sssBack = pow(clamp(dot(V, -L + N * 0.35), 0.0, 1.0), 4.0);
    float sssMask = clamp(inWaveCrest * 0.85 + (1.0 - ndv) * 0.35, 0.0, 1.0);
    underwaterCol += vec3(0.06, 0.52, 0.48) * scene.sunColorIntensity.rgb * sssBack * sssMask * (0.30 + 0.70 * shadow) * sunDim * 0.95;

    // 6. Hybrid 12-Step Screen-Space Reflection (SSR) + Crisp HDR Skybox Cubemap Fallback
    vec3 R = reflect(-V, N);
    float skyMipRough = clamp(length(rippleGrad) * 0.65, 0.0, 1.0);
    vec3 sharpSky = textureLod(skyboxCube, rotateY(R, -scene.skyboxParams.x), 0.0).rgb;
    vec3 blurSky  = textureLod(prefilterCube, rotateY(R, -scene.skyboxParams.x), 0.45 + skyMipRough * 1.2).rgb;
    vec3 envRefl  = mix(sharpSky, blurSky, clamp(0.18 + skyMipRough * 0.55, 0.0, 0.85)) * max(0.05, scene.skyboxParams.y);

    // View-space SSR raymarch for surrounding mountains, ruins, castle & character reflections
    vec3 viewN = normalize(mat3(scene.view) * N);
    vec3 viewR = reflect(normalize(waterViewPos), viewN);
    if (viewR.z < 0.15) {
        vec3 ssrHitCol = vec3(0.0);
        float ssrConf = 0.0;
        for (int s = 1; s <= 12; ++s) {
            float tf = float(s) / 12.0;
            float dist = 0.8 + tf * tf * 38.0;
            vec3 marchPos = waterViewPos + viewR * dist;
            vec4 clip = scene.proj * vec4(marchPos, 1.0);
            if (clip.w <= 1e-5) break;
            vec2 suv = (clip.xy / clip.w) * 0.5 + 0.5;
            if (suv.x < 0.01 || suv.x > 0.99 || suv.y < 0.01 || suv.y > 0.99) break;

            float sd = texture(sceneDepthTex, suv).r;
            if (sd >= 0.99998) continue;
            vec3 gPos = reconstructViewPos(suv, sd);
            float dz = gPos.z - marchPos.z;
            if (dz > 0.08 && dz < 2.2 + dist * 0.08) {
                ssrHitCol = texture(opaqueSceneTex, suv).rgb;
                float edgeFade = smoothstep(0.0, 0.10, suv.x) * smoothstep(1.0, 0.90, suv.x)
                               * smoothstep(0.0, 0.12, suv.y) * smoothstep(1.0, 0.88, suv.y);
                ssrConf = edgeFade * (1.0 - smoothstep(0.55, 1.0, tf));
                break;
            }
        }
        envRefl = mix(envRefl, ssrHitCol, ssrConf * 0.82);
    }

    // 7. Physical Schlick Fresnel (F0 = 0.02, IOR = 1.333) + Dual-Lobe GGX Sun Glitter
    float fresnel = clamp(0.02 + 0.98 * pow(1.0 - ndv, 5.0), 0.02, 0.98);
    float broadSun = distributionGGX(N, H, 0.14) * 0.09;
    float glintSun = distributionGGX(N, H, 0.028) * 0.55;
    vec3 sunSpec = scene.sunColorIntensity.rgb * (broadSun + glintSun) * scene.sunColorIntensity.w * sunDim * shadow;

    vec3 color = mix(underwaterCol, envRefl, fresnel) + sunSpec;

    // 8. Animated Shoreline Contact Foam + Crest Seafoam + Wake Foam
    float shoreFoam = 0.0;
    if (!bgIsSky && verticalDepth < 1.15) {
        float fNoise = waterFbmFoam(inWorldPos.xz, t);
        float lapWave = 0.5 + 0.5 * sin(verticalDepth * 14.0 - t * 2.8 + fNoise * 4.5);
        float contact = (1.0 - smoothstep(0.0, 0.42, verticalDepth)) * 0.85;
        float band = (1.0 - smoothstep(0.18, 1.05, verticalDepth)) * smoothstep(0.38, 0.82, fNoise * 0.65 + lapWave * 0.35);
        shoreFoam = clamp(max(contact, band) * 0.92, 0.0, 1.0);
    }
    float crestFoam = smoothstep(0.76, 1.0, inWaveCrest) * smoothstep(0.36, 0.72, waterFbmFoam(inWorldPos.xz * 1.4, t * 1.3)) * 0.42;
    float totalFoam = clamp(shoreFoam + crestFoam + wakeFoam, 0.0, 1.0);
    vec3 foamLit = (scene.sunColorIntensity.rgb * (0.55 + 0.45 * shadow) * sunDim + scene.skyHorizonColor.rgb * 0.38) * 0.82;
    color = mix(color, foamLit, totalFoam * 0.82);

    // 9. Exact Matching Exponential Height Fog + Mie Sun In-Scattering
    if (scene.fogColorDensity.w > 1e-6) {
        vec3 camToFrag = inWorldPos - scene.cameraPos.xyz;
        float dist = length(camToFrag);
        vec3 rayDir = camToFrag / max(dist, 1e-4);
        float baseH = scene.fogHeightParams.x;
        float falloff = max(0.005, scene.fogHeightParams.y);
        float avgHeight = 0.5 * (exp(-falloff * max(0.0, scene.cameraPos.y - baseH)) + exp(-falloff * max(0.0, inWorldPos.y - baseH)));
        float optDepth = dist * scene.fogColorDensity.w * (0.35 + 1.35 * avgHeight);
        float fogFactor = clamp(1.0 - exp(-(optDepth * optDepth * 0.45 + optDepth * 0.55)), 0.0, 0.94);
        float miePhase = pow(max(dot(rayDir, L), 0.0), 6.0) * scene.fogHeightParams.z;
        vec3 fogCol = scene.fogColorDensity.rgb + scene.sunColorIntensity.rgb * miePhase * 0.65;
        color = mix(color, fogCol, fogFactor);
    }

    // Soft shoreline alpha feathering prevents any harsh geometry clipping line
    float shoreAlpha = bgIsSky ? 1.0 : smoothstep(0.0, 0.14, verticalDepth);
    outWaterColor = vec4(max(color, vec3(0.0)), shoreAlpha);
}
