#version 450

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec2 outAoContact;

layout(set = 0, binding = 0) uniform sampler2D ssaoRawTex;
layout(set = 0, binding = 1) uniform sampler2D depthTex;

void main() {
    vec2 texel = 1.0 / vec2(textureSize(ssaoRawTex, 0));
    float centerDepth = texture(depthTex, inUV).r;
    if (centerDepth >= 0.99998) {
        outAoContact = vec2(1.0, 1.0);
        return;
    }

    vec2 sum = vec2(0.0);
    float weightSum = 0.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec2 suv = inUV + vec2(x, y) * texel * 1.30;
            float d = texture(depthTex, suv).r;
            vec2 aoc = texture(ssaoRawTex, suv).rg;
            float relDiff = abs(d - centerDepth) / max(1e-5, 1.0 - centerDepth);
            float w = exp(-relDiff * relDiff * 18.0);
            sum += aoc * w;
            weightSum += w;
        }
    }
    outAoContact = (weightSum > 1e-5) ? (sum / weightSum) : vec2(1.0, 1.0);
}
