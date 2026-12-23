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

#include "FlexBodyDeform.h"

#include <algorithm>

#include "ApproxMath.h"

#include <cmath>
#include <cstddef>
#include <limits>
#include <map>
#include <tuple>

#if defined(_M_X64) || defined(__x86_64__)
#   define ROR_FLEXBODY_AVX2
#   include <immintrin.h>
#   ifdef _MSC_VER
#       include <intrin.h>
#       define ROR_TARGET_AVX2 // MSVC always takes the intrinsics
#   else
#       define ROR_TARGET_AVX2 __attribute__((target("avx2,fma")))
#   endif
#endif

using namespace Ogre;
using namespace RoR;

typedef void (*DeformFunction)(NodeSB const*, Locator_t const*, Vector3 const*, Vector3 const&, size_t, Vector3*, Vector3*);

/// For every processor, and the vertices left over by the other one
static void DeformOneByOne(NodeSB const* nodes, Locator_t const* locators, Vector3 const* src_normals, Vector3 const& center,
    size_t num_vertices, Vector3* dst_positions, Vector3* dst_normals)
{
    for (size_t i = 0; i < num_vertices; i++)
    {
        Locator_t const& locator = locators[i];
        Vector3 const& ref = nodes[locator.ref].AbsPosition;
        const Vector3 diff_x = nodes[locator.nx].AbsPosition - ref;
        const Vector3 diff_y = nodes[locator.ny].AbsPosition - ref;
        const Vector3 cross = fast_normalise(diff_x.crossProduct(diff_y));

        // Written out: with the operators of Vector3, compilers make much slower code of it
        Vector3& position = dst_positions[i];
        position.x = diff_x.x * locator.coords.x + diff_y.x * locator.coords.y + cross.x * locator.coords.z;
        position.y = diff_x.y * locator.coords.x + diff_y.y * locator.coords.y + cross.y * locator.coords.z;
        position.z = diff_x.z * locator.coords.x + diff_y.z * locator.coords.y + cross.z * locator.coords.z;
        position += ref - center;

        Vector3 const& src_normal = src_normals[i];
        Vector3& normal = dst_normals[i];
        normal.x = diff_x.x * src_normal.x + diff_y.x * src_normal.y + cross.x * src_normal.z;
        normal.y = diff_x.y * src_normal.x + diff_y.y * src_normal.y + cross.y * src_normal.z;
        normal.z = diff_x.z * src_normal.x + diff_y.z * src_normal.y + cross.z * src_normal.z;
        normal = fast_normalise(normal);
    }
}

#ifdef ROR_FLEXBODY_AVX2

static_assert(sizeof(Vector3) == 3 * sizeof(float), "OGRE must be built with single precision");
static_assert(sizeof(NodeSB) >= 4 * sizeof(float) && offsetof(NodeSB, AbsPosition) == 0, "Positions are read with 4 floats");
static_assert(sizeof(Locator_t) >= offsetof(Locator_t, coords) + 4 * sizeof(float), "Coordinates are read with 4 floats");

