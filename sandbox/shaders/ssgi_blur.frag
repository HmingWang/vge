#version 450

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outSsgi;

layout(set = 0, binding = 0) uniform sampler2D ssgiRawTex;
layout(set = 0, binding = 1) uniform sampler2D depthTex;

void main() {
    float centerD = texture(depthTex, inUV).r;
    if (centerD >= 0.99998) {
        outSsgi = vec4(0.0);
        return;
    }

    vec2 texel = 1.0 / vec2(textureSize(ssgiRawTex, 0));
    vec4 sum = vec4(0.0);
    float totalW = 0.0;

    for (int y = -2; y <= 2; ++y) {
        for (int x = -2; x <= 2; ++x) {
            vec2 suv = clamp(inUV + vec2(float(x), float(y)) * texel * 1.5, vec2(0.001), vec2(0.999));
            float d = texture(depthTex, suv).r;
            float spatialW = exp(-float(x * x + y * y) * 0.22);
            float relDiff = abs(d - centerD) / max(1e-5, 1.0 - centerD);
            float depthW = exp(-relDiff * 6.5);
            float w = spatialW * depthW;
            sum += texture(ssgiRawTex, suv) * w;
            totalW += w;
        }
    }

    outSsgi = (totalW > 1e-5) ? (sum / totalW) : texture(ssgiRawTex, inUV);
}
