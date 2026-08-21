#pragma once

#include <cmath>

namespace lumi {

// ---------------------------------------------------------------------------
// vec2
// ---------------------------------------------------------------------------

struct vec2 {
    float x = 0.0f;
    float y = 0.0f;

    [[nodiscard]] constexpr float dot(const vec2& rhs) const
    {
        return x * rhs.x + y * rhs.y;
    }

    [[nodiscard]] constexpr float length_squared() const { return dot(*this); }

    [[nodiscard]] float length() const { return std::sqrt(length_squared()); }

    // Returns the zero vector for a zero-length input rather than NaNs, so a
    // degenerate direction can't silently poison a whole transform chain.
    [[nodiscard]] vec2 normalized() const
    {
        const float len = length();
        return len > 0.0f ? vec2{x / len, y / len} : vec2{};
    }

    constexpr vec2& operator+=(const vec2& rhs)
    {
        x += rhs.x;
        y += rhs.y;
        return *this;
    }

    constexpr vec2& operator-=(const vec2& rhs)
    {
        x -= rhs.x;
        y -= rhs.y;
        return *this;
    }

    constexpr vec2& operator*=(float scalar)
    {
        x *= scalar;
        y *= scalar;
        return *this;
    }
};

[[nodiscard]] constexpr vec2 operator+(const vec2& a, const vec2& b)
{
    return {a.x + b.x, a.y + b.y};
}

[[nodiscard]] constexpr vec2 operator-(const vec2& a, const vec2& b)
{
    return {a.x - b.x, a.y - b.y};
}

[[nodiscard]] constexpr vec2 operator-(const vec2& v)
{
    return {-v.x, -v.y};
}

[[nodiscard]] constexpr vec2 operator*(const vec2& v, float scalar)
{
    return {v.x * scalar, v.y * scalar};
}

[[nodiscard]] constexpr vec2 operator*(float scalar, const vec2& v)
{
    return v * scalar;
}

// ---------------------------------------------------------------------------
// vec3
// ---------------------------------------------------------------------------

struct vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    [[nodiscard]] constexpr float dot(const vec3& rhs) const
    {
        return x * rhs.x + y * rhs.y + z * rhs.z;
    }

    [[nodiscard]] constexpr vec3 cross(const vec3& rhs) const
    {
        return {y * rhs.z - z * rhs.y, z * rhs.x - x * rhs.z,
                x * rhs.y - y * rhs.x};
    }

    [[nodiscard]] constexpr float length_squared() const { return dot(*this); }

    [[nodiscard]] float length() const { return std::sqrt(length_squared()); }

    // See vec2::normalized for the zero-length behaviour.
    [[nodiscard]] vec3 normalized() const
    {
        const float len = length();
        return len > 0.0f ? vec3{x / len, y / len, z / len} : vec3{};
    }

    constexpr vec3& operator+=(const vec3& rhs)
    {
        x += rhs.x;
        y += rhs.y;
        z += rhs.z;
        return *this;
    }

    constexpr vec3& operator-=(const vec3& rhs)
    {
        x -= rhs.x;
        y -= rhs.y;
        z -= rhs.z;
        return *this;
    }

    constexpr vec3& operator*=(float scalar)
    {
        x *= scalar;
        y *= scalar;
        z *= scalar;
        return *this;
    }
};

[[nodiscard]] constexpr vec3 operator+(const vec3& a, const vec3& b)
{
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

[[nodiscard]] constexpr vec3 operator-(const vec3& a, const vec3& b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

[[nodiscard]] constexpr vec3 operator-(const vec3& v)
{
    return {-v.x, -v.y, -v.z};
}

[[nodiscard]] constexpr vec3 operator*(const vec3& v, float scalar)
{
    return {v.x * scalar, v.y * scalar, v.z * scalar};
}

[[nodiscard]] constexpr vec3 operator*(float scalar, const vec3& v)
{
    return v * scalar;
}

// ---------------------------------------------------------------------------
// mat4
// ---------------------------------------------------------------------------

// Column-major 4x4 matrix: m[col * 4 + row]. Matches the layout HLSL's
// mul(matrix, vector) expects when the matrix is uploaded as a raw float
// array (see SDL's testgpu_spinning_cube.c for the reference convention).
struct mat4 {
    float m[16] = {};

    [[nodiscard]] static constexpr mat4 identity()
    {
        mat4 result;
        result.m[0] = result.m[5] = result.m[10] = result.m[15] = 1.0f;
        return result;
    }

    // Right-handed orthographic projection, matching the OpenGL-style clip
    // space convention SDL's own GPU test suite relies on across backends.
    [[nodiscard]] static constexpr mat4 orthographic(float left, float right,
                                                     float bottom, float top,
                                                     float near_plane,
                                                     float far_plane)
    {
        mat4 result;
        result.m[0]  = 2.0f / (right - left);
        result.m[5]  = 2.0f / (top - bottom);
        result.m[10] = -2.0f / (far_plane - near_plane);
        result.m[12] = -(right + left) / (right - left);
        result.m[13] = -(top + bottom) / (top - bottom);
        result.m[14] = -(far_plane + near_plane) / (far_plane - near_plane);
        result.m[15] = 1.0f;
        return result;
    }

    // Right-handed look-at view matrix.
    [[nodiscard]] static mat4 look_at(const vec3& eye, const vec3& center,
                                      const vec3& up)
    {
        const vec3 forward = (eye - center).normalized();
        const vec3 right   = up.cross(forward).normalized();
        const vec3 real_up = forward.cross(right);

        mat4 result;
        result.m[0] = right.x;
        result.m[1] = real_up.x;
        result.m[2] = forward.x;
        result.m[3] = 0.0f;

        result.m[4] = right.y;
        result.m[5] = real_up.y;
        result.m[6] = forward.y;
        result.m[7] = 0.0f;

        result.m[8]  = right.z;
        result.m[9]  = real_up.z;
        result.m[10] = forward.z;
        result.m[11] = 0.0f;

        result.m[12] = -right.dot(eye);
        result.m[13] = -real_up.dot(eye);
        result.m[14] = -forward.dot(eye);
        result.m[15] = 1.0f;
        return result;
    }

    // Raw column-major floats, ready to push as a shader uniform.
    [[nodiscard]] constexpr const float* data() const { return m; }

    [[nodiscard]] constexpr mat4 operator*(const mat4& rhs) const
    {
        mat4 result;
        for (int col = 0; col < 4; ++col) {
            for (int row = 0; row < 4; ++row) {
                float sum = 0.0f;
                for (int k = 0; k < 4; ++k)
                    sum += m[k * 4 + row] * rhs.m[col * 4 + k];
                result.m[col * 4 + row] = sum;
            }
        }
        return result;
    }

    constexpr mat4& operator*=(const mat4& rhs)
    {
        *this = *this * rhs;
        return *this;
    }
};

}  // namespace lumi
