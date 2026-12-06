#version 450

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D hdrColorTex;

layout(push_constant) uniform ToneMapPush {
    float exposure;
    uint enableToneMapping;
    uint enableVignette;
    float pad;
} pc;

// Narkowicz ACES Filmic Tone Mapping curve
vec3 acesFilm(vec3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

void main() {
    vec3 hdr = texture(hdrColorTex, inUV).rgb * pc.exposure;
    vec3 color = (pc.enableToneMapping != 0u) ? acesFilm(hdr) : clamp(hdr, 0.0, 1.0);

    if (pc.enableVignette != 0u) {
        vec2 centered = inUV * 2.0 - 1.0;
        float vig = 1.0 - dot(centered, centered) * 0.18;
        color *= clamp(vig, 0.45, 1.0);
    }

    // Swapchain is BGRA8_SRGB, so hardware automatically applies linear -> sRGB encoding
    outColor = vec4(color, 1.0);
}