namespace {

/// 8 vectors
struct Vectors
{
    __m256 x, y, z;
};

/// @param rows Each with vector 0 - 3 in the lower and 4 - 7 in the upper half; the 4th number is ignored
ROR_TARGET_AVX2 inline Vectors Transpose(__m256 const (&rows)[4])
{
    const __m256 xy01 = _mm256_unpacklo_ps(rows[0], rows[1]);
    const __m256 xy23 = _mm256_unpacklo_ps(rows[2], rows[3]);
    const __m256 z01 = _mm256_unpackhi_ps(rows[0], rows[1]);
    const __m256 z23 = _mm256_unpackhi_ps(rows[2], rows[3]);
    return {
        _mm256_shuffle_ps(xy01, xy23, _MM_SHUFFLE(1, 0, 1, 0)),
        _mm256_shuffle_ps(xy01, xy23, _MM_SHUFFLE(3, 2, 3, 2)),
        _mm256_shuffle_ps(z01, z23, _MM_SHUFFLE(1, 0, 1, 0)) };
}

ROR_TARGET_AVX2 inline __m256 LoadTwo(float const* low, float const* high)
{
    return _mm256_insertf128_ps(_mm256_castps128_ps256(_mm_loadu_ps(low)), _mm_loadu_ps(high), 1);
}

ROR_TARGET_AVX2 inline Vectors LoadNodes(NodeSB const* nodes, Locator_t const* locators, NodeNum_t Locator_t::* number)
{
    __m256 rows[4];
    for (int i = 0; i < 4; i++)
    {
        rows[i] = LoadTwo(&nodes[locators[i].*number].AbsPosition.x, &nodes[locators[i + 4].*number].AbsPosition.x);
    }
    return Transpose(rows);
}

ROR_TARGET_AVX2 inline Vectors LoadCoords(Locator_t const* locators)
{
    __m256 rows[4];
    for (int i = 0; i < 4; i++)
    {
        rows[i] = LoadTwo(&locators[i].coords.x, &locators[i + 4].coords.x);
    }
    return Transpose(rows);
}

/// From 24 numbers without gaps
ROR_TARGET_AVX2 inline Vectors LoadPacked(Vector3 const* vectors)
{
    float const* from = &vectors[0].x;
    const __m256 a = LoadTwo(from, from + 12);      // x0 y0 z0 x1 | x4 y4 z4 x5
    const __m256 b = LoadTwo(from + 4, from + 16);  // y1 z1 x2 y2 | y5 z5 x6 y6
    const __m256 c = LoadTwo(from + 8, from + 20);  // z2 x3 y3 z3 | z6 x7 y7 z7
    const __m256 xy = _mm256_shuffle_ps(b, c, _MM_SHUFFLE(2, 1, 3, 2)); // x2 y2 x3 y3
    const __m256 yz = _mm256_shuffle_ps(a, b, _MM_SHUFFLE(1, 0, 2, 1)); // y0 z0 y1 z1
    return {
        _mm256_shuffle_ps(a, xy, _MM_SHUFFLE(2, 0, 3, 0)),
        _mm256_shuffle_ps(yz, xy, _MM_SHUFFLE(3, 1, 2, 0)),
        _mm256_shuffle_ps(yz, c, _MM_SHUFFLE(3, 0, 3, 1)) };
}

ROR_TARGET_AVX2 inline void StorePacked(Vectors const& vectors, Vector3* to)
{
    const __m256 xy = _mm256_shuffle_ps(vectors.x, vectors.y, _MM_SHUFFLE(2, 0, 2, 0)); // x0 x2 y0 y2
    const __m256 yz = _mm256_shuffle_ps(vectors.y, vectors.z, _MM_SHUFFLE(3, 1, 3, 1)); // y1 y3 z1 z3
    const __m256 zx = _mm256_shuffle_ps(vectors.z, vectors.x, _MM_SHUFFLE(3, 1, 2, 0)); // z0 z2 x1 x3
    const __m256 a = _mm256_shuffle_ps(xy, zx, _MM_SHUFFLE(2, 0, 2, 0)); // x0 y0 z0 x1
    const __m256 b = _mm256_shuffle_ps(yz, xy, _MM_SHUFFLE(3, 1, 2, 0)); // y1 z1 x2 y2
    const __m256 c = _mm256_shuffle_ps(zx, yz, _MM_SHUFFLE(3, 1, 3, 1)); // z2 x3 y3 z3
    float* target = &to[0].x;
    _mm_storeu_ps(target, _mm256_castps256_ps128(a));
    _mm_storeu_ps(target + 4, _mm256_castps256_ps128(b));
    _mm_storeu_ps(target + 8, _mm256_castps256_ps128(c));
    _mm_storeu_ps(target + 12, _mm256_extractf128_ps(a, 1));
    _mm_storeu_ps(target + 16, _mm256_extractf128_ps(b, 1));
    _mm_storeu_ps(target + 20, _mm256_extractf128_ps(c, 1));
}

ROR_TARGET_AVX2 inline Vectors Subtract(Vectors const& a, Vectors const& b)
{
    return { _mm256_sub_ps(a.x, b.x), _mm256_sub_ps(a.y, b.y), _mm256_sub_ps(a.z, b.z) };
}

ROR_TARGET_AVX2 inline __m256 Dot(Vectors const& a, Vectors const& b)
{
    return _mm256_fmadd_ps(a.x, b.x, _mm256_fmadd_ps(a.y, b.y, _mm256_mul_ps(a.z, b.z)));
}

/// Nothing if the vectors are parallel, e.g. with the same node twice: FMA rounds only once and leaves tiny numbers then,
/// which would become a full length when normalised.
ROR_TARGET_AVX2 inline Vectors Cross(Vectors const& a, Vectors const& b)
{
    const Vectors cross = {
        _mm256_fmsub_ps(a.y, b.z, _mm256_mul_ps(a.z, b.y)),
        _mm256_fmsub_ps(a.z, b.x, _mm256_mul_ps(a.x, b.z)),
        _mm256_fmsub_ps(a.x, b.y, _mm256_mul_ps(a.y, b.x)) };
    const __m256 rounding_error = _mm256_mul_ps(_mm256_set1_ps(1e-12f), _mm256_mul_ps(Dot(a, a), Dot(b, b)));
    const __m256 is_parallel = _mm256_cmp_ps(Dot(cross, cross), rounding_error, _CMP_LE_OQ);
    return { _mm256_andnot_ps(is_parallel, cross.x), _mm256_andnot_ps(is_parallel, cross.y), _mm256_andnot_ps(is_parallel, cross.z) };
}

/// The formula of `fast_normalise()`. Unlike the processor's own estimate, it leaves a vector without length as it is.
ROR_TARGET_AVX2 inline Vectors Normalise(Vectors const& v)
{
    const __m256 square = Dot(v, v);
    const __m256 guess = _mm256_castsi256_ps(
        _mm256_sub_epi32(_mm256_set1_epi32(0x5f3759df), _mm256_srai_epi32(_mm256_castps_si256(square), 1)));
    const __m256 half = _mm256_mul_ps(_mm256_set1_ps(0.5f), square);
    const __m256 factor = _mm256_mul_ps(guess, _mm256_fnmadd_ps(_mm256_mul_ps(half, guess), guess, _mm256_set1_ps(1.5f)));
    return { _mm256_mul_ps(v.x, factor), _mm256_mul_ps(v.y, factor), _mm256_mul_ps(v.z, factor) };
}

/// @return a * weights.x + b * weights.y + c * weights.z
ROR_TARGET_AVX2 inline Vectors Combine(Vectors const& a, Vectors const& b, Vectors const& c, Vectors const& weights)
{
    return {
        _mm256_fmadd_ps(a.x, weights.x, _mm256_fmadd_ps(b.x, weights.y, _mm256_mul_ps(c.x, weights.z))),
        _mm256_fmadd_ps(a.y, weights.x, _mm256_fmadd_ps(b.y, weights.y, _mm256_mul_ps(c.y, weights.z))),
        _mm256_fmadd_ps(a.z, weights.x, _mm256_fmadd_ps(b.z, weights.y, _mm256_mul_ps(c.z, weights.z))) };
}

} // namespace

