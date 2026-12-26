export module vge:math;

import std;

export namespace vge {

constexpr float kPi = 3.14159265358979323846f;

constexpr float radians(float degrees) noexcept {
    return degrees * (kPi / 180.0f);
}

constexpr float degrees(float rad) noexcept {
    return rad * (180.0f / kPi);
}

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;

    constexpr Vec2() = default;
    constexpr Vec2(float x_, float y_) : x(x_), y(y_) {}

    constexpr Vec2 operator+(const Vec2& rhs) const noexcept { return {x + rhs.x, y + rhs.y}; }
    constexpr Vec2 operator-(const Vec2& rhs) const noexcept { return {x - rhs.x, y - rhs.y}; }
    constexpr Vec2 operator*(float s) const noexcept { return {x * s, y * s}; }
};

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    constexpr Vec3() = default;
    constexpr Vec3(float v) : x(v), y(v), z(v) {}
    constexpr Vec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}

    constexpr Vec3 operator+(const Vec3& rhs) const noexcept { return {x + rhs.x, y + rhs.y, z + rhs.z}; }
    constexpr Vec3 operator-(const Vec3& rhs) const noexcept { return {x - rhs.x, y - rhs.y, z - rhs.z}; }
    constexpr Vec3 operator-() const noexcept { return {-x, -y, -z}; }
    constexpr Vec3 operator*(float s) const noexcept { return {x * s, y * s, z * s}; }
    constexpr Vec3 operator*(const Vec3& rhs) const noexcept { return {x * rhs.x, y * rhs.y, z * rhs.z}; }
    constexpr Vec3& operator+=(const Vec3& rhs) noexcept { x += rhs.x; y += rhs.y; z += rhs.z; return *this; }
    constexpr Vec3& operator-=(const Vec3& rhs) noexcept { x -= rhs.x; y -= rhs.y; z -= rhs.z; return *this; }
};

struct Vec4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;

    constexpr Vec4() = default;
    constexpr Vec4(float x_, float y_, float z_, float w_) : x(x_), y(y_), z(z_), w(w_) {}
    constexpr Vec4(const Vec3& v, float w_) : x(v.x), y(v.y), z(v.z), w(w_) {}
};

struct Quat {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 1.0f;

    constexpr Quat() = default;
    constexpr Quat(float x_, float y_, float z_, float w_) : x(x_), y(y_), z(z_), w(w_) {}

    static constexpr Quat identity() noexcept { return {0.0f, 0.0f, 0.0f, 1.0f}; }

    static Quat fromAxisAngle(const Vec3& axis, float angleRad) noexcept {
        const float half = angleRad * 0.5f;
        const float s = std::sin(half);
        const float len = std::sqrt(axis.x * axis.x + axis.y * axis.y + axis.z * axis.z);
        if (len <= 1e-6f) return identity();
        const float inv = s / len;
        return {axis.x * inv, axis.y * inv, axis.z * inv, std::cos(half)};
    }

    static Quat normalize(const Quat& q) noexcept {
        const float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
        if (len <= 1e-6f) return identity();
        const float inv = 1.0f / len;
        return {q.x * inv, q.y * inv, q.z * inv, q.w * inv};
    }

    static Quat slerp(const Quat& a, const Quat& bIn, float t) noexcept {
        Quat b = bIn;
        float cosTheta = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
        if (cosTheta < 0.0f) {
            cosTheta = -cosTheta;
            b = {-b.x, -b.y, -b.z, -b.w};
        }
        if (cosTheta > 0.9995f) {
            return normalize({
                a.x + (b.x - a.x) * t,
                a.y + (b.y - a.y) * t,
                a.z + (b.z - a.z) * t,
                a.w + (b.w - a.w) * t,
            });
        }
        const float theta = std::acos(std::clamp(cosTheta, -1.0f, 1.0f));
        const float sinTheta = std::sin(theta);
        const float wa = std::sin((1.0f - t) * theta) / sinTheta;
        const float wb = std::sin(t * theta) / sinTheta;
        return normalize({
            a.x * wa + b.x * wb,
            a.y * wa + b.y * wb,
            a.z * wa + b.z * wb,
            a.w * wa + b.w * wb,
        });
    }
};

struct AABB {
    Vec3 min{ 1e30f,  1e30f,  1e30f};
    Vec3 max{-1e30f, -1e30f, -1e30f};

