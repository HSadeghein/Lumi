#pragma once

#include <cmath>

namespace render {

struct Vec3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};

inline Vec3 operator-(const Vec3& a, const Vec3& b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

inline float Dot(const Vec3& a, const Vec3& b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline Vec3 Cross(const Vec3& a, const Vec3& b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z,
            a.x * b.y - a.y * b.x};
}

inline Vec3 Normalize(const Vec3& v)
{
    const float length = std::sqrt(Dot(v, v));
    return {v.x / length, v.y / length, v.z / length};
}

// Column-major 4x4 matrix: m[col * 4 + row]. Matches the layout HLSL's
// mul(matrix, vector) expects when the matrix is uploaded as a raw float
// array (see SDL's testgpu_spinning_cube.c for the reference convention).
struct Mat4 {
    float m[16] = {};
};

inline Mat4 Identity()
{
    Mat4 result;
    result.m[0] = result.m[5] = result.m[10] = result.m[15] = 1.0f;
    return result;
}

inline Mat4 Multiply(const Mat4& lhs, const Mat4& rhs)
{
    Mat4 result;
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k)
                sum += lhs.m[k * 4 + row] * rhs.m[col * 4 + k];
            result.m[col * 4 + row] = sum;
        }
    }
    return result;
}

// Right-handed orthographic projection, matching the OpenGL-style clip
// space convention SDL's own GPU test suite relies on across backends.
inline Mat4 Orthographic(float left, float right, float bottom, float top,
                         float nearPlane, float farPlane)
{
    Mat4 result;
    result.m[0]  = 2.0f / (right - left);
    result.m[5]  = 2.0f / (top - bottom);
    result.m[10] = -2.0f / (farPlane - nearPlane);
    result.m[12] = -(right + left) / (right - left);
    result.m[13] = -(top + bottom) / (top - bottom);
    result.m[14] = -(farPlane + nearPlane) / (farPlane - nearPlane);
    result.m[15] = 1.0f;
    return result;
}

// Right-handed look-at view matrix.
inline Mat4 LookAt(const Vec3& eye, const Vec3& center, const Vec3& up)
{
    const Vec3 forward = Normalize(eye - center);
    const Vec3 right   = Normalize(Cross(up, forward));
    const Vec3 realUp  = Cross(forward, right);

    Mat4 result;
    result.m[0] = right.x;
    result.m[1] = realUp.x;
    result.m[2] = forward.x;
    result.m[3] = 0.0f;

    result.m[4] = right.y;
    result.m[5] = realUp.y;
    result.m[6] = forward.y;
    result.m[7] = 0.0f;

    result.m[8]  = right.z;
    result.m[9]  = realUp.z;
    result.m[10] = forward.z;
    result.m[11] = 0.0f;

    result.m[12] = -Dot(right, eye);
    result.m[13] = -Dot(realUp, eye);
    result.m[14] = -Dot(forward, eye);
    result.m[15] = 1.0f;
    return result;
}

}  // namespace render
