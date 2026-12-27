export module vge:environment;

import std;
import vulkan;
import :math;
import :context;
import :allocator;
import :image;

export namespace vge {

enum class SkyboxPreset : int {
    BlackWindDusk = 0,
    GoldenDawn = 1,
    BloodMoonNight = 2,
    JadeMountainMist = 3,
    CustomHdri = 4,
};

inline constexpr std::uint32_t kPrefilterMipLevels = 5;

struct SkyboxBakeParams {
    SkyboxPreset preset = SkyboxPreset::BlackWindDusk;
    Vec3 sunDir{0.42f, 0.41f, 0.81f};
    Vec3 sunColor{1.0f, 0.82f, 0.56f};
    float sunIntensity = 5.4f;
    Vec3 zenithColor{0.07f, 0.13f, 0.28f};
    Vec3 horizonColor{0.78f, 0.45f, 0.24f};
    Vec3 fogColor{0.42f, 0.33f, 0.28f};
    float cloudCoverage = 0.50f;
    std::uint32_t envSize = 256;
    std::uint32_t prefilterSize = 64;
};

struct SH9Irradiance {
    // Pre-scaled with Lambertian cosine lobe factors (c0=1, c1=2/3, c2=1/4)
    // Evaluating with orthonormal real SH basis returns diffuse irradiance / pi.
    std::array<Vec4, 9> coeffs{};