    void expand(const Vec3& p) noexcept {
        min.x = std::min(min.x, p.x);
        min.y = std::min(min.y, p.y);
        min.z = std::min(min.z, p.z);
        max.x = std::max(max.x, p.x);
        max.y = std::max(max.y, p.y);
        max.z = std::max(max.z, p.z);
    }

    Vec3 center() const noexcept { return (min + max) * 0.5f; }
    Vec3 extents() const noexcept { return (max - min) * 0.5f; }
};

inline float dot(const Vec3& a, const Vec3& b) noexcept {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline Vec3 cross(const Vec3& a, const Vec3& b) noexcept {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x
    };
}

inline float length(const Vec3& v) noexcept {
    return std::sqrt(dot(v, v));
}

inline Vec3 normalize(const Vec3& v) noexcept {
    const float len = length(v);
    if (len <= 1e-6f) return {0.0f, 0.0f, 0.0f};
    return v * (1.0f / len);
}

inline Vec3 lerp(const Vec3& a, const Vec3& b, float t) noexcept {
    return a + (b - a) * t;
}

// Column-major 4x4 matrix matching GLSL mat4 layout
struct alignas(16) Mat4 {
    std::array<float, 16> m{};

    constexpr float& at(int col, int row) noexcept { return m[col * 4 + row]; }
    constexpr float at(int col, int row) const noexcept { return m[col * 4 + row]; }

    static constexpr Mat4 identity() noexcept {
        Mat4 r{};
        r.at(0, 0) = 1.0f;
        r.at(1, 1) = 1.0f;
        r.at(2, 2) = 1.0f;
        r.at(3, 3) = 1.0f;
        return r;
    }

    static Mat4 translate(const Vec3& t) noexcept {
        Mat4 r = identity();
        r.at(3, 0) = t.x;
        r.at(3, 1) = t.y;
        r.at(3, 2) = t.z;
        return r;
    }

    static Mat4 scale(const Vec3& s) noexcept {
        Mat4 r{};
        r.at(0, 0) = s.x;
        r.at(1, 1) = s.y;
        r.at(2, 2) = s.z;
        r.at(3, 3) = 1.0f;
        return r;
    }

    static Mat4 rotate(float angleRadians, const Vec3& axis) noexcept {
        const Vec3 a = normalize(axis);
        const float c = std::cos(angleRadians);
        const float s = std::sin(angleRadians);
        const float omc = 1.0f - c;

        Mat4 r = identity();
        r.at(0, 0) = c + a.x * a.x * omc;
        r.at(0, 1) = a.y * a.x * omc + a.z * s;
        r.at(0, 2) = a.z * a.x * omc - a.y * s;

        r.at(1, 0) = a.x * a.y * omc - a.z * s;
        r.at(1, 1) = c + a.y * a.y * omc;
        r.at(1, 2) = a.z * a.y * omc + a.x * s;

        r.at(2, 0) = a.x * a.z * omc + a.y * s;
        r.at(2, 1) = a.y * a.z * omc - a.x * s;
        r.at(2, 2) = c + a.z * a.z * omc;
        return r;
    }

    static Mat4 rotateEulerXYZ(const Vec3& eulerDegrees) noexcept {
        return rotate(radians(eulerDegrees.z), {0.0f, 0.0f, 1.0f})
             * rotate(radians(eulerDegrees.y), {0.0f, 1.0f, 0.0f})
             * rotate(radians(eulerDegrees.x), {1.0f, 0.0f, 0.0f});
    }

    static Mat4 fromQuaternion(const Quat& q) noexcept {
        return fromQuaternion(q.x, q.y, q.z, q.w);
    }

    static Mat4 fromTRS(const Vec3& t, const Quat& r, const Vec3& s) noexcept {
        return translate(t) * fromQuaternion(r) * scale(s);
    }

