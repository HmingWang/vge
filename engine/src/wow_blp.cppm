export module vge:wow_blp;

import std;

export namespace vge {

struct BlpImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba;
};

namespace detail {

inline std::uint16_t readU16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(p[0] | (static_cast<std::uint16_t>(p[1]) << 8));
}

inline std::uint32_t readU32(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0])
         | (static_cast<std::uint32_t>(p[1]) << 8)
         | (static_cast<std::uint32_t>(p[2]) << 16)
         | (static_cast<std::uint32_t>(p[3]) << 24);
}

inline std::array<std::uint8_t, 4> rgb565ToRgba(std::uint16_t c) noexcept {
    const std::uint8_t r5 = static_cast<std::uint8_t>((c >> 11) & 0x1Fu);
    const std::uint8_t g6 = static_cast<std::uint8_t>((c >> 5) & 0x3Fu);
    const std::uint8_t b5 = static_cast<std::uint8_t>(c & 0x1Fu);
    return {
        static_cast<std::uint8_t>((r5 << 3) | (r5 >> 2)),
        static_cast<std::uint8_t>((g6 << 2) | (g6 >> 4)),
        static_cast<std::uint8_t>((b5 << 3) | (b5 >> 2)),
        255u,
    };
}

inline void decodeDxtColorBlock(
    const std::uint8_t* block,
    bool allowTransparentMode,
    std::array<std::array<std::uint8_t, 4>, 16>& outPixels
) noexcept {
    const std::uint16_t c0 = readU16(block);
    const std::uint16_t c1 = readU16(block + 2);
    const std::uint32_t bits = readU32(block + 4);

    std::array<std::array<std::uint8_t, 4>, 4> pal{};
    pal[0] = rgb565ToRgba(c0);
    pal[1] = rgb565ToRgba(c1);

    if (!allowTransparentMode || c0 > c1) {
        for (int i = 0; i < 3; ++i) {
            pal[2][i] = static_cast<std::uint8_t>((2u * pal[0][i] + pal[1][i] + 1u) / 3u);
            pal[3][i] = static_cast<std::uint8_t>((pal[0][i] + 2u * pal[1][i] + 1u) / 3u);
        }
        pal[2][3] = 255u;
        pal[3][3] = 255u;
    } else {
        for (int i = 0; i < 3; ++i) {
            pal[2][i] = static_cast<std::uint8_t>((pal[0][i] + pal[1][i]) / 2u);
            pal[3][i] = 0u;
        }
        pal[2][3] = 255u;
        pal[3][3] = 0u;
    }

    for (std::size_t i = 0; i < 16; ++i) {
        const std::uint32_t code = (bits >> (2u * i)) & 0x3u;
        outPixels[i] = pal[code];
    }
}

inline void decodeDxt3AlphaBlock(
    const std::uint8_t* block,
    std::array<std::array<std::uint8_t, 4>, 16>& outPixels
) noexcept {
    for (std::size_t i = 0; i < 8; ++i) {
        const std::uint8_t byte = block[i];
        const std::uint8_t a0 = static_cast<std::uint8_t>(byte & 0x0Fu);
        const std::uint8_t a1 = static_cast<std::uint8_t>((byte >> 4) & 0x0Fu);
        outPixels[i * 2 + 0][3] = static_cast<std::uint8_t>((a0 << 4) | a0);
        outPixels[i * 2 + 1][3] = static_cast<std::uint8_t>((a1 << 4) | a1);
    }
}

inline void decodeDxt5AlphaBlock(
    const std::uint8_t* block,
    std::array<std::array<std::uint8_t, 4>, 16>& outPixels
) noexcept {
    const std::uint8_t a0 = block[0];
    const std::uint8_t a1 = block[1];
    std::array<std::uint8_t, 8> aTable{};
    aTable[0] = a0;
    aTable[1] = a1;

    if (a0 > a1) {
        for (int i = 1; i <= 6; ++i) {
            aTable[i + 1] = static_cast<std::uint8_t>(((7 - i) * a0 + i * a1 + 3) / 7);
        }
    } else {
        for (int i = 1; i <= 4; ++i) {
            aTable[i + 1] = static_cast<std::uint8_t>(((5 - i) * a0 + i * a1 + 2) / 5);
        }
        aTable[6] = 0u;
        aTable[7] = 255u;
    }

    std::uint64_t idxBits = 0;
    for (int i = 0; i < 6; ++i) {
        idxBits |= static_cast<std::uint64_t>(block[2 + i]) << (8 * i);
    }

    for (std::size_t i = 0; i < 16; ++i) {
        const std::uint32_t code = static_cast<std::uint32_t>((idxBits >> (3u * i)) & 0x7u);
        outPixels[i][3] = aTable[code];
    }
}

} // namespace detail

