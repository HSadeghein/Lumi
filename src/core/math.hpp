#pragma once

#include <cmath>
#include <cstdint>

namespace lumi {

// ---------------------------------------------------------------------------
// float2
// ---------------------------------------------------------------------------

struct float2 {
    float x = 0.0f;
    float y = 0.0f;

    [[nodiscard]] constexpr float dot(const float2& rhs) const
    {
        return x * rhs.x + y * rhs.y;
    }

    [[nodiscard]] constexpr float length_squared() const { return dot(*this); }

    [[nodiscard]] float length() const { return std::sqrt(length_squared()); }

    // Returns the zero vector for a zero-length input rather than NaNs, so a
    // degenerate direction can't silently poison a whole transform chain.
    [[nodiscard]] float2 normalized() const
    {
        const float len = length();
        return len > 0.0f ? float2{x / len, y / len} : float2{};
    }

    constexpr float2& operator+=(const float2& rhs)
    {
        x += rhs.x;
        y += rhs.y;
        return *this;
    }

    constexpr float2& operator-=(const float2& rhs)
    {
        x -= rhs.x;
        y -= rhs.y;
        return *this;
    }

    constexpr float2& operator*=(float scalar)
    {
        x *= scalar;
        y *= scalar;
        return *this;
    }
};

[[nodiscard]] constexpr float2 operator+(const float2& a, const float2& b)
{
    return {a.x + b.x, a.y + b.y};
}

[[nodiscard]] constexpr float2 operator-(const float2& a, const float2& b)
{
    return {a.x - b.x, a.y - b.y};
}

[[nodiscard]] constexpr float2 operator-(const float2& v)
{
    return {-v.x, -v.y};
}

[[nodiscard]] constexpr float2 operator*(const float2& v, float scalar)
{
    return {v.x * scalar, v.y * scalar};
}

[[nodiscard]] constexpr float2 operator*(float scalar, const float2& v)
{
    return v * scalar;
}

// ---------------------------------------------------------------------------
// float3
// ---------------------------------------------------------------------------

struct float3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    [[nodiscard]] constexpr float dot(const float3& rhs) const
    {
        return x * rhs.x + y * rhs.y + z * rhs.z;
    }

    [[nodiscard]] constexpr float3 cross(const float3& rhs) const
    {
        return {y * rhs.z - z * rhs.y, z * rhs.x - x * rhs.z,
                x * rhs.y - y * rhs.x};
    }

    [[nodiscard]] constexpr float length_squared() const { return dot(*this); }

    [[nodiscard]] float length() const { return std::sqrt(length_squared()); }

    // See float2::normalized for the zero-length behaviour.
    [[nodiscard]] float3 normalized() const
    {
        const float len = length();
        return len > 0.0f ? float3{x / len, y / len, z / len} : float3{};
    }

    constexpr float3& operator+=(const float3& rhs)
    {
        x += rhs.x;
        y += rhs.y;
        z += rhs.z;
        return *this;
    }

    constexpr float3& operator-=(const float3& rhs)
    {
        x -= rhs.x;
        y -= rhs.y;
        z -= rhs.z;
        return *this;
    }

    constexpr float3& operator*=(float scalar)
    {
        x *= scalar;
        y *= scalar;
        z *= scalar;
        return *this;
    }
};

[[nodiscard]] constexpr float3 operator+(const float3& a, const float3& b)
{
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

[[nodiscard]] constexpr float3 operator-(const float3& a, const float3& b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

[[nodiscard]] constexpr float3 operator-(const float3& v)
{
    return {-v.x, -v.y, -v.z};
}

[[nodiscard]] constexpr float3 operator*(const float3& v, float scalar)
{
    return {v.x * scalar, v.y * scalar, v.z * scalar};
}

[[nodiscard]] constexpr float3 operator*(float scalar, const float3& v)
{
    return v * scalar;
}

// ---------------------------------------------------------------------------
// float4
// ---------------------------------------------------------------------------

// Mostly a shader-facing type: it is what the shared constant-buffer headers
// use wherever HLSL's packing rules want a full 16-byte slot, so a float3 plus
// its padding is spelled as one float4 on both sides.
struct float4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;

    [[nodiscard]] static constexpr float4 from(const float3& v, float w_value)
    {
        return {v.x, v.y, v.z, w_value};
    }

    [[nodiscard]] constexpr float3 xyz() const { return {x, y, z}; }

    [[nodiscard]] constexpr float dot(const float4& rhs) const
    {
        return x * rhs.x + y * rhs.y + z * rhs.z + w * rhs.w;
    }
};

[[nodiscard]] constexpr float4 operator+(const float4& a, const float4& b)
{
    return {a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w};
}

[[nodiscard]] constexpr float4 operator-(const float4& a, const float4& b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w};
}

[[nodiscard]] constexpr float4 operator*(const float4& v, float scalar)
{
    return {v.x * scalar, v.y * scalar, v.z * scalar, v.w * scalar};
}

[[nodiscard]] constexpr float4 operator*(float scalar, const float4& v)
{
    return v * scalar;
}

// ---------------------------------------------------------------------------
// uint4
// ---------------------------------------------------------------------------

