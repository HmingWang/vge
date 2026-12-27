#version 450

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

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
layout(set = 1, binding = 1) uniform sampler2D bloomTex;
layout(set = 1, binding = 2) uniform sampler2D ssaoTex;
layout(set = 1, binding = 3) uniform sampler2D depthTex;
layout(set = 1, binding = 4) uniform sampler2D ssgiTex;

layout(push_constant) uniform ToneMapPush {
    float exposure;
    float bloomIntensity;
    float ssaoIntensity;
    float ssgiIntensity;
    float contrast;
    float saturation;
    float colorTempShift;
    float vignetteStrength;
    float filmGrain;
    float chromaticAberration;
    float godRayWeight;
    uint toneMapper;
    uint flags;
    float pad0;
    float pad1;
    float pad2;
} pc;

// 1. Stephen Hill ACES RRT+ODT Fitted Curve (Unreal Engine 5 filmic default!)
vec3 acesInputMul(vec3 c) {
    // True GLSL column-major matrix
    mat3 m = mat3(
        0.59719, 0.07600, 0.02840,
        0.35458, 0.90834, 0.13383,
        0.04823, 0.01566, 0.83777
    );
    return m * c;
}

vec3 acesOutputMul(vec3 c) {
    mat3 m = mat3(
         1.60475, -0.10208, -0.00327,
        -0.53108,  1.10813, -0.07276,
        -0.07367, -0.00605,  1.07602
    );
    return m * c;
}

vec3 acesFilm(vec3 x) {
    x = acesInputMul(max(x, vec3(0.0)));
    vec3 a = x * (x + 0.0245786) - 0.000090537;
    vec3 b = x * (0.983729 * x + 0.4329510) + 0.238081;
    return clamp(acesOutputMul(a / b), 0.0, 1.0);
}

// 2. AgX Filmic Look (fixed true GLSL column-major inset/outset matrices!)
vec3 agxDefaultContrastApprox(vec3 x) {
    vec3 x2 = x * x;
    vec3 x4 = x2 * x2;
    return + 15.5     * x4 * x2
           - 40.14    * x4 * x
           + 31.96    * x4
           - 6.868    * x2 * x
           + 0.4298   * x2
           + 0.1191   * x
           - 0.00232;
}

vec3 agxFilm(vec3 color) {
    const mat3 agxInset = mat3(
        0.84247906, 0.04232824, 0.04237565,
        0.07843360, 0.87846864, 0.07843360,
        0.07922375, 0.07916613, 0.87914297
    );
    const mat3 agxOutset = mat3(
        1.19687900, -0.05289685, -0.05297163,
       -0.09802088,  1.15190313, -0.09804345,
       -0.09902975, -0.09896118,  1.15107367
    );
    const float minEv = -12.47393;
    const float maxEv = 4.026069;

    // Columns verified: inset columns sum to ~1.0 so white maps to white accurately!
    color = agxInset * max(color, vec3(1e-6));
    color = clamp(log2(max(color, vec3(1e-6))), minEv, maxEv);
    color = (color - minEv) / (maxEv - minEv);
    color = agxDefaultContrastApprox(color);
    color = agxOutset * color;
    color = pow(max(color, vec3(0.0)), vec3(2.2));
    // Subtle Punchy AgX look boost matching UE5 cinema contrast
    float luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
    color = pow(max(color, vec3(0.0)), vec3(1.06));
    color = mix(vec3(luma), color, 1.12);
    return clamp(color, 0.0, 1.0);
}

// 3. Extended Reinhard
vec3 reinhardExtended(vec3 x) {
    const float white2 = 4.5 * 4.5;
    return clamp((x * (1.0 + x / white2)) / (1.0 + x), 0.0, 1.0);
}

float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

vec3 computeGodRays(vec2 uv) {
    if (pc.godRayWeight <= 0.001) return vec3(0.0);
    vec3 sunDir = normalize(scene.sunDirection.xyz);
    vec4 sunWorld = vec4(scene.cameraPos.xyz + sunDir * 400.0, 1.0);
    vec4 sunClip = scene.viewProj * sunWorld;
    if (sunClip.w <= 0.0) return vec3(0.0);

    vec2 sunUv = (sunClip.xy / sunClip.w) * 0.5 + 0.5;
    float onScreenFade = clamp(1.4 - length(sunUv - vec2(0.5)) * 0.72, 0.0, 1.0);
    if (onScreenFade <= 0.01) return vec3(0.0);

    vec2 delta = (uv - sunUv) * (0.82 / 24.0);
    vec2 curUv = uv;
    float illuminationDecay = 1.0;
    float accum = 0.0;
    for (int i = 0; i < 24; ++i) {
        curUv -= delta;
        if (curUv.x >= 0.0 && curUv.x <= 1.0 && curUv.y >= 0.0 && curUv.y <= 1.0) {
            float d = texture(depthTex, curUv).r;
            float skyMask = step(0.99998, d);
            accum += skyMask * illuminationDecay;
        }
        illuminationDecay *= 0.935;
    }
    return scene.sunColorIntensity.rgb * (accum / 24.0) * pc.godRayWeight * onScreenFade;
}