// Decodes a Blizzard BLP2 binary buffer into uncompressed RGBA8 pixels (mip 0)
inline BlpImage decodeBlp2(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 148) {
        throw std::runtime_error("BLP2 file too small (< 148 bytes)");
    }
    if (bytes[0] != 'B' || bytes[1] != 'L' || bytes[2] != 'P' || bytes[3] != '2') {
        throw std::runtime_error("Invalid BLP2 magic header");
    }

    const std::uint8_t compression   = bytes[8];
    const std::uint8_t alphaDepth    = bytes[9];
    const std::uint8_t alphaEncoding = bytes[10];
    const std::uint32_t width        = detail::readU32(bytes.data() + 12);
    const std::uint32_t height       = detail::readU32(bytes.data() + 16);
    const std::uint32_t mip0Offset   = detail::readU32(bytes.data() + 20);
    const std::uint32_t mip0Size     = detail::readU32(bytes.data() + 84);

    if (width == 0 || height == 0 || mip0Offset >= bytes.size()) {
        throw std::runtime_error("BLP2 has invalid dimensions or mip0 offset");
    }
    const std::size_t availSize = std::min<std::size_t>(mip0Size, bytes.size() - mip0Offset);
    const std::uint8_t* mipData = bytes.data() + mip0Offset;

    BlpImage out;
    out.width = width;
    out.height = height;
    out.rgba.resize(static_cast<std::size_t>(width) * height * 4, 255u);

    if (compression == 1) {
        // Palettized 8-bit indices + optional 1/4/8-bit alpha
        if (bytes.size() < 148 + 1024) {
            throw std::runtime_error("BLP2 palettized file missing 256-entry palette");
        }
        const std::uint8_t* palette = bytes.data() + 148; // 256 x BGRA
        const std::size_t pixelCount = static_cast<std::size_t>(width) * height;
        const std::uint8_t* alphaPtr = mipData + pixelCount;

        for (std::size_t i = 0; i < pixelCount && i < availSize; ++i) {
            const std::uint8_t idx = mipData[i];
            const std::uint8_t* bgra = palette + static_cast<std::size_t>(idx) * 4;
            std::uint8_t a = 255u;
            if (alphaDepth == 8 && (pixelCount + i) < availSize) {
                a = alphaPtr[i];
            } else if (alphaDepth == 4 && (pixelCount + (i / 2)) < availSize) {
                const std::uint8_t nibble = (i & 1u) ? (alphaPtr[i / 2] >> 4) : (alphaPtr[i / 2] & 0x0Fu);
                a = static_cast<std::uint8_t>((nibble << 4) | nibble);
            } else if (alphaDepth == 1 && (pixelCount + (i / 8)) < availSize) {
                a = ((alphaPtr[i / 8] >> (i & 7u)) & 1u) ? 255u : 0u;
            }
            out.rgba[i * 4 + 0] = bgra[2]; // R
            out.rgba[i * 4 + 1] = bgra[1]; // G
            out.rgba[i * 4 + 2] = bgra[0]; // B
            out.rgba[i * 4 + 3] = a;       // A
        }
    } else if (compression == 2) {
        // S3TC / DXTC compressed blocks (4x4)
        const std::uint32_t blocksX = (width + 3u) / 4u;
        const std::uint32_t blocksY = (height + 3u) / 4u;
        const bool isDxt1 = (alphaEncoding == 0);
        const bool isDxt3 = (alphaEncoding == 1);
        const bool isDxt5 = (alphaEncoding == 7);
        const std::size_t blockStride = isDxt1 ? 8u : 16u;

        std::array<std::array<std::uint8_t, 4>, 16> blockPixels{};
        std::size_t offset = 0;

        for (std::uint32_t by = 0; by < blocksY; ++by) {
            for (std::uint32_t bx = 0; bx < blocksX; ++bx) {
                if (offset + blockStride > availSize) break;
                const std::uint8_t* blk = mipData + offset;
                offset += blockStride;

                if (isDxt1) {
                    detail::decodeDxtColorBlock(blk, alphaDepth > 0, blockPixels);
                } else if (isDxt3) {
                    detail::decodeDxtColorBlock(blk + 8, false, blockPixels);
                    detail::decodeDxt3AlphaBlock(blk, blockPixels);
                } else if (isDxt5) {
                    detail::decodeDxtColorBlock(blk + 8, false, blockPixels);
                    detail::decodeDxt5AlphaBlock(blk, blockPixels);
                } else {
                    detail::decodeDxtColorBlock(blk + (blockStride - 8), false, blockPixels);
                }

                for (std::uint32_t py = 0; py < 4; ++py) {
                    const std::uint32_t y = by * 4 + py;
                    if (y >= height) continue;
                    for (std::uint32_t px = 0; px < 4; ++px) {
                        const std::uint32_t x = bx * 4 + px;
                        if (x >= width) continue;
                        const auto& c = blockPixels[py * 4 + px];
                        const std::size_t dst = (static_cast<std::size_t>(y) * width + x) * 4;
                        out.rgba[dst + 0] = c[0];
                        out.rgba[dst + 1] = c[1];
                        out.rgba[dst + 2] = c[2];
                        out.rgba[dst + 3] = c[3];
                    }
                }
            }
        }
    } else if (compression == 3) {
        // Raw uncompressed BGRA8888
        const std::size_t pixelCount = static_cast<std::size_t>(width) * height;
        for (std::size_t i = 0; i < pixelCount && (i * 4 + 3) < availSize; ++i) {
            out.rgba[i * 4 + 0] = mipData[i * 4 + 2];
            out.rgba[i * 4 + 1] = mipData[i * 4 + 1];
            out.rgba[i * 4 + 2] = mipData[i * 4 + 0];
            out.rgba[i * 4 + 3] = mipData[i * 4 + 3];
        }
    } else {
        throw std::runtime_error(std::format("Unsupported BLP2 compression type: {}", compression));
    }

    return out;
}

inline BlpImage loadBlp2File(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        throw std::runtime_error(std::format("Failed to open BLP2 file: {}", path.string()));
    }
    const auto size = static_cast<std::size_t>(file.tellg());
    std::vector<std::uint8_t> buf(size);
    file.seekg(0);
    file.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(size));
    return decodeBlp2(buf);
}

} // namespace vge
