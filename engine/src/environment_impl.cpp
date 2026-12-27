module;

#include <stb_image.h>

module vge;

import std;
import :math;
import :environment;

namespace vge {

SkyboxBakeData bakeSkyboxFromEquirectangularFile(
    const std::filesystem::path& path,
    std::uint32_t envSize,
    std::uint32_t prefilterSize
) {
    if (!std::filesystem::exists(path)) {
        throw std::runtime_error(std::format("HDRI skybox file not found: {}", path.string()));
    }

    int w = 0, h = 0, comp = 0;
    float* pixels = stbi_loadf(path.string().c_str(), &w, &h, &comp, 3);
    if (!pixels || w <= 0 || h <= 0) {
        const char* reason = stbi_failure_reason();
        throw std::runtime_error(std::format("Failed to load HDRI '{}': {}", path.string(), reason ? reason : "unknown"));
    }

    auto sampleEquirect = [&](const Vec3& dir) noexcept -> Vec3 {
        const float u = std::atan2(dir.z, dir.x) / (2.0f * kPi) + 0.5f;
        const float v = std::acos(std::clamp(dir.y, -1.0f, 1.0f)) / kPi;

        float fx = u * static_cast<float>(w) - 0.5f;
        float fy = std::clamp(v * static_cast<float>(h) - 0.5f, 0.0f, static_cast<float>(h - 1));
        int x0 = static_cast<int>(std::floor(fx));
        int y0 = static_cast<int>(std::floor(fy));
        const float tx = fx - static_cast<float>(x0);
        const float ty = fy - static_cast<float>(y0);

        x0 = ((x0 % w) + w) % w;
        const int x1 = (x0 + 1) % w;
        const int y1 = std::min(h - 1, y0 + 1);

        auto fetch = [&](int x, int y) noexcept -> Vec3 {
            const std::size_t idx = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 3ull;
            float r = pixels[idx + 0];
            float g = pixels[idx + 1];
            float b = pixels[idx + 2];
            if (!std::isfinite(r)) r = 0.0f;
            if (!std::isfinite(g)) g = 0.0f;
            if (!std::isfinite(b)) b = 0.0f;
            return {std::clamp(r, 0.0f, 48.0f), std::clamp(g, 0.0f, 48.0f), std::clamp(b, 0.0f, 48.0f)};
        };

        const Vec3 c00 = fetch(x0, y0);
        const Vec3 c10 = fetch(x1, y0);
        const Vec3 c01 = fetch(x0, y1);
        const Vec3 c11 = fetch(x1, y1);
        return lerp(lerp(c00, c10, tx), lerp(c01, c11, tx), ty);
    };

    const std::uint32_t size = std::max(16u, envSize);
    const std::uint32_t pSize = std::max(8u, prefilterSize);
    std::vector<Vec3> envRgb(6ull * size * size);
    const float invSize = 1.0f / static_cast<float>(size);

    for (std::uint32_t face = 0; face < 6; ++face) {
        const std::size_t faceBase = static_cast<std::size_t>(face) * size * size;
        for (std::uint32_t y = 0; y < size; ++y) {
            const float v = (static_cast<float>(y) + 0.5f) * invSize * 2.0f - 1.0f;
            for (std::uint32_t x = 0; x < size; ++x) {
                const float u = (static_cast<float>(x) + 0.5f) * invSize * 2.0f - 1.0f;
                envRgb[faceBase + static_cast<std::size_t>(y) * size + x] = sampleEquirect(cubemapFaceDir(face, u, v));
            }
        }
    }

    stbi_image_free(pixels);
    return finishSkyboxBake(std::format("HDRI: {}", path.filename().string()), std::move(envRgb), size, pSize);
}

} // namespace vge
