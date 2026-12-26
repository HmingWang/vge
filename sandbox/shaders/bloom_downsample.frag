#version 450

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D srcTex;

layout(push_constant) uniform BloomDownPush {
    vec2 srcTexelSize;
    float threshold;
    float knee;
    uint isFirstMip;
    uint enabled;
    float pad0;
    float pad1;
} pc;

float luminance(vec3 c) {
    return dot(c, vec3(0.2126, 0.7152, 0.0722));
}

float karisWeight(vec3 c) {
    return 1.0 / (1.0 + luminance(c));
}

vec3 applyThreshold(vec3 color) {
    float br = max(color.r, max(color.g, color.b));
    float rq = clamp(br - pc.threshold + pc.knee, 0.0, 2.0 * pc.knee);
    rq = (rq * rq) / max(4.0 * pc.knee, 1e-5);
    float weight = max(rq, br - pc.threshold) / max(br, 1e-5);
    return max(color * clamp(weight, 0.0, 1.0), vec3(0.0));
}

void main() {
    if (pc.enabled == 0u) {
        outColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    // Call of Duty / Unreal 13-tap Dual-Filter Downsample (anti-firefly Karis average on mip 0)
    float x = pc.srcTexelSize.x;
    float y = pc.srcTexelSize.y;

    vec3 a = texture(srcTex, inUV + vec2(-2.0*x,  2.0*y)).rgb;
    vec3 b = texture(srcTex, inUV + vec2( 0.0,    2.0*y)).rgb;
    vec3 c = texture(srcTex, inUV + vec2( 2.0*x,  2.0*y)).rgb;

    vec3 d = texture(srcTex, inUV + vec2(-2.0*x,  0.0)).rgb;
    vec3 e = texture(srcTex, inUV).rgb;
    vec3 f = texture(srcTex, inUV + vec2( 2.0*x,  0.0)).rgb;

    vec3 g = texture(srcTex, inUV + vec2(-2.0*x, -2.0*y)).rgb;
    vec3 h = texture(srcTex, inUV + vec2( 0.0,   -2.0*y)).rgb;
    vec3 i = texture(srcTex, inUV + vec2( 2.0*x, -2.0*y)).rgb;

    vec3 j = texture(srcTex, inUV + vec2(-x,  y)).rgb;
    vec3 k = texture(srcTex, inUV + vec2( x,  y)).rgb;
    vec3 l = texture(srcTex, inUV + vec2(-x, -y)).rgb;
    vec3 m = texture(srcTex, inUV + vec2( x, -y)).rgb;

    vec3 result;
    if (pc.isFirstMip != 0u) {
        vec3 g0 = (a + b + d + e) * 0.25;
        vec3 g1 = (b + c + e + f) * 0.25;
        vec3 g2 = (d + e + g + h) * 0.25;
        vec3 g3 = (e + f + h + i) * 0.25;
        vec3 g4 = (j + k + l + m) * 0.25;

        float w0 = karisWeight(g0) * 0.125;
        float w1 = karisWeight(g1) * 0.125;
        float w2 = karisWeight(g2) * 0.125;
        float w3 = karisWeight(g3) * 0.125;
        float w4 = karisWeight(g4) * 0.500;
        vec3 avg = (g0 * w0 + g1 * w1 + g2 * w2 + g3 * w3 + g4 * w4) / max(w0 + w1 + w2 + w3 + w4, 1e-5);
        // Clamp extreme HDR spikes before threshold for silky bloom
        avg = min(avg, vec3(18.0));
        result = applyThreshold(avg);
    } else {
        result = e * 0.125
               + (a + c + g + i) * 0.03125
               + (b + d + f + h) * 0.0625
               + (j + k + l + m) * 0.125;
    }

    outColor = vec4(max(result, vec3(0.0)), 1.0);
}