ROR_TARGET_AVX2 static void DeformEightAtOnce(NodeSB const* nodes, Locator_t const* locators, Vector3 const* src_normals, Vector3 const& center,
    size_t num_vertices, Vector3* dst_positions, Vector3* dst_normals)
{
    const Vectors centers = { _mm256_set1_ps(center.x), _mm256_set1_ps(center.y), _mm256_set1_ps(center.z) };
    size_t i = 0;
    for (; i + 8 <= num_vertices; i += 8)
    {
        const Vectors ref = LoadNodes(nodes, locators + i, &Locator_t::ref);
        const Vectors diff_x = Subtract(LoadNodes(nodes, locators + i, &Locator_t::nx), ref);
        const Vectors diff_y = Subtract(LoadNodes(nodes, locators + i, &Locator_t::ny), ref);
        const Vectors cross = Normalise(Cross(diff_x, diff_y));

        const Vectors offset = Combine(diff_x, diff_y, cross, LoadCoords(locators + i));
        const Vectors origin = Subtract(ref, centers);
        StorePacked({ _mm256_add_ps(offset.x, origin.x), _mm256_add_ps(offset.y, origin.y), _mm256_add_ps(offset.z, origin.z) }, dst_positions + i);
        StorePacked(Normalise(Combine(diff_x, diff_y, cross, LoadPacked(src_normals + i))), dst_normals + i);
    }
    _mm256_zeroupper(); // Or the usual code after it runs slower
    DeformOneByOne(nodes, locators + i, src_normals + i, center, num_vertices - i, dst_positions + i, dst_normals + i);
}

/// Both the processor and the operating system (it has to save the bigger registers)
static bool CanUseAvx2()
{
#   ifdef _MSC_VER
    int info[4];
    __cpuid(info, 0);
    if (info[0] < 7)
        return false;

    __cpuid(info, 1);
    const int needed = (1 << 12) | (1 << 27) | (1 << 28); // FMA, OSXSAVE, AVX
    if ((info[2] & needed) != needed || (_xgetbv(0) & 6) != 6)
        return false;

    __cpuidex(info, 7, 0);
    return (info[1] & (1 << 5)) != 0; // AVX2
#   else
    return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma");
#   endif
}

