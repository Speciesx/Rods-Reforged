/*
    This source file is part of Rigs of Rods
    Copyright 2026 Rigs of Rods contributors

    For more information, see http://www.rigsofrods.org/

    Rigs of Rods is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License version 3, as
    published by the Free Software Foundation.

    Rigs of Rods is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with Rigs of Rods. If not, see <http://www.gnu.org/licenses/>.
*/

/// @file
/// @brief A vector in one register of the processor (SSE2, every x64 processor has it), for meshes which are too small for AVX2:
/// wheels and wings. Other processors do the same with plain numbers.

#pragma once

#include "SimBuffers.h"

#include <Ogre.h>

#include <algorithm>
#include <cmath>
#include <cstddef>

#if defined(_M_X64) || defined(__x86_64__)
#   define ROR_SIMD_VECTOR3
#   include <emmintrin.h>
#endif

namespace RoR {

static_assert(sizeof(Ogre::Vector3) == 3 * sizeof(float), "OGRE must be built with single precision");

struct SimdVector3
{
#ifdef ROR_SIMD_VECTOR3
    __m128 v;

    SimdVector3() = default;
    SimdVector3(__m128 from): v(from) {}
    explicit SimdVector3(Ogre::Vector3 const& from): v(_mm_set_ps(0.f, from.z, from.y, from.x)) {}
    explicit SimdVector3(NodeSB const& node): v(_mm_loadu_ps(&node.AbsPosition.x)) {} // The 4th number is garbage, nothing uses it

    /// Overwrites 4 floats: store in ascending order, and only if something follows
    void StoreOver(float* to) const { _mm_storeu_ps(to, v); }
    void Store(float* to) const { _mm_storel_pi(reinterpret_cast<__m64*>(to), v); _mm_store_ss(to + 2, _mm_movehl_ps(v, v)); }
#else
    float x, y, z;

    SimdVector3() = default;
    SimdVector3(float x, float y, float z): x(x), y(y), z(z) {}
    explicit SimdVector3(Ogre::Vector3 const& from): x(from.x), y(from.y), z(from.z) {}
    explicit SimdVector3(NodeSB const& node): SimdVector3(node.AbsPosition) {}

    void StoreOver(float* to) const { this->Store(to); }
    void Store(float* to) const { to[0] = x; to[1] = y; to[2] = z; }
#endif

    Ogre::Vector3 ToOgre() const { Ogre::Vector3 result; this->Store(&result.x); return result; }
};

#ifdef ROR_SIMD_VECTOR3

static_assert(sizeof(NodeSB) >= 4 * sizeof(float) && offsetof(NodeSB, AbsPosition) == 0, "Positions are read with 4 floats");

inline SimdVector3 operator+(SimdVector3 a, SimdVector3 b) { return _mm_add_ps(a.v, b.v); }
inline SimdVector3 operator-(SimdVector3 a, SimdVector3 b) { return _mm_sub_ps(a.v, b.v); }
inline SimdVector3 operator-(SimdVector3 a) { return _mm_sub_ps(_mm_setzero_ps(), a.v); }
inline SimdVector3 operator*(SimdVector3 a, float b) { return _mm_mul_ps(a.v, _mm_set1_ps(b)); }

inline SimdVector3 Min(SimdVector3 a, SimdVector3 b) { return _mm_min_ps(a.v, b.v); }
inline SimdVector3 Max(SimdVector3 a, SimdVector3 b) { return _mm_max_ps(a.v, b.v); }

inline float Dot(SimdVector3 a, SimdVector3 b)
{
    const __m128 m = _mm_mul_ps(a.v, b.v);
    const __m128 y = _mm_shuffle_ps(m, m, _MM_SHUFFLE(1, 1, 1, 1));
    return _mm_cvtss_f32(_mm_add_ss(_mm_add_ss(m, y), _mm_movehl_ps(m, m)));
}

inline SimdVector3 Cross(SimdVector3 a, SimdVector3 b)
{
    const __m128 a_yzx = _mm_shuffle_ps(a.v, a.v, _MM_SHUFFLE(3, 0, 2, 1));
    const __m128 b_yzx = _mm_shuffle_ps(b.v, b.v, _MM_SHUFFLE(3, 0, 2, 1));
    const __m128 c = _mm_sub_ps(_mm_mul_ps(a.v, b_yzx), _mm_mul_ps(a_yzx, b.v));
    return _mm_shuffle_ps(c, c, _MM_SHUFFLE(3, 0, 2, 1));
}

/// Like Ogre::Vector3::normalise(), a vector without length stays as it is
inline SimdVector3 Normalise(SimdVector3 a)
{
    const __m128 square = _mm_set_ss(Dot(a, a));
    if (_mm_comile_ss(square, _mm_set_ss(1e-30f))) { return a; }
    const __m128 length = _mm_sqrt_ss(square);
    return _mm_div_ps(a.v, _mm_shuffle_ps(length, length, 0));
}

#else

inline SimdVector3 operator+(SimdVector3 a, SimdVector3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
inline SimdVector3 operator-(SimdVector3 a, SimdVector3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
inline SimdVector3 operator-(SimdVector3 a) { return { -a.x, -a.y, -a.z }; }
inline SimdVector3 operator*(SimdVector3 a, float b) { return { a.x * b, a.y * b, a.z * b }; }

inline SimdVector3 Min(SimdVector3 a, SimdVector3 b) { return { std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z) }; }
inline SimdVector3 Max(SimdVector3 a, SimdVector3 b) { return { std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z) }; }

inline float Dot(SimdVector3 a, SimdVector3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

inline SimdVector3 Cross(SimdVector3 a, SimdVector3 b)
{
    return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}

/// Like Ogre::Vector3::normalise(), a vector without length stays as it is
inline SimdVector3 Normalise(SimdVector3 a)
{
    const float square = Dot(a, a);
    return (square > 1e-30f) ? a * (1.f / std::sqrt(square)) : a;
}

#endif

/// Grows with each position
struct SimdBounds
{
    SimdVector3 minimum, maximum;

    explicit SimdBounds(SimdVector3 first): minimum(first), maximum(first) {}
    void Merge(SimdVector3 position) { minimum = Min(minimum, position); maximum = Max(maximum, position); }
    Ogre::AxisAlignedBox ToOgre() const { return Ogre::AxisAlignedBox(minimum.ToOgre(), maximum.ToOgre()); }
};

} // namespace RoR