    static Mat4 fromQuaternion(float x, float y, float z, float w) noexcept {
        Mat4 r = identity();
        const float xx = x * x, yy = y * y, zz = z * z;
        const float xy = x * y, xz = x * z, yz = y * z;
        const float wx = w * x, wy = w * y, wz = w * z;

        r.at(0, 0) = 1.0f - 2.0f * (yy + zz);
        r.at(0, 1) = 2.0f * (xy + wz);
        r.at(0, 2) = 2.0f * (xz - wy);

        r.at(1, 0) = 2.0f * (xy - wz);
        r.at(1, 1) = 1.0f - 2.0f * (xx + zz);
        r.at(1, 2) = 2.0f * (yz + wx);

        r.at(2, 0) = 2.0f * (xz + wy);
        r.at(2, 1) = 2.0f * (yz - wx);
        r.at(2, 2) = 1.0f - 2.0f * (xx + yy);
        return r;
    }

    static Mat4 lookAt(const Vec3& eye, const Vec3& center, const Vec3& up) noexcept {
        const Vec3 f = normalize(center - eye);
        const Vec3 s = normalize(cross(f, up));
        const Vec3 u = cross(s, f);

        Mat4 r = identity();
        r.at(0, 0) = s.x;
        r.at(1, 0) = s.y;
        r.at(2, 0) = s.z;

        r.at(0, 1) = u.x;
        r.at(1, 1) = u.y;
        r.at(2, 1) = u.z;

        r.at(0, 2) = -f.x;
        r.at(1, 2) = -f.y;
        r.at(2, 2) = -f.z;

        r.at(3, 0) = -dot(s, eye);
        r.at(3, 1) = -dot(u, eye);
        r.at(3, 2) = dot(f, eye);
        return r;
    }

    // Vulkan clip space: right-handed, depth [0, 1], Y-inverted
    static Mat4 perspectiveVulkan(float fovYRadians, float aspect, float nearZ, float farZ) noexcept {
        const float tanHalfFov = std::tan(fovYRadians * 0.5f);
        Mat4 r{};
        r.at(0, 0) = 1.0f / (aspect * tanHalfFov);
        r.at(1, 1) = -1.0f / tanHalfFov;
        r.at(2, 2) = farZ / (nearZ - farZ);
        r.at(2, 3) = -1.0f;
        r.at(3, 2) = (farZ * nearZ) / (nearZ - farZ);
        return r;
    }

    // Vulkan orthographic projection: right-handed, depth [0, 1], Y-inverted (for Shadow Map)
    static Mat4 orthoVulkan(float left, float right, float bottom, float top, float nearZ, float farZ) noexcept {
        Mat4 r{};
        r.at(0, 0) = 2.0f / (right - left);
        r.at(1, 1) = -2.0f / (top - bottom);
        r.at(2, 2) = -1.0f / (farZ - nearZ);
        r.at(3, 0) = -(right + left) / (right - left);
        r.at(3, 1) = (top + bottom) / (top - bottom);
        r.at(3, 2) = -nearZ / (farZ - nearZ);
        r.at(3, 3) = 1.0f;
        return r;
    }

    Mat4 operator*(const Mat4& rhs) const noexcept {
        Mat4 r{};
        for (int col = 0; col < 4; ++col) {
            for (int row = 0; row < 4; ++row) {
                float sum = 0.0f;
                for (int k = 0; k < 4; ++k) {
                    sum += at(k, row) * rhs.at(col, k);
                }
                r.at(col, row) = sum;
            }
        }
        return r;
    }

    static Mat4 inverse(const Mat4& a) noexcept {
        float m[4][8]{};
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) m[r][c] = a.at(c, r);
            m[r][4 + r] = 1.0f;
        }
        for (int col = 0; col < 4; ++col) {
            int pivot = col;
            float maxAbs = std::abs(m[col][col]);
            for (int r = col + 1; r < 4; ++r) {
                if (std::abs(m[r][col]) > maxAbs) {
                    maxAbs = std::abs(m[r][col]);
                    pivot = r;
                }
            }
            if (maxAbs < 1e-8f) return identity();
            if (pivot != col) {
                for (int j = 0; j < 8; ++j) std::swap(m[col][j], m[pivot][j]);
            }
            const float invPiv = 1.0f / m[col][col];
            for (int j = 0; j < 8; ++j) m[col][j] *= invPiv;
            for (int r = 0; r < 4; ++r) {
                if (r == col) continue;
                const float f = m[r][col];
                for (int j = 0; j < 8; ++j) m[r][j] -= f * m[col][j];
            }
        }
        Mat4 out{};
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) out.at(c, r) = m[r][4 + c];
        }
        return out;
    }
};

} // namespace vge
