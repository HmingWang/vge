#version 450

const float PI = 3.14159265359;

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inTangent;
layout(location = 4) in vec4 inShadowCoord;

struct PointLight {
    vec4 positionRange;   // xyz = pos, w = range
    vec4 colorIntensity;  // rgb = color, w = intensity
};

layout(set = 0, binding = 0) uniform SceneUBO {
    mat4 view;
    mat4 proj;
    mat4 lightSpaceMatrix;
    vec4 cameraPos;         // xyz = camPos, w = ambientStrength
    vec4 sunDirection;      // xyz = dir towards sun, w = shadowBias
    vec4 sunColorIntensity; // rgb = color, w = intensity
    vec4 params;            // x = pointLightCount, y = enableShadows
    vec4 fogColorDensity;   // rgb = fogColor, w = fogDensity
    PointLight pointLights[8];
} scene;

layout(set = 0, binding = 1) uniform sampler2D shadowMap;

layout(set = 1, binding = 0) uniform MaterialUBO {
    vec4 baseColorFactor;
    vec4 emissiveFactor;
    float metallicFactor;
    float roughnessFactor;
    float normalScale;
    float aoStrength;
} mat;

layout(set = 1, binding = 1) uniform sampler2D albedoTex;
layout(set = 1, binding = 2) uniform sampler2D normalTex;
layout(set = 1, binding = 3) uniform sampler2D metallicRoughnessTex;

layout(location = 0) out vec4 outHdrColor;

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
    float NdotV = max(dot(N, V), 0.0);
    float NdotL = max(dot(N, L), 0.0);
    return geometrySchlickGGX(NdotV, roughness) * geometrySchlickGGX(NdotL, roughness);
}

vec3 fresnelSchlick(float cosTheta, vec3 F0) {
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

vec3 fresnelSchlickRoughness(float cosTheta, vec3 F0, float roughness) {
    return F0 + (max(vec3(1.0 - roughness), F0) - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

vec3 evaluateLight(vec3 N, vec3 V, vec3 L, vec3 radiance, vec3 albedo, float metallic, float roughness, vec3 F0) {
    float NdotL = max(dot(N, L), 0.0);
    if (NdotL <= 0.0) return vec3(0.0);

    vec3 H = normalize(V + L);
    float D = distributionGGX(N, H, roughness);
    float G = geometrySmith(N, V, L, roughness);
    vec3 F = fresnelSchlick(max(dot(H, V), 0.0), F0);

    vec3 numerator = D * G * F;
    float denom = max(4.0 * max(dot(N, V), 0.0) * NdotL, 1e-5);
    vec3 specular = numerator / denom;

    vec3 kS = F;
    vec3 kD = (vec3(1.0) - kS) * (1.0 - metallic);

    return (kD * albedo / PI + specular) * radiance * NdotL;
}

float computeShadowFactor(vec4 shadowCoord, vec3 N, vec3 L) {
    if (scene.params.y < 0.5) return 1.0;

    vec3 proj = shadowCoord.xyz / shadowCoord.w;
    vec2 uv = proj.xy * 0.5 + 0.5;
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0 || proj.z < 0.0 || proj.z > 1.0) {
        return 1.0;
    }

    float bias = max(scene.sunDirection.w * (1.0 - max(dot(N, L), 0.0)), scene.sunDirection.w * 0.35);
    vec2 texelSize = 1.0 / vec2(textureSize(shadowMap, 0));

    // 3x3 PCF soft shadow filter
    float lit = 0.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            float closestDepth = texture(shadowMap, uv + vec2(x, y) * texelSize).r;
            lit += (proj.z - bias <= closestDepth) ? 1.0 : 0.0;
        }
    }
    return lit / 9.0;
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
    if (!gl_FrontFacing) {
        N = -N;
    }

    vec3 tOrtho = inTangent.xyz - dot(inTangent.xyz, N) * N;
    float tLen2 = dot(tOrtho, tOrtho);
    if (tLen2 > 1e-6 && mat.normalScale > 1e-4) {
        vec3 T = tOrtho * inversesqrt(tLen2);
        vec3 B = cross(N, T) * (inTangent.w >= 0.0 ? 1.0 : -1.0);
        vec3 mapN = texture(normalTex, inUV).xyz * 2.0 - 1.0;
        mapN.xy *= mat.normalScale;
        vec3 mapped = mat3(T, B, N) * mapN;
        float mLen2 = dot(mapped, mapped);
        if (mLen2 > 1e-6) {
            N = mapped * inversesqrt(mLen2);
        }
    }

    vec3 V = normalize(scene.cameraPos.xyz - inWorldPos);
    vec3 F0 = mix(vec3(0.04), albedo, metallic);

    vec3 Lo = vec3(0.0);

    // 1. Directional Sun Light + PCF Shadow
    vec3 sunL = normalize(scene.sunDirection.xyz);
    vec3 sunRadiance = scene.sunColorIntensity.rgb * scene.sunColorIntensity.w;
    float shadow = computeShadowFactor(inShadowCoord, N, sunL);
    Lo += evaluateLight(N, V, sunL, sunRadiance, albedo, metallic, roughness, F0) * shadow;

    // 2. Dynamic Point Lights
    int lightCount = int(scene.params.x + 0.5);
    for (int i = 0; i < lightCount; ++i) {
        vec3 toLight = scene.pointLights[i].positionRange.xyz - inWorldPos;
        float dist = length(toLight);
        float range = max(scene.pointLights[i].positionRange.w, 0.001);
        if (dist < range) {
            vec3 L = toLight / max(dist, 1e-4);
            float ratio = clamp(1.0 - pow(dist / range, 4.0), 0.0, 1.0);
            float atten = (ratio * ratio) / (dist * dist + 0.25);
            vec3 radiance = scene.pointLights[i].colorIntensity.rgb * scene.pointLights[i].colorIntensity.w * atten;
            Lo += evaluateLight(N, V, L, radiance, albedo, metallic, roughness, F0);
        }
    }

    // 3. Hemisphere Sky/Ground IBL Ambient Approximation
    vec3 skyColor = vec3(0.32, 0.45, 0.68);
    vec3 groundColor = vec3(0.14, 0.12, 0.10);
    vec3 R = reflect(-V, N);
    vec3 envDiffuse = mix(groundColor, skyColor, N.y * 0.5 + 0.5);
    vec3 envSpecular = mix(groundColor * 0.6, skyColor * 1.4, R.y * 0.5 + 0.5) * (1.0 - roughness * 0.75);

    vec3 F = fresnelSchlickRoughness(max(dot(N, V), 0.0), F0, roughness);
    vec3 kD = (vec3(1.0) - F) * (1.0 - metallic);
    vec3 ambient = (kD * albedo * envDiffuse + F * envSpecular) * scene.cameraPos.w * mat.aoStrength;

    vec3 color = ambient + Lo + mat.emissiveFactor.rgb;

    // Exponential-squared atmospheric distance fog for large outdoor WoW worlds
    if (scene.fogColorDensity.w > 1e-6) {
        float dist = length(scene.cameraPos.xyz - inWorldPos);
        float f = dist * scene.fogColorDensity.w;
        float fogFactor = clamp(1.0 - exp(-(f * f)), 0.0, 0.92);
        color = mix(color, scene.fogColorDensity.rgb, fogFactor);
    }

    outHdrColor = vec4(color, 1.0);
}
