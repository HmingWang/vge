#version 450

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D ldrTex;

layout(push_constant) uniform FxaaPush {
    vec2 texelSize;
    uint enabled;
    float pad;
} pc;

float perceptualLuma(vec3 linearRgb) {
    // Approximate sRGB luma for accurate visual edge detection
    vec3 s = sqrt(max(linearRgb, vec3(0.0)));
    return dot(s, vec3(0.299, 0.587, 0.114));
}

void main() {
    vec3 rgbM = texture(ldrTex, inUV).rgb;
    if (pc.enabled == 0u) {
        outColor = vec4(rgbM, 1.0);
        return;
    }

    vec2 px = pc.texelSize;
    vec3 rgbNW = texture(ldrTex, inUV + vec2(-1.0, -1.0) * px).rgb;
    vec3 rgbNE = texture(ldrTex, inUV + vec2( 1.0, -1.0) * px).rgb;
    vec3 rgbSW = texture(ldrTex, inUV + vec2(-1.0,  1.0) * px).rgb;
    vec3 rgbSE = texture(ldrTex, inUV + vec2( 1.0,  1.0) * px).rgb;

    float lumaM  = perceptualLuma(rgbM);
    float lumaNW = perceptualLuma(rgbNW);
    float lumaNE = perceptualLuma(rgbNE);
    float lumaSW = perceptualLuma(rgbSW);
    float lumaSE = perceptualLuma(rgbSE);

    float lumaMin = min(lumaM, min(min(lumaNW, lumaNE), min(lumaSW, lumaSE)));
    float lumaMax = max(lumaM, max(max(lumaNW, lumaNE), max(lumaSW, lumaSE)));
    float range = lumaMax - lumaMin;

    if (range < max(0.0312, lumaMax * 0.125)) {
        outColor = vec4(rgbM, 1.0);
        return;
    }

    vec2 dir;
    dir.x = -((lumaNW + lumaNE) - (lumaSW + lumaSE));
    dir.y =  ((lumaNW + lumaSW) - (lumaNE + lumaSE));

    float dirReduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * (0.25 * 0.125), 1.0 / 128.0);
    float rcpDirMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);
    dir = clamp(dir * rcpDirMin, vec2(-8.0), vec2(8.0)) * px;

    vec3 rgbA = 0.5 * (
        texture(ldrTex, inUV + dir * (1.0 / 3.0 - 0.5)).rgb +
        texture(ldrTex, inUV + dir * (2.0 / 3.0 - 0.5)).rgb
    );
    vec3 rgbB = rgbA * 0.5 + 0.25 * (
        texture(ldrTex, inUV + dir * -0.5).rgb +
        texture(ldrTex, inUV + dir *  0.5).rgb
    );

    float lumaB = perceptualLuma(rgbB);
    outColor = vec4((lumaB < lumaMin || lumaB > lumaMax) ? rgbA : rgbB, 1.0);
}
