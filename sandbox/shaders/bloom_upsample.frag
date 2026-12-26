#version 450

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D srcTex;

layout(push_constant) uniform BloomUpPush {
    vec2 srcTexelSize;
    float filterRadius;
    float pad;
} pc;

void main() {
    float x = pc.srcTexelSize.x * pc.filterRadius;
    float y = pc.srcTexelSize.y * pc.filterRadius;

    // 9-tap tent filter (accumulated additively onto previous larger mip)
    vec3 a = texture(srcTex, inUV + vec2(-x,  y)).rgb;
    vec3 b = texture(srcTex, inUV + vec2( 0,  y)).rgb;
    vec3 c = texture(srcTex, inUV + vec2( x,  y)).rgb;

    vec3 d = texture(srcTex, inUV + vec2(-x,  0)).rgb;
    vec3 e = texture(srcTex, inUV).rgb;
    vec3 f = texture(srcTex, inUV + vec2( x,  0)).rgb;

    vec3 g = texture(srcTex, inUV + vec2(-x, -y)).rgb;
    vec3 h = texture(srcTex, inUV + vec2( 0, -y)).rgb;
    vec3 i = texture(srcTex, inUV + vec2( x, -y)).rgb;

    vec3 sum = e * 4.0 + (b + d + f + h) * 2.0 + (a + c + g + i);
    outColor = vec4(sum * (1.0 / 16.0), 1.0);
}