// Four unsigned integers in one 16-byte slot: the C++ side of HLSL's uint4,
// for the shared GPU structs. No arithmetic; it only carries values.
struct uint4 {
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t z = 0;
    uint32_t w = 0;
};

// ---------------------------------------------------------------------------
// float4x4
// ---------------------------------------------------------------------------

// Column-major 4x4 matrix: m[col * 4 + row]. Matches the layout HLSL's
// mul(matrix, vector) expects when the matrix is uploaded as a raw float
// array (see SDL's testgpu_spinning_cube.c for the reference convention).
struct float4x4 {
    float m[16] = {};

    [[nodiscard]] static constexpr float4x4 identity()
    {
        float4x4 result;
        result.m[0] = result.m[5] = result.m[10] = result.m[15] = 1.0f;
        return result;
    }

    // Right-handed orthographic projection mapping depth to [0, 1], the clip
    // space every SDL_GPU backend uses (D3D12, Vulkan and Metal all agree here;
    // only OpenGL's default is [-1, 1]). Emitting the OpenGL range instead puts
    // the whole scene at a negative depth that clamps to 0, which leaves the
    // depth buffer uniform and makes the last primitive drawn win every pixel.
    [[nodiscard]] static constexpr float4x4 orthographic(
        float left, float right, float bottom, float top, float near_plane,
        float far_plane)
    {
        float4x4 result;
        result.m[0]  = 2.0f / (right - left);
        result.m[5]  = 2.0f / (top - bottom);
        result.m[10] = -1.0f / (far_plane - near_plane);
        result.m[12] = -(right + left) / (right - left);
        result.m[13] = -(top + bottom) / (top - bottom);
        result.m[14] = -near_plane / (far_plane - near_plane);
        result.m[15] = 1.0f;
        return result;
    }

    // Right-handed perspective projection mapping depth to [0, 1], matching
    // orthographic() above. fov_y_radians is the full vertical field of view.
    [[nodiscard]] static float4x4 perspective(float fov_y_radians, float aspect,
                                              float near_plane, float far_plane)
    {
        const float inverse_tan_half_fov =
            1.0f / std::tan(fov_y_radians * 0.5f);

        float4x4 result;
        result.m[0]  = inverse_tan_half_fov / aspect;
        result.m[5]  = inverse_tan_half_fov;
        result.m[10] = far_plane / (near_plane - far_plane);
        result.m[11] = -1.0f;
        result.m[14] = (near_plane * far_plane) / (near_plane - far_plane);
        return result;
    }

    // Right-handed look-at view matrix.
    [[nodiscard]] static float4x4 look_at(const float3& eye,
                                          const float3& center,
                                          const float3& up)
    {
        const float3 forward = (eye - center).normalized();
        const float3 right   = up.cross(forward).normalized();
        const float3 real_up = forward.cross(right);

        float4x4 result;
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

    // General inverse by cofactor expansion. Storage order does not matter
    // here: the inverse of the transpose is the transpose of the inverse, so
    // the result comes back in the same column-major layout. A singular matrix
    // returns identity rather than dividing by zero.
    [[nodiscard]] constexpr float4x4 inverse() const
    {
        float r[16];
        r[0]  = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] -
                m[9] * m[6] * m[15] + m[9] * m[7] * m[14] +
                m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
        r[4]  = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] +
                m[8] * m[6] * m[15] - m[8] * m[7] * m[14] -
                m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
        r[8]  = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] -
                m[8] * m[5] * m[15] + m[8] * m[7] * m[13] +
                m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
        r[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] +
                m[8] * m[5] * m[14] - m[8] * m[6] * m[13] -
                m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
        r[1]  = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] +
                m[9] * m[2] * m[15] - m[9] * m[3] * m[14] -
                m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
        r[5]  = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] -
                m[8] * m[2] * m[15] + m[8] * m[3] * m[14] +
                m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
        r[9]  = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] +
                m[8] * m[1] * m[15] - m[8] * m[3] * m[13] -
                m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
        r[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] -
                m[8] * m[1] * m[14] + m[8] * m[2] * m[13] +
                m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
        r[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] +
               m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
        r[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] +
               m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] +
               m[12] * m[3] * m[6];
        r[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] -
                m[4] * m[1] * m[15] + m[4] * m[3] * m[13] +
                m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
        r[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] +
                m[4] * m[1] * m[14] - m[4] * m[2] * m[13] -
                m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
        r[3]  = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] +
                m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] +
                m[9] * m[3] * m[6];
        r[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] +
               m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
        r[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] +
                m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] +
                m[8] * m[3] * m[5];
        r[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] +
                m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];

        const float determinant =
            m[0] * r[0] + m[1] * r[4] + m[2] * r[8] + m[3] * r[12];
        if (determinant == 0.0f)
            return identity();

        float4x4 result;
        for (int i = 0; i < 16; ++i)
            result.m[i] = r[i] / determinant;
        return result;
    }

    // Raw column-major floats, ready to push as a shader uniform.
    [[nodiscard]] constexpr const float* data() const { return m; }

    [[nodiscard]] constexpr float4x4 operator*(const float4x4& rhs) const
    {
        float4x4 result;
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

    constexpr float4x4& operator*=(const float4x4& rhs)
    {
        *this = *this * rhs;
        return *this;
    }
};

}  // namespace lumi
