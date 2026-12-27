#version 450

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outHdrColor;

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
    vec4 skyZenithColor;      // rgb = zenith, w = cloudCoverage
    vec4 skyHorizonColor;     // rgb = horizon, w = elapsedTime
    vec4 fogColorDensity;
    vec4 fogHeightParams;
    vec4 params;
    PointLight pointLights[16];
    vec4 skyboxParams;    // x = skyboxRotRad, y = skyboxExposure, z = useCubemap (0/1), w = giStrength
    vec4 giParams;        // x = ssgiIntensity, y = ssgiRadius, z = skyVisibility, w = multiBounceStrength
    vec4 shCoeffs[9];
    vec4 envStateParams;
} scene;

layout(set = 0, binding = 3) uniform samplerCube skyboxCube;

vec3 rotateY(vec3 v, float rad) {
    float c = cos(rad);
    float s = sin(rad);
    return vec3(v.x * c + v.z * s, v.y, -v.x * s + v.z * c);
}

float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float noise2(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(
        mix(hash21(i + vec2(0.0, 0.0)), hash21(i + vec2(1.0, 0.0)), u.x),
        mix(hash21(i + vec2(0.0, 1.0)), hash21(i + vec2(1.0, 1.0)), u.x),
        u.y
    );
}

float fbm(vec2 p) {
    float v = 0.0;
    float a = 0.5;
    mat2 rot = mat2(0.80, -0.60, 0.60, 0.80);
    for (int i = 0; i < 5; ++i) {
        v += a * noise2(p);
        p = rot * p * 2.03 + vec2(11.3, 7.1);
        a *= 0.5;
    }
    return v;
}

void main() {
    vec2 ndc = inUV * 2.0 - 1.0;
    vec4 farPos = scene.invViewProj * vec4(ndc, 1.0, 1.0);
    vec3 rayDir = normalize(farPos.xyz / max(farPos.w, 1e-5) - scene.cameraPos.xyz);
    vec3 sunDir = normalize(scene.sunDirection.xyz);
    float sunCos = max(dot(rayDir, sunDir), 0.0);

    vec3 sky;
    if (scene.skyboxParams.z > 0.5) {
        // True HDR Cubemap Skybox sampling with seamless rotation & live drifting atmospheric clouds
        vec3 rotDir = rotateY(rayDir, -scene.skyboxParams.x);
        sky = texture(skyboxCube, rotDir).rgb * max(0.05, scene.skyboxParams.y);

        // Live animated thin high-altitude clouds blended softly over the cubemap (no horizon stretching)
        float coverage = clamp(scene.skyZenithColor.w, 0.0, 1.0);
        if (rayDir.y > 0.09 && coverage > 0.02) {
            float t = scene.skyHorizonColor.w;
            vec2 cloudUv = rayDir.xz / (rayDir.y + 0.22);
            vec2 drift1 = cloudUv * 0.72 + vec2(t * 0.011, t * 0.005);
            vec2 drift2 = cloudUv * 1.48 - vec2(t * 0.007, -t * 0.010);
            float c1 = fbm(drift1);
            float c2 = fbm(drift2);
            float density = smoothstep(1.02 - coverage * 0.92, 1.02 - coverage * 0.18, c1 * 0.68 + c2 * 0.32);

            float sunSample = fbm(drift1 + sunDir.xz * 0.22);
            float selfLit = clamp(1.0 - (sunSample - c1) * 2.6, 0.28, 1.0);
            float silverLining = pow(sunCos, 8.0) * (1.0 - density * 0.5) * 0.85;

            vec3 cloudShadow = mix(scene.skyZenithColor.rgb * 0.45, scene.fogColorDensity.rgb * 0.72, 0.5);
            vec3 cloudBright = scene.sunColorIntensity.rgb * (0.85 + silverLining);
            vec3 cloudCol = mix(cloudShadow, cloudBright, selfLit);
            float horizonFade = smoothstep(0.09, 0.34, rayDir.y);
            sky = mix(sky, cloudCol, density * horizonFade * 0.42);
        }
    } else {
        // Fallback: Physical Rayleigh Zenith-to-Horizon Atmospheric Gradient + Sun Disc + Clouds
        float up = clamp(rayDir.y, 0.0, 1.0);
        float horizonBlend = pow(1.0 - up, 3.2);
        sky = mix(scene.skyZenithColor.rgb, scene.skyHorizonColor.rgb, horizonBlend);

        if (rayDir.y < 0.0) {
            vec3 lower = scene.fogColorDensity.rgb * 0.48;
            sky = mix(scene.skyHorizonColor.rgb * 0.85, lower, clamp(-rayDir.y * 5.0, 0.0, 1.0));
        }

        float wideHalo = pow(sunCos, 6.0) * 0.45 * max(0.25, scene.fogHeightParams.z);
        float tightHalo = pow(sunCos, 96.0) * 1.4;
        float sunDisc = smoothstep(0.9988, 0.9995, sunCos) * 8.5;
        sky += scene.sunColorIntensity.rgb * (wideHalo + tightHalo + sunDisc);

        float coverage = clamp(scene.skyZenithColor.w, 0.0, 1.0);
        if (rayDir.y > 0.025 && coverage > 0.02) {
            float t = scene.skyHorizonColor.w;
            vec2 cloudUv = rayDir.xz / (rayDir.y + 0.14);
            vec2 drift1 = cloudUv * 0.72 + vec2(t * 0.012, t * 0.005);
            vec2 drift2 = cloudUv * 1.48 - vec2(t * 0.008, -t * 0.011);
            float c1 = fbm(drift1);
            float c2 = fbm(drift2);
            float density = smoothstep(1.0 - coverage * 1.05, 1.0 - coverage * 0.25, c1 * 0.68 + c2 * 0.32);

            float sunSample = fbm(drift1 + sunDir.xz * 0.22);
            float selfLit = clamp(1.0 - (sunSample - c1) * 2.8, 0.22, 1.0);
            float silverLining = pow(sunCos, 8.0) * (1.0 - density * 0.5) * 0.95;

            vec3 cloudShadow = mix(scene.skyZenithColor.rgb * 0.42, scene.fogColorDensity.rgb * 0.65, 0.5);
            vec3 cloudBright = scene.sunColorIntensity.rgb * (0.95 + silverLining);
            vec3 cloudCol = mix(cloudShadow, cloudBright, selfLit);
            float horizonFade = smoothstep(0.025, 0.20, rayDir.y);
            sky = mix(sky, cloudCol, density * horizonFade * 0.82);
        }
    }

    // Distant horizon mist veil seamlessly blends skybox into world fog
    float haze = pow(1.0 - abs(rayDir.y), 9.0);
    sky = mix(sky, scene.fogColorDensity.rgb, haze * 0.48);

    outHdrColor = vec4(max(sky, vec3(0.0)), 1.0);
}
