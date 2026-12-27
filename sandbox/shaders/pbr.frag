#version 450

const float PI = 3.14159265359;

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inTangent;
layout(location = 4) in float inViewDepth;

struct PointLight {
    vec4 positionRange;   // xyz = pos, w = range
    vec4 colorIntensity;  // rgb = color, w = intensity
};

layout(set = 0, binding = 0) uniform SceneUBO {
    mat4 view;
    mat4 proj;
    mat4 viewProj;
    mat4 invViewProj;
    mat4 invProj;
    mat4 lightSpaceMatrices[3];
    vec4 cascadeSplits;       // x=nearEnd, y=midEnd, z=farEnd, w=shadowSoftness
    vec4 cameraPos;           // xyz = camPos, w = ambientStrength
    vec4 sunDirection;        // xyz = dir towards sun, w = shadowBias
    vec4 sunColorIntensity;   // rgb = color, w = intensity
    vec4 skyZenithColor;      // rgb = zenith, w = cloudCoverage
    vec4 skyHorizonColor;     // rgb = horizon, w = elapsedTime
    vec4 fogColorDensity;     // rgb = fogColor, w = fogDensity
    vec4 fogHeightParams;     // x = baseHeight, y = heightFalloff, z = mieScatter, w = godRayWeight
    vec4 params;              // x = pointLightCount, y = enableShadows, z = iblStrength, w = exposure
    PointLight pointLights[16];
    vec4 skyboxParams;        // x = skyboxRotRad, y = skyboxExposure, z = useCubemap (0/1), w = giStrength
    vec4 giParams;            // x = ssgiIntensity, y = ssgiRadius, z = skyVisibility, w = multiBounceStrength
    vec4 shCoeffs[9];         // L2 Spherical Harmonics diffuse irradiance (rgb in .xyz)
    vec4 envStateParams;      // x = underwaterFactor, y = waterSurfaceY, z = interiorBlend, w = interiorSunScale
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

layout(set = 1, binding = 1) uniform sampler2D albedoTex;
layout(set = 1, binding = 2) uniform sampler2D normalTex;
layout(set = 1, binding = 3) uniform sampler2D metallicRoughnessTex;

layout(location = 0) out vec4 outHdrColor;

// 16-tap Poisson Disk for buttery Unreal-style soft PCF shadows
const vec2 POISSON_16[16] = vec2[16](
    vec2(-0.94201624, -0.39906216), vec2( 0.94558609, -0.76890725),
    vec2(-0.09418410, -0.92938870), vec2( 0.34495938,  0.29387760),
    vec2(-0.91588581,  0.45771432), vec2(-0.81544232, -0.87912464),
    vec2(-0.38277543,  0.27676845), vec2( 0.97484398,  0.75648379),
    vec2( 0.44323325, -0.97511554), vec2( 0.53742981, -0.47373420),
    vec2(-0.26496911, -0.41893023), vec2( 0.79197514,  0.19090188),
    vec2(-0.24188840,  0.99706507), vec2(-0.81409955,  0.91437590),
    vec2( 0.19984126,  0.78641367), vec2( 0.14383161, -0.14100790)
);

float interleavedGradientNoise(vec2 px) {
    return fract(52.9829189 * fract(dot(px, vec2(0.06711056, 0.00583715))));
}

float distributionGGX(vec3 N, vec3 H, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float NdotH = max(dot(N, H), 0.0);
    float NdotH2 = NdotH * NdotH;
    float denom = NdotH2 * (a2 - 1.0) + 1.0;
    return a2 / max(PI * denom * denom, 1e-6);
}

float geometrySchlickGGX(float NdotV, float roughness) {
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;
    return NdotV / max(NdotV * (1.0 - k) + k, 1e-6);
}

float geometrySmith(vec3 N, vec3 V, vec3 L, float roughness) {
    return geometrySchlickGGX(max(dot(N, V), 0.0), roughness)
         * geometrySchlickGGX(max(dot(N, L), 0.0), roughness);
}

vec3 fresnelSchlick(float cosTheta, vec3 F0) {
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

vec3 fresnelSchlickRoughness(float cosTheta, vec3 F0, float roughness) {
    return F0 + (max(vec3(1.0 - roughness), F0) - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

vec3 evaluateLight(
    vec3 N, vec3 V, vec3 L, vec3 radiance,
    vec3 albedo, float metallic, float roughness, vec3 F0
) {
    float NdotL = dot(N, L);

    // Subsurface scattering wrap lighting (skin, silk banners, jade, leaves)
    vec3 sss = vec3(0.0);
    if (mat.subsurfaceStrength > 1e-4) {
        float wrap = max(0.0, (NdotL + 0.55) / 1.55);
        float backScatter = pow(clamp(dot(V, -L), 0.0, 1.0), 3.0);
        sss = albedo * radiance * (wrap * 0.35 + backScatter * 0.65) * mat.subsurfaceStrength * (1.0 - metallic);
    }

    float clampedNdotL = max(NdotL, 0.0);
    if (clampedNdotL <= 0.0) return sss;

    vec3 H = normalize(V + L);
    float D = distributionGGX(N, H, roughness);
    float G = geometrySmith(N, V, L, roughness);
    vec3 F = fresnelSchlick(max(dot(H, V), 0.0), F0);

    vec3 specular = (D * G * F) / max(4.0 * max(dot(N, V), 0.0) * clampedNdotL, 1e-5);
    vec3 kD = (vec3(1.0) - F) * (1.0 - metallic);
    vec3 direct = (kD * albedo / PI + specular) * radiance * clampedNdotL;

    // Dual-lobe Clearcoat specular (lacquered temple pillars, wet stone, gilded armor)
    if (mat.clearcoatFactor > 1e-4) {
        float ccRough = clamp(mat.clearcoatRoughness, 0.04, 1.0);
        float ccD = distributionGGX(N, H, ccRough);
        float ccG = geometrySmith(N, V, L, ccRough);
        float ccF = fresnelSchlick(max(dot(H, V), 0.0), vec3(0.04)).r;
        float ccSpec = (ccD * ccG * ccF) / max(4.0 * max(dot(N, V), 0.0) * clampedNdotL, 1e-5);
        direct *= (1.0 - mat.clearcoatFactor * ccF * 0.35);
        direct += vec3(ccSpec * mat.clearcoatFactor) * radiance * clampedNdotL;
    }

    return direct + sss;
}

float sampleCascade(int cascadeIdx, vec3 worldPos, vec3 N, vec3 L) {
    // Normal-Offset World-Space Bias scaled by cascade radius eliminates shadow acne on distant terrain!
    float rScale = max(1.0, scene.cascadeSplits.x / 16.0);
    float normalOffset = ((cascadeIdx == 0) ? 0.038 : ((cascadeIdx == 1) ? 0.115 : 0.36)) * rScale;
    float ndl = max(dot(N, L), 0.0);
    vec3 offsetWorld = worldPos + N * (normalOffset * (1.0 - ndl * 0.65));

    vec4 sc = scene.lightSpaceMatrices[cascadeIdx] * vec4(offsetWorld, 1.0);
    vec3 proj = sc.xyz / sc.w;
    vec2 localUv = proj.xy * 0.5 + 0.5;
    if (localUv.x < 0.002 || localUv.x > 0.998 || localUv.y < 0.002 || localUv.y > 0.998 || proj.z < 0.0 || proj.z > 1.0) {
        return -1.0; // Signal out of bounds -> fallback to next cascade
    }

    vec2 uvMin, uvScale;
    float spreadTexels;
    float biasScale;
    if (cascadeIdx == 0) {
        uvMin = vec2(0.0, 0.0);
        uvScale = vec2(0.5, 1.0);
        spreadTexels = 2.4;
        biasScale = 0.8;
    } else if (cascadeIdx == 1) {
        uvMin = vec2(0.5, 0.0);
        uvScale = vec2(0.25, 0.5);
        spreadTexels = 2.0;
        biasScale = 1.4;
    } else {
        uvMin = vec2(0.5, 0.5);
        uvScale = vec2(0.25, 0.5);
        spreadTexels = 1.6;
        biasScale = 3.2;
    }

    vec2 atlasUv = uvMin + localUv * uvScale;
    vec2 atlasTexel = 1.0 / vec2(textureSize(shadowAtlas, 0));
    vec2 radius = atlasTexel * spreadTexels * max(0.35, scene.cascadeSplits.w);
    vec2 clampMin = uvMin + atlasTexel * 2.0;
    vec2 clampMax = uvMin + uvScale - atlasTexel * 2.0;

    float bias = max(scene.sunDirection.w * 0.45 * biasScale * (1.0 - ndl), scene.sunDirection.w * 0.22 * biasScale);

    // Rotate 16-tap Poisson Disk per pixel using interleaved gradient noise (no banding!)
    float ang = interleavedGradientNoise(gl_FragCoord.xy) * 6.2831853;
    float ca = cos(ang), sa = sin(ang);
    mat2 rot = mat2(ca, -sa, sa, ca);

    float lit = 0.0;
    for (int i = 0; i < 16; ++i) {
        vec2 ofs = (rot * POISSON_16[i]) * radius;
        vec2 suv = clamp(atlasUv + ofs, clampMin, clampMax);
        float d = texture(shadowAtlas, suv).r;
        lit += (proj.z - bias <= d) ? 1.0 : 0.0;
    }
    return lit * (1.0 / 16.0);
}

float computeCascadedShadow(vec3 worldPos, float viewDepth, vec3 N, vec3 L) {
    if (scene.params.y < 0.5) return 1.0;

    int c = 0;
    if (viewDepth > scene.cascadeSplits.y) c = 2;
    else if (viewDepth > scene.cascadeSplits.x) c = 1;

    float s = sampleCascade(c, worldPos, N, L);
    if (s < 0.0) {
        if (c < 2) s = sampleCascade(c + 1, worldPos, N, L);
        if (s < 0.0) return 1.0;
    }

    // Smooth cross-fade across cascade split borders
    if (c == 0 && viewDepth > scene.cascadeSplits.x * 0.82) {
        float sNext = sampleCascade(1, worldPos, N, L);
        if (sNext >= 0.0) {
            float blend = clamp((viewDepth - scene.cascadeSplits.x * 0.82) / (scene.cascadeSplits.x * 0.18), 0.0, 1.0);
            s = mix(s, sNext, blend);
        }
    } else if (c == 1 && viewDepth > scene.cascadeSplits.y * 0.82) {
        float sNext = sampleCascade(2, worldPos, N, L);
        if (sNext >= 0.0) {
            float blend = clamp((viewDepth - scene.cascadeSplits.y * 0.82) / (scene.cascadeSplits.y * 0.18), 0.0, 1.0);
            s = mix(s, sNext, blend);
        }
    }
    // Smoothly fade Cascade 2 out near its far boundary (no hard cutoff stripe)
    s = mix(s, 1.0, smoothstep(scene.cascadeSplits.z * 0.80, scene.cascadeSplits.z, viewDepth));
    return s;
}

// Unreal Engine 4/5 Karis analytical Split-Sum BRDF approximation
vec3 envBRDFApprox(vec3 F0, float roughness, float NdotV) {
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4( 1.0,  0.0425,  1.040, -0.040);
    vec4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NdotV)) * r.x + r.y;
    vec2 AB = vec2(-1.04, 1.04) * a004 + r.zw;
    return F0 * AB.x + AB.y;
}

vec3 sampleProceduralIBL(vec3 dir, float roughness, vec3 sunL) {
    float up = clamp(dir.y * 0.5 + 0.5, 0.0, 1.0);
    vec3 groundCol = mix(scene.fogColorDensity.rgb * 0.28, scene.sunColorIntensity.rgb * 0.14, 0.35);
    vec3 skyGrad = mix(scene.skyHorizonColor.rgb, scene.skyZenithColor.rgb, pow(clamp(dir.y, 0.0, 1.0), 0.55));
    vec3 env = mix(groundCol, skyGrad, smoothstep(0.32, 0.62, up));

    // Subtle procedural sky-cloud modulation so wet puddles & gold armor reflect organic structure!
    if (dir.y > 0.04) {
        float w = sin(dir.x * 5.2 + dir.z * 3.1 + scene.skyHorizonColor.w * 0.08)
                * cos(dir.z * 4.4 - dir.x * 2.7 + scene.skyHorizonColor.w * 0.05);
        float cloudMod = smoothstep(-0.2, 0.65, w) * clamp(scene.skyZenithColor.w, 0.0, 1.0) * (1.0 - roughness * 0.72);
        env = mix(env, scene.sunColorIntensity.rgb * 0.58 + scene.skyHorizonColor.rgb * 0.45, cloudMod * 0.32);
    }

    // Crisp sun specular lobe so wet flagstones & gilded weapons sparkle realistically!
    float sunDot = max(dot(dir, sunL), 0.0);
    float specExp = mix(220.0, 6.0, roughness * roughness);
    float sunLobe = pow(sunDot, specExp) * (1.0 - roughness * 0.78) * 0.85;
    env += scene.sunColorIntensity.rgb * sunLobe * max(0.25, scene.sunColorIntensity.w * 0.32);
    return env;
}

vec3 rotateY(vec3 v, float rad) {
    float c = cos(rad);
    float s = sin(rad);
    return vec3(v.x * c + v.z * s, v.y, -v.x * s + v.z * c);
}

vec3 evalSH9(vec3 n) {
    vec3 res = scene.shCoeffs[0].rgb * 0.282095
             + scene.shCoeffs[1].rgb * (0.488603 * n.y)
             + scene.shCoeffs[2].rgb * (0.488603 * n.z)
             + scene.shCoeffs[3].rgb * (0.488603 * n.x)
             + scene.shCoeffs[4].rgb * (1.092548 * n.x * n.y)
             + scene.shCoeffs[5].rgb * (1.092548 * n.y * n.z)
             + scene.shCoeffs[6].rgb * (0.315392 * (3.0 * n.z * n.z - 1.0))
             + scene.shCoeffs[7].rgb * (1.092548 * n.x * n.z)
             + scene.shCoeffs[8].rgb * (0.546274 * (n.x * n.x - n.y * n.y));
    return max(res, vec3(0.0));
}

void main() {
    vec4 albedoSample = texture(albedoTex, inUV);
    float alpha = albedoSample.a * mat.baseColorFactor.a;
    if (alpha < 0.35) {
        discard;
    }
    vec3 albedo = albedoSample.rgb * mat.baseColorFactor.rgb;

    vec4 mrSample = texture(metallicRoughnessTex, inUV);
    float metallic = clamp(mrSample.b * mat.metallicFactor, 0.0, 1.0);
    float roughness = clamp(mrSample.g * mat.roughnessFactor, 0.04, 1.0);

    // Double-sided normal + NaN-safe tangent-space normal mapping
    vec3 N = normalize(inNormal);
    if (!gl_FrontFacing) N = -N;

    vec3 tOrtho = inTangent.xyz - dot(inTangent.xyz, N) * N;
    float tLen2 = dot(tOrtho, tOrtho);
    if (tLen2 > 1e-6 && mat.normalScale > 1e-4) {
        vec3 T = tOrtho * inversesqrt(tLen2);
        vec3 B = cross(N, T) * (inTangent.w >= 0.0 ? 1.0 : -1.0);
        vec3 mapN = texture(normalTex, inUV).xyz * 2.0 - 1.0;
        mapN.xy *= mat.normalScale;
        vec3 mapped = mat3(T, B, N) * mapN;
        float mLen2 = dot(mapped, mapped);
        if (mLen2 > 1e-6) N = mapped * inversesqrt(mLen2);
    }

    // Geometric Specular Anti-Aliasing (eliminates distant shimmer/fireflies on temple roofs!)
    vec3 dNdx = dFdx(N);
    vec3 dNdy = dFdy(N);
    float variance = dot(dNdx, dNdx) + dot(dNdy, dNdy);
    float kernelRoughness2 = min(2.0 * variance, 0.18);
    roughness = sqrt(clamp(roughness * roughness + kernelRoughness2, 0.0016, 1.0));

    vec3 V = normalize(scene.cameraPos.xyz - inWorldPos);
    vec3 sunL = normalize(scene.sunDirection.xyz);
    vec3 F0 = mix(vec3(0.04), albedo, metallic);

    vec3 Lo = vec3(0.0);

    // 1. Directional Sun Light + 3-Cascade Poisson PCF Shadow Atlas (dimmed seamlessly inside interiors!)
    float sunDim = clamp(scene.envStateParams.w, 0.02, 1.0);
    vec3 sunRadiance = scene.sunColorIntensity.rgb * scene.sunColorIntensity.w * sunDim;
    float shadow = computeCascadedShadow(inWorldPos, inViewDepth, N, sunL);
    Lo += evaluateLight(N, V, sunL, sunRadiance, albedo, metallic, roughness, F0) * shadow;

    // 2. Dynamic Point Lights (16 closest: Braziers, Castle Torches, Cave Crystals, Dungeon Relics, VFX)
    int lightCount = min(16, int(scene.params.x + 0.5));
    for (int i = 0; i < lightCount; ++i) {
        vec3 toLight = scene.pointLights[i].positionRange.xyz - inWorldPos;
        float dist = length(toLight);
        float range = max(scene.pointLights[i].positionRange.w, 0.001);
        if (dist < range) {
            vec3 L = toLight / max(dist, 1e-4);
            float ratio = clamp(1.0 - pow(dist / range, 4.0), 0.0, 1.0);
            float atten = (ratio * ratio) / (dist * dist + 0.28);
            vec3 radiance = scene.pointLights[i].colorIntensity.rgb * scene.pointLights[i].colorIntensity.w * atten;
            Lo += evaluateLight(N, V, L, radiance, albedo, metallic, roughness, F0);
        }
    }

    // 3. Analytical UE5 Karis Split-Sum IBL + L2 SH9 Diffuse GI + Prefiltered Cubemap + Multi-Bounce GI
    float ndv = clamp(dot(N, V), 0.0, 1.0);
    vec3 R = reflect(-V, N);
    vec3 rotN = rotateY(N, -scene.skyboxParams.x);
    vec3 rotR = rotateY(R, -scene.skyboxParams.x);

    vec3 envDiffuse;
    vec3 envSpec;
    if (scene.skyboxParams.z > 0.5) {
        envDiffuse = evalSH9(rotN) * max(0.05, scene.skyboxParams.y);
        envSpec    = textureLod(prefilterCube, rotR, roughness * 4.0).rgb * max(0.05, scene.skyboxParams.y);
    } else {
        envDiffuse = sampleProceduralIBL(N, 0.94, sunL);
        envSpec    = sampleProceduralIBL(R, roughness, sunL);
    }
    vec3 splitSumF = envBRDFApprox(F0, roughness, ndv);

    // Shadow-aware sky visibility + multi-bounce warm courtyard / terrain GI
    float skyVis = mix(1.0, clamp(N.y * 0.45 + 0.55, 0.18, 1.0), clamp(scene.giParams.z, 0.0, 1.0));
    float bounceMask = clamp(-N.y * 0.5 + 0.5, 0.0, 1.0);
    float backFill   = clamp(dot(N, -sunL) * 0.5 + 0.5, 0.0, 1.0);
    vec3 bounceCol   = mix(scene.fogColorDensity.rgb, scene.sunColorIntensity.rgb * 0.52, 0.42);
    vec3 bounceGI    = bounceCol * (bounceMask * 0.42 + backFill * 0.18) * max(0.0, scene.giParams.w);

    vec3 F = fresnelSchlickRoughness(ndv, F0, roughness);
    vec3 kD = (vec3(1.0) - F) * (1.0 - metallic);
    float interiorSkyScale = mix(1.0, 0.28, clamp(scene.envStateParams.z, 0.0, 1.0));
    float iblMul = scene.cameraPos.w * mat.aoStrength * max(0.0, scene.params.z) * max(0.0, scene.skyboxParams.w) * interiorSkyScale;
    vec3 ambient = (kD * albedo * (envDiffuse * skyVis + bounceGI) + splitSumF * envSpec) * iblMul;

    if (mat.clearcoatFactor > 1e-4) {
        float ccRough = clamp(mat.clearcoatRoughness, 0.04, 1.0);
        vec3 ccEnv = (scene.skyboxParams.z > 0.5)
            ? textureLod(prefilterCube, rotR, ccRough * 4.0).rgb * max(0.05, scene.skyboxParams.y)
            : sampleProceduralIBL(R, ccRough, sunL);
        vec3 ccF = envBRDFApprox(vec3(0.04), ccRough, ndv);
        ambient += ccEnv * ccF * mat.clearcoatFactor * iblMul * 1.1;
    }

    // 4. Heroic Backlit Silhouette Rim Lighting (separates Wuxia heroes & bosses from temple stone!)
    float rimFresnel = pow(1.0 - ndv, 3.6);
    float sunRimMask = clamp(dot(-V, sunL) * 0.5 + 0.65, 0.25, 1.0);
    vec3 rimCol = mix(scene.skyHorizonColor.rgb, scene.sunColorIntensity.rgb, 0.58) * rimFresnel * mat.rimStrength * sunRimMask * (0.28 + 0.72 * shadow);

    vec3 color = ambient + Lo + rimCol + mat.emissiveFactor.rgb;

    // 4b. Underwater Caustics & Turquoise Absorption on submerged terrain & sunken ruins
    if (scene.envStateParams.y > -500.0 && inWorldPos.y < scene.envStateParams.y) {
        float subDepth = scene.envStateParams.y - inWorldPos.y;
        float t = scene.skyHorizonColor.w;
        float c1 = sin(inWorldPos.x * 1.15 + t * 1.8) * cos(inWorldPos.z * 1.05 - t * 1.4);
        float c2 = sin((inWorldPos.x + inWorldPos.z) * 0.85 - t * 1.5);
        float caustic = pow(clamp(0.5 + 0.5 * (c1 + c2) * 0.5, 0.0, 1.0), 4.0);
        float upFace = max(N.y, 0.0);
        float depthFade = exp(-subDepth * 0.085);
        color += albedo * vec3(0.28, 0.96, 0.92) * caustic * upFace * depthFade * 0.65;
        vec3 uwTint = vec3(0.03, 0.24, 0.30);
        color = mix(color, uwTint, clamp(1.0 - exp(-subDepth * 0.065), 0.0, 0.68));
    }

    // 5. Exponential Height Fog + Golden Mie Sun In-Scattering (Black Myth: Wukong valley mist!)
    if (scene.fogColorDensity.w > 1e-6) {
        vec3 camToFrag = inWorldPos - scene.cameraPos.xyz;
        float dist = length(camToFrag);
        vec3 rayDir = camToFrag / max(dist, 1e-4);

        float baseH = scene.fogHeightParams.x;
        float falloff = max(0.005, scene.fogHeightParams.y);
        float camHeightFactor = exp(-falloff * max(0.0, scene.cameraPos.y - baseH));
        float fragHeightFactor = exp(-falloff * max(0.0, inWorldPos.y - baseH));
        float avgHeightDensity = (camHeightFactor + fragHeightFactor) * 0.5;

        float opticalDepth = dist * scene.fogColorDensity.w * (0.35 + 1.35 * avgHeightDensity);
        float fogFactor = clamp(1.0 - exp(-(opticalDepth * opticalDepth * 0.45 + opticalDepth * 0.55)), 0.0, 0.94);

        float mieCos = max(dot(rayDir, sunL), 0.0);
        float miePhase = pow(mieCos, 6.0) * scene.fogHeightParams.z;
        vec3 inScatterFog = scene.fogColorDensity.rgb + scene.sunColorIntensity.rgb * miePhase * 0.65;
        color = mix(color, inScatterFog, fogFactor);
    }

    outHdrColor = vec4(max(color, vec3(0.0)), 1.0);
}