    Vec3 evaluate(const Vec3& dir) const noexcept {
        const Vec3 n = normalize(dir);
        const float y0 = 0.282095f;
        const float y1 = 0.488603f * n.y;
        const float y2 = 0.488603f * n.z;
        const float y3 = 0.488603f * n.x;
        const float y4 = 1.092548f * n.x * n.y;
        const float y5 = 1.092548f * n.y * n.z;
        const float y6 = 0.315392f * (3.0f * n.z * n.z - 1.0f);
        const float y7 = 1.092548f * n.x * n.z;
        const float y8 = 0.546274f * (n.x * n.x - n.y * n.y);

        auto term = [&](std::size_t i, float y) noexcept -> Vec3 {
            return {coeffs[i].x * y, coeffs[i].y * y, coeffs[i].z * y};
        };
        Vec3 res = term(0, y0) + term(1, y1) + term(2, y2) + term(3, y3)
                 + term(4, y4) + term(5, y5) + term(6, y6) + term(7, y7) + term(8, y8);
        return {std::max(0.0f, res.x), std::max(0.0f, res.y), std::max(0.0f, res.z)};
    }
};

struct SkyboxBakeData {
    std::string name;
    std::uint32_t envSize = 256;
    std::uint32_t prefilterSize = 64;
    std::vector<std::uint16_t> skyboxHalfRGBA;
    std::vector<std::vector<std::uint16_t>> prefilterMipsHalfRGBA;
    SH9Irradiance irradianceSH;
};

// Safe IEEE-754 float32 <-> float16 conversions (clamped to [-65504, 65504], zero NaN/Inf)
inline std::uint16_t floatToHalf(float f) noexcept {
    if (!std::isfinite(f)) {
        return 0;
    }
    f = std::clamp(f, -65504.0f, 65504.0f);
    const std::uint32_t bits = std::bit_cast<std::uint32_t>(f);
    const std::uint32_t sign = (bits >> 16) & 0x8000u;
    std::int32_t exp = static_cast<std::int32_t>((bits >> 23) & 0xFFu) - 127 + 15;
    std::uint32_t mant = bits & 0x7FFFFFu;

    if (exp <= 0) {
        if (exp < -10) return static_cast<std::uint16_t>(sign);
        mant |= 0x800000u;
        const std::uint32_t shift = static_cast<std::uint32_t>(14 - exp);
        return static_cast<std::uint16_t>(sign | (mant >> shift));
    }
    if (exp >= 31) {
        return static_cast<std::uint16_t>(sign | 0x7BFFu);
    }
    return static_cast<std::uint16_t>(sign | (static_cast<std::uint32_t>(exp) << 10) | (mant >> 13));
}

inline float halfToFloat(std::uint16_t h) noexcept {
    const std::uint32_t sign = static_cast<std::uint32_t>(h & 0x8000u) << 16;
    const std::uint32_t exp = (h >> 10) & 0x1Fu;
    std::uint32_t mant = h & 0x03FFu;

    if (exp == 0) {
        if (mant == 0) return std::bit_cast<float>(sign);
        std::uint32_t e = 113;
        while ((mant & 0x0400u) == 0) {
            mant <<= 1;
            --e;
        }
        mant &= 0x03FFu;
        return std::bit_cast<float>(sign | (e << 23) | (mant << 13));
    }
    if (exp == 31) {
        return std::bit_cast<float>(sign | 0x7F7FFFFFu);
    }
    return std::bit_cast<float>(sign | ((exp + 112u) << 23) | (mant << 13));
}

// Standard Vulkan/OpenGL cubemap face direction mapping (+X, -X, +Y, -Y, +Z, -Z) for u,v in [-1, 1]
inline Vec3 cubemapFaceDir(std::uint32_t face, float u, float v) noexcept {
    switch (face) {
        case 0:  return normalize({ 1.0f, -v, -u}); // +X
        case 1:  return normalize({-1.0f, -v,  u}); // -X
        case 2:  return normalize({ u,  1.0f,  v}); // +Y
        case 3:  return normalize({ u, -1.0f, -v}); // -Y
        case 4:  return normalize({ u, -v,  1.0f}); // +Z
        case 5:  return normalize({-u, -v, -1.0f}); // -Z
        default: return {0.0f, 1.0f, 0.0f};
    }
}

namespace env_detail {

inline Vec3 sampleCubemapRGB(std::span<const Vec3> faces, std::uint32_t size, const Vec3& dir) noexcept {
    const float ax = std::abs(dir.x);
    const float ay = std::abs(dir.y);
    const float az = std::abs(dir.z);

    std::uint32_t face = 0;
    float sc = 0.0f, tc = 0.0f, ma = 1.0f;
    if (ax >= ay && ax >= az) {
        ma = std::max(ax, 1e-6f);
        if (dir.x > 0.0f) { face = 0; sc = -dir.z; tc = -dir.y; }
        else              { face = 1; sc =  dir.z; tc = -dir.y; }
    } else if (ay >= ax && ay >= az) {
        ma = std::max(ay, 1e-6f);
        if (dir.y > 0.0f) { face = 2; sc =  dir.x; tc =  dir.z; }
        else              { face = 3; sc =  dir.x; tc = -dir.z; }
    } else {
        ma = std::max(az, 1e-6f);
        if (dir.z > 0.0f) { face = 4; sc =  dir.x; tc = -dir.y; }
        else              { face = 5; sc = -dir.x; tc = -dir.y; }
    }

    const float u = 0.5f * (sc / ma + 1.0f);
    const float v = 0.5f * (tc / ma + 1.0f);
    const float fSize = static_cast<float>(size);
    const float fx = std::clamp(u * fSize - 0.5f, 0.0f, fSize - 1.0f);
    const float fy = std::clamp(v * fSize - 0.5f, 0.0f, fSize - 1.0f);

    const std::uint32_t x0 = static_cast<std::uint32_t>(fx);
    const std::uint32_t y0 = static_cast<std::uint32_t>(fy);
    const std::uint32_t x1 = std::min(size - 1u, x0 + 1u);
    const std::uint32_t y1 = std::min(size - 1u, y0 + 1u);
    const float tx = fx - static_cast<float>(x0);
    const float ty = fy - static_cast<float>(y0);

    const std::size_t base = static_cast<std::size_t>(face) * size * size;
    const Vec3& c00 = faces[base + static_cast<std::size_t>(y0) * size + x0];
    const Vec3& c10 = faces[base + static_cast<std::size_t>(y0) * size + x1];
    const Vec3& c01 = faces[base + static_cast<std::size_t>(y1) * size + x0];
    const Vec3& c11 = faces[base + static_cast<std::size_t>(y1) * size + x1];
    return lerp(lerp(c00, c10, tx), lerp(c01, c11, tx), ty);
}

inline std::vector<std::uint16_t> packRGBToHalfRGBA(std::span<const Vec3> rgb) {
    std::vector<std::uint16_t> out(rgb.size() * 4ull);
    const std::uint16_t one = floatToHalf(1.0f);
    for (std::size_t i = 0; i < rgb.size(); ++i) {
        out[i * 4 + 0] = floatToHalf(std::max(0.0f, rgb[i].x));
        out[i * 4 + 1] = floatToHalf(std::max(0.0f, rgb[i].y));
        out[i * 4 + 2] = floatToHalf(std::max(0.0f, rgb[i].z));
        out[i * 4 + 3] = one;
    }
    return out;
}

inline std::vector<Vec3> downsampleCubemapRGB(
    std::span<const Vec3> src,
    std::uint32_t srcSize,
    std::uint32_t dstSize
) {
    std::vector<Vec3> dst(6ull * dstSize * dstSize);
    if (srcSize == dstSize) {
        std::copy(src.begin(), src.end(), dst.begin());
        return dst;
    }
    const float invDst = 1.0f / static_cast<float>(dstSize);
    for (std::uint32_t face = 0; face < 6; ++face) {
        for (std::uint32_t y = 0; y < dstSize; ++y) {
            const float v = (static_cast<float>(y) + 0.5f) * invDst * 2.0f - 1.0f;
            for (std::uint32_t x = 0; x < dstSize; ++x) {
                const float u = (static_cast<float>(x) + 0.5f) * invDst * 2.0f - 1.0f;
                const float du = invDst * 0.5f;
                const Vec3 s0 = sampleCubemapRGB(src, srcSize, cubemapFaceDir(face, u - du, v - du));
                const Vec3 s1 = sampleCubemapRGB(src, srcSize, cubemapFaceDir(face, u + du, v - du));
                const Vec3 s2 = sampleCubemapRGB(src, srcSize, cubemapFaceDir(face, u - du, v + du));
                const Vec3 s3 = sampleCubemapRGB(src, srcSize, cubemapFaceDir(face, u + du, v + du));
                dst[static_cast<std::size_t>(face) * dstSize * dstSize + y * dstSize + x] = (s0 + s1 + s2 + s3) * 0.25f;
            }
        }
    }
    return dst;
}

inline float radicalInverseVdC(std::uint32_t bits) noexcept {
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return static_cast<float>(bits) * 2.3283064365386963e-10f;
}

inline Vec3 importanceSampleGGX(float xiX, float xiY, const Vec3& N, float roughness) noexcept {
    const float a = roughness * roughness;
    const float phi = 2.0f * kPi * xiX;
    const float cosTheta = std::sqrt((1.0f - xiY) / std::max(1e-6f, 1.0f + (a * a - 1.0f) * xiY));
    const float sinTheta = std::sqrt(std::max(0.0f, 1.0f - cosTheta * cosTheta));

    const Vec3 h{std::cos(phi) * sinTheta, std::sin(phi) * sinTheta, cosTheta};
    const Vec3 up = (std::abs(N.z) < 0.999f) ? Vec3{0.0f, 0.0f, 1.0f} : Vec3{1.0f, 0.0f, 0.0f};
    const Vec3 tangent = normalize(cross(up, N));
    const Vec3 bitangent = cross(N, tangent);
    return normalize(tangent * h.x + bitangent * h.y + N * h.z);
}

inline float hash21(float x, float y) noexcept {
    float px = std::fmod(x * 123.34f, 1.0f); if (px < 0.0f) px += 1.0f;
    float py = std::fmod(y * 456.21f, 1.0f); if (py < 0.0f) py += 1.0f;
    const float d = px * (px + 45.32f) + py * (py + 45.32f);
    px += d; py += d;
    float r = std::fmod(px * py, 1.0f);
    if (r < 0.0f) r += 1.0f;
    return r;
}

inline float smooth01(float e0, float e1, float x) noexcept {
    const float t = std::clamp((x - e0) / std::max(1e-6f, e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

inline float noise2D(float x, float y) noexcept {
    const float ix = std::floor(x);
    const float iy = std::floor(y);
    const float fx = x - ix;
    const float fy = y - iy;
    const float ux = fx * fx * (3.0f - 2.0f * fx);
    const float uy = fy * fy * (3.0f - 2.0f * fy);
    const float a = hash21(ix, iy);
    const float b = hash21(ix + 1.0f, iy);
    const float c = hash21(ix, iy + 1.0f);
    const float d = hash21(ix + 1.0f, iy + 1.0f);
    return (a + (b - a) * ux) + ((c - a) + (a - b - c + d) * ux) * uy;
}

inline float fbm3(float x, float y) noexcept {
    float v = 0.0f;
    float amp = 0.5f;
    for (int i = 0; i < 3; ++i) {
        v += amp * noise2D(x, y);
        const float nx = 0.80f * x - 0.60f * y;
        const float ny = 0.60f * x + 0.80f * y;
        x = nx * 2.03f + 11.3f;
        y = ny * 2.03f + 7.1f;
        amp *= 0.5f;
    }
    return v;
}

// Seamless 360-degree mountain ridge height from azimuth angle (radians)
inline float mountainRidge(float az, float phase, float baseH, float amp, float freq) noexcept {
    const float h = std::sin(az * freq + phase) * 0.42f
                  + std::sin(az * (freq * 2.0f) - phase * 1.7f) * 0.28f
                  + std::sin(az * (freq * 3.0f) + phase * 0.9f) * 0.17f
                  + std::cos(az * (freq * 5.0f) + phase * 2.1f) * 0.09f
                  + std::sin(az * (freq * 7.0f) - phase * 0.5f) * 0.04f;
    const float peak = 0.5f + 0.5f * h;
    return baseH + peak * peak * amp;
}

inline float starField(const Vec3& d) noexcept {
    if (d.y < 0.02f) return 0.0f;
    const float az = std::atan2(d.z, d.x);
    const float el = std::asin(std::clamp(d.y, -1.0f, 1.0f));
    const float gx = az * 42.0f;
    const float gy = el * 42.0f;
    const float ix = std::floor(gx);
    const float iy = std::floor(gy);
    const float fx = gx - ix - 0.5f;
    const float fy = gy - iy - 0.5f;
    const float h = hash21(ix * 1.37f, iy * 2.13f);
    if (h < 0.93f) return 0.0f;
    const float dist2 = fx * fx + fy * fy;
    const float core = std::exp(-dist2 * 52.0f);
    const float brightness = (h - 0.93f) * 14.0f;
    return core * brightness * smooth01(0.02f, 0.25f, d.y);
}

inline std::vector<std::uint16_t> buildPrefilterMip(
    std::span<const Vec3> baseRgb,
    std::uint32_t baseSize,
    std::uint32_t mipSize,
    float roughness
) {
    if (roughness <= 1e-4f && mipSize == baseSize) {
        return packRGBToHalfRGBA(baseRgb);
    }

    constexpr std::uint32_t kSamples = 16;
    std::vector<Vec3> mipRgb(6ull * mipSize * mipSize);
    const float invSize = 1.0f / static_cast<float>(mipSize);
    const float clampRad = 16.0f;

    for (std::uint32_t face = 0; face < 6; ++face) {
        for (std::uint32_t y = 0; y < mipSize; ++y) {
            const float v = (static_cast<float>(y) + 0.5f) * invSize * 2.0f - 1.0f;
            for (std::uint32_t x = 0; x < mipSize; ++x) {
                const float u = (static_cast<float>(x) + 0.5f) * invSize * 2.0f - 1.0f;
                const Vec3 N = cubemapFaceDir(face, u, v);
                Vec3 sum{0.0f, 0.0f, 0.0f};
                float weightSum = 0.0f;

                for (std::uint32_t s = 0; s < kSamples; ++s) {
                    const float xiX = static_cast<float>(s) / static_cast<float>(kSamples);
                    const float xiY = radicalInverseVdC(s);
                    const Vec3 H = importanceSampleGGX(xiX, xiY, N, std::max(0.04f, roughness));
                    const Vec3 L = normalize(H * (2.0f * dot(N, H)) - N);
                    const float ndl = dot(N, L);
                    if (ndl > 0.0f) {
                        Vec3 sample = sampleCubemapRGB(baseRgb, baseSize, L);
                        sample.x = std::min(sample.x, clampRad);
                        sample.y = std::min(sample.y, clampRad);
                        sample.z = std::min(sample.z, clampRad);
                        sum += sample * ndl;
                        weightSum += ndl;
                    }
                }
                mipRgb[static_cast<std::size_t>(face) * mipSize * mipSize + y * mipSize + x] =
                    (weightSum > 1e-5f) ? (sum * (1.0f / weightSum)) : sampleCubemapRGB(baseRgb, baseSize, N);
            }
        }
    }
    return packRGBToHalfRGBA(mipRgb);
}

} // namespace env_detail

inline SH9Irradiance projectCubemapToSH9(std::span<const Vec3> faceRgb, std::uint32_t faceSize) noexcept {
    SH9Irradiance sh{};
    if (faceSize == 0 || faceRgb.size() < 6ull * faceSize * faceSize) return sh;

    std::array<Vec3, 9> acc{};
    const float invN = 1.0f / static_cast<float>(faceSize);
    const float areaScale = 4.0f * invN * invN;

    for (std::uint32_t face = 0; face < 6; ++face) {
        const std::size_t faceBase = static_cast<std::size_t>(face) * faceSize * faceSize;
        for (std::uint32_t y = 0; y < faceSize; ++y) {
            const float v = (static_cast<float>(y) + 0.5f) * invN * 2.0f - 1.0f;
            for (std::uint32_t x = 0; x < faceSize; ++x) {
                const float u = (static_cast<float>(x) + 0.5f) * invN * 2.0f - 1.0f;
                const float tmp = 1.0f + u * u + v * v;
                const float dw = areaScale / (tmp * std::sqrt(tmp));
                const Vec3 d = cubemapFaceDir(face, u, v);
                const Vec3 c = faceRgb[faceBase + static_cast<std::size_t>(y) * faceSize + x] * dw;

                acc[0] += c * 0.282095f;
                acc[1] += c * (0.488603f * d.y);
                acc[2] += c * (0.488603f * d.z);
                acc[3] += c * (0.488603f * d.x);
                acc[4] += c * (1.092548f * d.x * d.y);
                acc[5] += c * (1.092548f * d.y * d.z);
                acc[6] += c * (0.315392f * (3.0f * d.z * d.z - 1.0f));
                acc[7] += c * (1.092548f * d.x * d.z);
                acc[8] += c * (0.546274f * (d.x * d.x - d.y * d.y));
            }
        }
    }

    // Apply Lambertian cosine-lobe convolution divided by pi (uniform white sky -> (1, 1, 1))
    constexpr float kBandScale[9]{
        1.0f,
        2.0f / 3.0f, 2.0f / 3.0f, 2.0f / 3.0f,
        0.25f, 0.25f, 0.25f, 0.25f, 0.25f,
    };
    for (std::size_t i = 0; i < 9; ++i) {
        sh.coeffs[i] = {acc[i].x * kBandScale[i], acc[i].y * kBandScale[i], acc[i].z * kBandScale[i], 0.0f};
    }
    return sh;
}

inline SkyboxBakeData finishSkyboxBake(
    std::string name,
    std::vector<Vec3> envRgb,
    std::uint32_t envSize,
    std::uint32_t prefilterSize
) {
    SkyboxBakeData data;
    data.name = std::move(name);
    data.envSize = envSize;
    data.prefilterSize = prefilterSize;
    data.skyboxHalfRGBA = env_detail::packRGBToHalfRGBA(envRgb);

    const std::vector<Vec3> base64 = env_detail::downsampleCubemapRGB(envRgb, envSize, prefilterSize);
    data.irradianceSH = projectCubemapToSH9(base64, prefilterSize);

    data.prefilterMipsHalfRGBA.reserve(kPrefilterMipLevels);
    for (std::uint32_t mip = 0; mip < kPrefilterMipLevels; ++mip) {
        const std::uint32_t mipSize = std::max(1u, prefilterSize >> mip);
        const float roughness = static_cast<float>(mip) / static_cast<float>(kPrefilterMipLevels - 1);
        data.prefilterMipsHalfRGBA.push_back(env_detail::buildPrefilterMip(base64, prefilterSize, mipSize, roughness));
    }
    return data;
}

inline SkyboxBakeData bakeProceduralSkybox(const SkyboxBakeParams& params) {
    const std::uint32_t size = std::max(16u, params.envSize);
    const std::uint32_t pSize = std::max(8u, params.prefilterSize);
    const Vec3 sunDir = normalize(params.sunDir);

    std::string name = "Black Wind Dusk (晚霞群峰)";
    Vec3 zenith = params.zenithColor;
    Vec3 horizon = params.horizonColor;
    Vec3 fog = params.fogColor;
    Vec3 sunCol = params.sunColor;
    float sunInt = params.sunIntensity;
    float cloudCov = params.cloudCoverage;
    Vec3 peakColFar{0.16f, 0.14f, 0.22f};
    Vec3 peakColMid{0.11f, 0.09f, 0.15f};
    Vec3 peakColNear{0.06f, 0.05f, 0.08f};
    Vec3 groundBounce{0.14f, 0.10f, 0.08f};
    float starStrength = 0.0f;
    bool isBloodMoon = false;

    switch (params.preset) {
        case SkyboxPreset::BlackWindDusk:
            name = "Black Wind Dusk (晚霞群峰)";
            zenith = {0.06f, 0.12f, 0.27f};
            horizon = {0.82f, 0.43f, 0.22f};
            fog = {0.42f, 0.30f, 0.24f};
            sunCol = {1.0f, 0.78f, 0.48f};
            sunInt = 4.6f;
            peakColFar = {0.24f, 0.17f, 0.24f};
            peakColMid = {0.13f, 0.09f, 0.14f};
            peakColNear = {0.06f, 0.045f, 0.07f};
            groundBounce = {0.18f, 0.12f, 0.09f};
            starStrength = 0.45f;
            break;
        case SkyboxPreset::GoldenDawn:
            name = "Golden Dawn (云海破晓)";
            zenith = {0.14f, 0.33f, 0.68f};
            horizon = {0.96f, 0.74f, 0.54f};
            fog = {0.66f, 0.64f, 0.70f};
            sunCol = {1.0f, 0.92f, 0.74f};
            sunInt = 4.8f;
            peakColFar = {0.34f, 0.42f, 0.54f};
            peakColMid = {0.18f, 0.24f, 0.32f};
            peakColNear = {0.09f, 0.12f, 0.17f};
            groundBounce = {0.24f, 0.22f, 0.20f};
            starStrength = 0.0f;
            break;
        case SkyboxPreset::BloodMoonNight:
            name = "Blood Moon Night (血月星空)";
            zenith = {0.015f, 0.018f, 0.048f};
            horizon = {0.38f, 0.06f, 0.08f};
            fog = {0.16f, 0.045f, 0.06f};
            sunCol = {1.0f, 0.22f, 0.16f};
            sunInt = 3.8f;
            peakColFar = {0.14f, 0.04f, 0.07f};
            peakColMid = {0.065f, 0.025f, 0.04f};
            peakColNear = {0.025f, 0.012f, 0.022f};
            groundBounce = {0.07f, 0.025f, 0.03f};
            starStrength = 2.4f;
            isBloodMoon = true;
            break;
        case SkyboxPreset::JadeMountainMist:
        default:
            name = "Jade Mountain Mist (水墨青岚)";
            zenith = {0.08f, 0.22f, 0.28f};
            horizon = {0.48f, 0.68f, 0.64f};
            fog = {0.38f, 0.52f, 0.50f};
            sunCol = {0.86f, 0.98f, 0.94f};
            sunInt = 3.6f;
            peakColFar = {0.26f, 0.42f, 0.42f};
            peakColMid = {0.13f, 0.25f, 0.26f};
            peakColNear = {0.06f, 0.13f, 0.14f};
            groundBounce = {0.14f, 0.20f, 0.18f};
            starStrength = 0.0f;
            break;
    }

    std::vector<Vec3> envRgb(6ull * size * size);
    const float invSize = 1.0f / static_cast<float>(size);

    for (std::uint32_t face = 0; face < 6; ++face) {
        const std::size_t faceBase = static_cast<std::size_t>(face) * size * size;
        for (std::uint32_t y = 0; y < size; ++y) {
            const float v = (static_cast<float>(y) + 0.5f) * invSize * 2.0f - 1.0f;
            for (std::uint32_t x = 0; x < size; ++x) {
                const float u = (static_cast<float>(x) + 0.5f) * invSize * 2.0f - 1.0f;
                const Vec3 d = cubemapFaceDir(face, u, v);
                const float az = std::atan2(d.z, d.x);

                // 1. Atmospheric gradient + ground hemisphere
                const float up = std::clamp(d.y, 0.0f, 1.0f);
                const float invUp = 1.0f - up;
                const float hBlend = invUp * invUp * invUp;
                Vec3 col = lerp(zenith, horizon, hBlend);
                if (d.y < 0.0f) {
                    col = lerp(horizon * 0.72f, groundBounce, env_detail::smooth01(0.0f, -0.35f, d.y));
                }

                // 2. Solar / Lunar disc & Mie scattering halo
                const float sunCos = std::max(0.0f, dot(d, sunDir));
                const float sc2 = sunCos * sunCos;
                const float sc4 = sc2 * sc2;
                const float sc8 = sc4 * sc4;
                const float wideHalo = sc4 * sc2 * 0.38f;
                const float tightHalo = sc8 * sc8 * sc8 * sc8 * 1.1f;

                if (isBloodMoon) {
                    // Large detailed Crimson Blood Moon with maria craters
                    const float moonMask = env_detail::smooth01(0.992f, 0.994f, sunCos);
                    if (moonMask > 0.001f) {
                        const float crater = env_detail::fbm3(d.x * 26.0f + d.y * 12.0f, d.z * 26.0f - d.y * 14.0f);
                        const float maria = 0.52f + 0.68f * env_detail::smooth01(0.32f, 0.72f, crater);
                        const Vec3 moonCol = sunCol * (sunInt * 1.8f * maria);
                        col = lerp(col, moonCol, moonMask);
                    }
                    col += sunCol * (wideHalo * 0.45f + sc8 * sc8 * 0.65f);
                } else {
                    const float sunDisc = env_detail::smooth01(0.9985f, 0.9994f, sunCos) * (sunInt * 2.2f);
                    col += sunCol * (wideHalo * 0.65f + tightHalo * 0.9f + sunDisc);
                }

                // 3. Stars & faint Milky Way band (vivid at night, subtle at high twilight zenith)
                if (starStrength > 0.01f && d.y > 0.03f) {
                    const float stars = env_detail::starField(d) * starStrength;
                    const float milky = std::exp(-std::pow((d.x * 0.6f - d.z * 0.8f + d.y * 0.35f) * 3.8f, 2.0f));
                    const float milkyN = env_detail::fbm3(d.x * 6.0f, d.z * 6.0f);
                    const float zenithFade = env_detail::smooth01(0.08f, 0.48f, d.y);
                    const Vec3 milkyCol = isBloodMoon ? Vec3{0.11f, 0.08f, 0.18f} : Vec3{0.05f, 0.07f, 0.14f};
                    col += Vec3{0.92f, 0.94f, 1.0f} * stars + milkyCol * (milky * milkyN * zenithFade * starStrength * 0.35f);
                }

                // 4. Baked high-altitude sunset/moonlit cloud layer
                if (d.y > 0.03f && cloudCov > 0.02f) {
                    const float denom = d.y + 0.18f;
                    const float cu = d.x / denom;
                    const float cv = d.z / denom;
                    const float n1 = env_detail::fbm3(cu * 0.85f + 2.3f, cv * 0.85f - 1.1f);
                    const float n2 = env_detail::fbm3(cu * 1.95f - 4.7f, cv * 1.95f + 3.4f);
                    const float dens = env_detail::smooth01(1.0f - cloudCov * 1.05f, 1.0f - cloudCov * 0.25f, n1 * 0.68f + n2 * 0.32f);
                    const float sunLit = env_detail::smooth01(0.25f, 0.82f, n1) * 0.65f + 0.35f;
                    const float silver = sc8 * (1.0f - dens * 0.45f) * 0.85f;
                    const Vec3 cShadow = lerp(zenith * 0.48f, fog * 0.72f, 0.5f);
                    const Vec3 cBright = lerp(horizon, sunCol * (sunInt * 0.32f), 0.55f) + sunCol * silver * 0.45f;
                    const Vec3 cCol = lerp(cShadow, cBright, sunLit);
                    col = lerp(col, cCol, dens * env_detail::smooth01(0.03f, 0.24f, d.y) * 0.78f);
                }

                // 5. Three-layer 360-degree Wuxia mountain range silhouettes with aerial perspective
                const float rFar  = env_detail::mountainRidge(az, 0.4f,  0.03f, 0.16f, 3.0f);
                const float rMid  = env_detail::mountainRidge(az, 2.1f, -0.01f, 0.12f, 4.0f);
                const float rNear = env_detail::mountainRidge(az, 4.3f, -0.04f, 0.085f, 5.0f);

                if (d.y < rFar) {
                    const float mist = env_detail::smooth01(rFar - 0.09f, rFar, d.y);
                    const Vec3 ridgeCol = lerp(peakColFar, lerp(fog, sunCol * 0.35f, sc4 * 0.4f), mist * 0.55f);
                    col = lerp(col, ridgeCol, env_detail::smooth01(rFar + 0.004f, rFar - 0.004f, d.y));
                }
                if (d.y < rMid) {
                    const float mist = env_detail::smooth01(rMid - 0.06f, rMid, d.y);
                    const Vec3 ridgeCol = lerp(peakColMid, fog * 0.78f, mist * 0.42f);
                    col = lerp(col, ridgeCol, env_detail::smooth01(rMid + 0.003f, rMid - 0.003f, d.y));
                }
                if (d.y < rNear) {
                    const float mist = env_detail::smooth01(rNear - 0.04f, rNear, d.y);
                    const Vec3 ridgeCol = lerp(peakColNear, fog * 0.48f, mist * 0.30f);
                    col = lerp(col, ridgeCol, env_detail::smooth01(rNear + 0.002f, rNear - 0.002f, d.y));
                }

                // 6. Soft horizon valley mist veil
                const float haze = std::pow(1.0f - std::min(1.0f, std::abs(d.y)), 10.0f);
                col = lerp(col, fog, haze * 0.52f);

                envRgb[faceBase + static_cast<std::size_t>(y) * size + x] = {
                    std::max(0.0f, col.x),
                    std::max(0.0f, col.y),
                    std::max(0.0f, col.z),
                };
            }
        }
    }

    return finishSkyboxBake(std::move(name), std::move(envRgb), size, pSize);
}

// Loads an equirectangular .hdr / .png / .jpg / .tga HDRI into a Vulkan-ready cubemap + SH9 + prefilter mips
SkyboxBakeData bakeSkyboxFromEquirectangularFile(
    const std::filesystem::path& path,
    std::uint32_t envSize = 256,
    std::uint32_t prefilterSize = 64
);

struct EnvironmentMap {
    Image skyboxCube;
    Image prefilterCube;
    SH9Irradiance irradianceSH{};
    std::string name;

    static EnvironmentMap upload(const Allocator& allocator, const SkyboxBakeData& data) {
        EnvironmentMap env;
        env.name = data.name;
        env.irradianceSH = data.irradianceSH;
        const std::array<std::vector<std::uint16_t>, 1> skyMips{data.skyboxHalfRGBA};
        env.skyboxCube = Image::createCubemapRGBA16F(allocator, data.envSize, skyMips);
        env.prefilterCube = Image::createCubemapRGBA16F(allocator, data.prefilterSize, data.prefilterMipsHalfRGBA);
        return env;
    }
};

} // namespace vge
