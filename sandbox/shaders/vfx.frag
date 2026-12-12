#version 450

layout(location = 0) in vec4 fragColor;
layout(location = 1) in vec2 fragUv;

layout(location = 0) out vec4 outColor;

void main() {
    float mask = 1.0;
    if (fragUv.x >= 1.5) {
        // Radial soft-glow spark billboard (UV in [2..3, 0..1])
        vec2 p = vec2(fragUv.x - 2.0, fragUv.y) * 2.0 - 1.0;
        float r2 = dot(p, p);
        if (r2 > 1.0) discard;
        // Bright hot core + soft HDR halo
        float core = exp(-r2 * 6.5);
        float halo = (1.0 - r2) * (1.0 - r2);
        mask = core * 1.45 + halo * 0.55;
    } else {
        // Weapon ribbon trail: bright razor edge near blade tip (v -> 1.0) + smooth fade toward hilt (v -> 0.0)
        float edgeGlow = pow(clamp(fragUv.y, 0.0, 1.0), 1.6);
        float razorTip = smoothstep(0.78, 0.98, fragUv.y) * 0.85;
        float tailFade = smoothstep(0.0, 0.25, fragUv.x);
        mask = (edgeGlow + razorTip) * tailFade;
    }

    vec3 hdrRgb = fragColor.rgb * mask * fragColor.a;
    outColor = vec4(hdrRgb, clamp(mask * fragColor.a, 0.0, 1.0));
}