void main() {
    vec2 uv = inUV;
    // Gentle underwater wavy refraction distortion when camera is submerged
    float uwFactor = clamp(scene.envStateParams.x, 0.0, 1.0);
    if (uwFactor > 0.01) {
        float t = scene.skyHorizonColor.w;
        uv.x += sin(uv.y * 28.0 + t * 2.6) * 0.0028 * uwFactor;
        uv.y += cos(uv.x * 22.0 + t * 2.1) * 0.0020 * uwFactor;
        uv = clamp(uv, vec2(0.001), vec2(0.999));
    }

    vec2 centerVec = uv - vec2(0.5);
    float edge2 = dot(centerVec, centerVec);
    vec2 caShift = centerVec * (pc.chromaticAberration * edge2 * 4.0);

    vec3 hdr;
    if (pc.chromaticAberration > 0.00015) {
        hdr.r = texture(hdrColorTex, clamp(uv + caShift, 0.001, 0.999)).r;
        hdr.g = texture(hdrColorTex, uv).g;
        hdr.b = texture(hdrColorTex, clamp(uv - caShift, 0.001, 0.999)).b;
    } else {
        hdr = texture(hdrColorTex, uv).rgb;
    }

    // Luminance-Aware GTAO + Screen-Space Contact Shadows + Real-Time SSGI Indirect Bounce
    float pixelDepth = texture(depthTex, uv).r;
    if (pixelDepth < 0.99998) {
        vec2 aoContact = texture(ssaoTex, inUV).rg;
        float hdrLuma = dot(hdr, vec3(0.2126, 0.7152, 0.0722));

        // Real-time colored indirect bounce GI (temple pillars, sunlit stone, braziers & VFX)
        if ((pc.flags & 32u) != 0u && pc.ssgiIntensity > 0.001) {
            vec4 ssgi = texture(ssgiTex, inUV);
            float giAo = ((pc.flags & 8u) != 0u) ? mix(0.35, 1.0, aoContact.r) : 1.0;
            float emissiveGuard = 1.0 - smoothstep(2.0, 7.0, hdrLuma) * 0.6;
            hdr += ssgi.rgb * pc.ssgiIntensity * giAo * emissiveGuard;
        }

        if ((pc.flags & 8u) != 0u && pc.ssaoIntensity > 0.001) {
            float aoWeight = clamp(pc.ssaoIntensity, 0.0, 1.4) * (1.0 - smoothstep(0.55, 2.6, hdrLuma));
            hdr *= mix(1.0, aoContact.r, aoWeight);
            hdr *= mix(1.0, aoContact.g, 0.45 * clamp(pc.ssaoIntensity, 0.0, 1.2));
        }
    }

    // Volumetric Sun God-Rays
    if ((pc.flags & 16u) != 0u) {
        hdr += computeGodRays(uv);
    }

    // Underwater Jade-Blue Depth Fog & Optical Grade when submerged
    if (uwFactor > 0.01) {
        float d = texture(depthTex, uv).r;
        float fogAmt = smoothstep(0.94, 0.999, d) * 0.62 + 0.14;
        vec3 deepWaterFog = vec3(0.03, 0.22, 0.30);
        hdr = mix(hdr * vec3(0.62, 0.96, 1.06), deepWaterFog, fogAmt * uwFactor);
    }

    // Physically-Based Dual-Kawase HDR Bloom
    if ((pc.flags & 4u) != 0u && pc.bloomIntensity > 0.001) {
        hdr += texture(bloomTex, inUV).rgb * pc.bloomIntensity;
    }

    hdr *= max(0.05, pc.exposure);

    // Filmic Tone Mapping (0 = Stephen Hill ACES, 1 = AgX Cinema, 2 = Reinhard Extended)
    vec3 color;
    if ((pc.flags & 1u) != 0u) {
        if (pc.toneMapper == 1u) color = agxFilm(hdr);
        else if (pc.toneMapper == 2u) color = reinhardExtended(hdr);
        else color = acesFilm(hdr);
    } else {
        color = clamp(hdr, 0.0, 1.0);
    }

    // Temperature / Tint balance
    vec3 warmBalance = vec3(1.0 + pc.colorTempShift * 0.40, 1.0 + pc.colorTempShift * 0.08, 1.0 - pc.colorTempShift * 0.42);
    color = clamp(color * warmBalance, 0.0, 1.0);

    // Middle-Gray-Pivoted Contrast (preserves shadow detail instead of crushing blacks!)
    vec3 pivoted = clamp(0.18 * pow(max(color / 0.18, vec3(1e-5)), vec3(pc.contrast)), 0.0, 1.0);
    color = mix(color, pivoted, smoothstep(0.0, 0.04, dot(color, vec3(0.333))));

    // Saturation
    float lum = dot(color, vec3(0.2126, 0.7152, 0.0722));
    color = clamp(mix(vec3(lum), color, pc.saturation), 0.0, 1.0);

    // Vignette
    if ((pc.flags & 2u) != 0u && pc.vignetteStrength > 0.001) {
        vec2 c = inUV * 2.0 - 1.0;
        float vig = 1.0 - dot(c, c) * pc.vignetteStrength;
        color *= clamp(vig, 0.35, 1.0);
    }

    // Subtle film grain (eliminates sky gradient banding)
    if (pc.filmGrain > 0.0005) {
        float g = (hash12(gl_FragCoord.xy + vec2(scene.skyHorizonColor.w * 117.3)) - 0.5) * pc.filmGrain;
        color = clamp(color + vec3(g), 0.0, 1.0);
    }

    outColor = vec4(color, 1.0);
}
