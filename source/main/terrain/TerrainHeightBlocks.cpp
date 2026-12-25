/*
    This source file is part of Rigs of Rods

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

#include "TerrainHeightBlocks.h"

#include <algorithm>
#include <cmath>
#include <limits>

using namespace RoR;

void TerrainHeightBlocks::Clear()
{
    m_ranges.clear();
    m_num_below.clear();
    m_blocks = 0;
}

void TerrainHeightBlocks::Build(TerrainHeightGrid const& grid)
{
    this->Clear();
    if (grid.heights == nullptr || grid.size < 2)
        return;

    const int quads = grid.size - 1;
    const int per_block = (quads + MAX_BLOCKS - 1) / MAX_BLOCKS;
    const int margin = static_cast<int>(std::ceil(MARGIN / grid.spacing));
    m_blocks = (quads + per_block - 1) / per_block;
    m_block_size = per_block * grid.spacing;
    m_size = quads * grid.spacing;
    m_min_x = grid.first_x;
    m_min_z = grid.first_z - m_size;
    m_ranges.assign(static_cast<size_t>(m_blocks) * m_blocks, { std::numeric_limits<float>::max(), -std::numeric_limits<float>::max() });
    for (int block_z = 0; block_z < m_blocks; block_z++)
    {
        const int first_row = std::max(quads - (block_z + 1) * per_block - margin, 0);
        const int last_row = std::min(quads - block_z * per_block + margin, quads);
        for (int row = first_row; row <= last_row; row++)
        {
            const float* heights = grid.heights + static_cast<size_t>(row) * grid.size;
            for (int block_x = 0; block_x < m_blocks; block_x++)
            {
                Range& range = m_ranges[static_cast<size_t>(block_z) * m_blocks + block_x];
                const auto found = std::minmax_element(heights + std::max(block_x * per_block - margin, 0),
                    heights + std::min((block_x + 1) * per_block + margin, quads) + 1);
                range.min = std::min(range.min, *found.first);
                range.max = std::max(range.max, *found.second);
            }
        }
    }
    this->SetLevel(m_level);
}

TerrainHeightBlocks::Range const* TerrainHeightBlocks::Find(float x, float z) const
{
    const float in_x = x - m_min_x, in_z = z - m_min_z;
    if (m_ranges.empty() || !(in_x > MARGIN && in_z > MARGIN && in_x < m_size - MARGIN && in_z < m_size - MARGIN)) // Also for NaN
        return nullptr;

    const int column = std::min(static_cast<int>(in_x / m_block_size), m_blocks - 1);
    const int row = std::min(static_cast<int>(in_z / m_block_size), m_blocks - 1);
    return &m_ranges[static_cast<size_t>(row) * m_blocks + column];
}

void TerrainHeightBlocks::SetLevel(float level)
{
    m_level = level;
    if (m_ranges.empty())
        return;

    const size_t width = static_cast<size_t>(m_blocks) + 1;
    m_num_below.assign(width * width, 0);
    for (int row = 0; row < m_blocks; row++)
    {
        uint32_t in_row = 0;
        for (int column = 0; column < m_blocks; column++)
        {
            in_row += (m_ranges[static_cast<size_t>(row) * m_blocks + column].min < level) ? 1 : 0;
            m_num_below[(row + 1) * width + column + 1] = m_num_below[row * width + column + 1] + in_row;
        }
    }
}

bool TerrainHeightBlocks::ReachesBelow(float min_x, float min_z, float max_x, float max_z) const
{
    if (m_ranges.empty() || !(min_x >= m_min_x && min_z >= m_min_z && max_x <= m_min_x + m_size && max_z <= m_min_z + m_size))
        return true;

    auto get_block = [this](float distance) { return std::clamp(static_cast<int>(std::floor(distance / m_block_size)), 0, m_blocks - 1); };
    const size_t first_column = get_block(min_x - m_min_x - m_block_size), last_column = get_block(max_x - m_min_x + m_block_size) + 1;
    const size_t first_row = get_block(min_z - m_min_z - m_block_size), last_row = get_block(max_z - m_min_z + m_block_size) + 1;
    const size_t width = static_cast<size_t>(m_blocks) + 1;
    return m_num_below[last_row * width + last_column] + m_num_below[first_row * width + first_column]
        != m_num_below[first_row * width + last_column] + m_num_below[last_row * width + first_column];
}