#else

static bool CanUseAvx2() { return false; }
static const DeformFunction DeformEightAtOnce = &DeformOneByOne;

#endif // ROR_FLEXBODY_AVX2

void RoR::DeformFlexbody(NodeSB const* nodes, Locator_t const* locators, Vector3 const* src_normals, Vector3 const& center,
    size_t num_vertices, Vector3* dst_positions, Vector3* dst_normals)
{
    static const DeformFunction s_function = CanUseAvx2() ? DeformEightAtOnce : &DeformOneByOne;
    s_function(nodes, locators, src_normals, center, num_vertices, dst_positions, dst_normals);
}

AxisAlignedBox RoR::GetVertexBounds(Vector3 const* positions, size_t num_vertices)
{
    if (num_vertices == 0)
        return AxisAlignedBox::BOX_NULL;

    // 4 vertices side by side, compilers turn that into vector instructions
    static const size_t WIDTH = 12;
    float low[WIDTH], high[WIDTH];
    for (size_t k = 0; k < WIDTH; k++)
    {
        low[k] = high[k] = positions[0][k % 3];
    }
    const float* values = positions[0].ptr();
    const size_t num_values = num_vertices * 3;
    size_t i = 0;
    for (; i + WIDTH <= num_values; i += WIDTH)
    {
        for (size_t k = 0; k < WIDTH; k++)
        {
            const float value = values[i + k];
            low[k] = (value < low[k]) ? value : low[k];
            high[k] = (value > high[k]) ? value : high[k];
        }
    }
    for (; i < num_values; i++)
    {
        low[i % 3] = std::min(low[i % 3], values[i]);
        high[i % 3] = std::max(high[i % 3], values[i]);
    }

    Vector3 minimum(low), maximum(high);
    for (size_t k = 3; k < WIDTH; k += 3)
    {
        minimum.makeFloor(Vector3(low + k));
        maximum.makeCeil(Vector3(high + k));
    }
    return AxisAlignedBox(minimum, maximum);
}

std::vector<LocatorGroup> RoR::GetLocatorGroups(Locator_t const* locators, size_t num_vertices)
{
    std::map<std::tuple<NodeNum_t, NodeNum_t, NodeNum_t>, AxisAlignedBox> boxes;
    for (size_t i = 0; i < num_vertices; i++)
    {
        boxes[std::make_tuple(locators[i].ref, locators[i].nx, locators[i].ny)].merge(locators[i].coords);
    }
    std::vector<LocatorGroup> groups;
    groups.reserve(boxes.size());
    for (auto const& item : boxes)
    {
        groups.push_back({ std::get<0>(item.first), std::get<1>(item.first), std::get<2>(item.first), item.second.getCenter(), item.second.getHalfSize() });
    }
    return groups;
}

AxisAlignedBox RoR::GetGroupBounds(NodeSB const* nodes, std::vector<LocatorGroup> const& groups, Vector3 const& center)
{
    if (groups.empty())
        return AxisAlignedBox::BOX_NULL;

    Vector3 minimum(std::numeric_limits<float>::max()), maximum(-std::numeric_limits<float>::max());
    for (LocatorGroup const& group : groups)
    {
        Vector3 const& ref = nodes[group.ref].AbsPosition;
        const Vector3 diff_x = nodes[group.nx].AbsPosition - ref;
        const Vector3 diff_y = nodes[group.ny].AbsPosition - ref;
        const Vector3 cross = fast_normalise(diff_x.crossProduct(diff_y));
        Vector3 const& c = group.coords_center;
        Vector3 const& h = group.coords_half_size;
        for (int k = 0; k < 3; k++)
        {
            const float middle = ref[k] - center[k] + diff_x[k] * c.x + diff_y[k] * c.y + cross[k] * c.z;
            const float reach = std::abs(diff_x[k]) * h.x + std::abs(diff_y[k]) * h.y + std::abs(cross[k]) * h.z;
            minimum[k] = std::min(minimum[k], middle - reach);
            maximum[k] = std::max(maximum[k], middle + reach);
        }
    }
    // The quick square root is wrong by up to 0.2 %
    const Vector3 margin = (maximum - minimum) * 0.002f + Vector3(0.001f);
    return AxisAlignedBox(minimum - margin, maximum + margin);
}

const char* RoR::GetFlexbodyInstructionSet()
{
    return CanUseAvx2() ? "AVX2 and FMA, 8 vertices at once" : "no AVX2 and FMA, one vertex at a time";
}
