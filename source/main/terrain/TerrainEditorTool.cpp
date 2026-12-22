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

#include "TerrainEditorTool.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

using namespace RoR;

const float TerrainBrush::RADIUS_MIN = 2.f;
const float TerrainBrush::RADIUS_MAX = 200.f;

static const size_t UNDO_STEPS_MAX = 200;

static float LatticeValue(int x, int z)
{
    uint32_t h = static_cast<uint32_t>(x) * 73856093u ^ static_cast<uint32_t>(z) * 19349663u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return (h & 0xFFFF) / 65535.f;
}

static float ValueNoise(float x, float z)
{
    const int x0 = static_cast<int>(std::floor(x));
    const int z0 = static_cast<int>(std::floor(z));
    const float fx = x - x0;
    const float fz = z - z0;
    const float a = LatticeValue(x0, z0) * (1.f - fx) + LatticeValue(x0 + 1, z0) * fx;
    const float b = LatticeValue(x0, z0 + 1) * (1.f - fx) + LatticeValue(x0 + 1, z0 + 1) * fx;
    return a * (1.f - fz) + b * fz;
}

float TerrainBrush::GetWeight(Ogre::Vector3 const& center, float world_x, float world_z) const
{
    const float dx = world_x - center.x;
    const float dz = world_z - center.z;
    const float distance = (shape == TerrainBrushShape::SQUARE)
        ? std::max(std::abs(dx), std::abs(dz)) / radius
        : std::sqrt(dx * dx + dz * dz) / radius;
    if (distance >= 1.f)
        return 0.f;

    float weight = 1.f;
    const float inner = 1.f - softness;
    if (distance > inner)
    {
        const float t = (1.f - distance) / (1.f - inner);
        weight = t * t * (3.f - 2.f * t);
    }

    if (shape == TerrainBrushShape::NOISE)
    {
        const float cell = std::max(radius * 0.25f, 1.f);
        weight *= ValueNoise(world_x / cell, world_z / cell);
    }
    return weight;
}

struct TerrainEditHistory::GroupCommand: public TerrainEditCommand
{
    void Undo() override
    {
        for (auto it = commands.rbegin(); it != commands.rend(); ++it) { (*it)->Undo(); }
    }
    void Redo() override
    {
        for (auto& command : commands) { command->Redo(); }
    }

    std::vector<std::unique_ptr<TerrainEditCommand>> commands;
};

void TerrainEditHistory::BeginGroup()
{
    m_group_depth++;
}

void TerrainEditHistory::EndGroup()
{
    m_group_depth--;
    if (m_group_depth > 0 || m_group.empty())
        return;

    auto group = std::make_unique<GroupCommand>();
    group->commands = std::move(m_group);
    m_group.clear();
    this->Push(std::move(group));
}

void TerrainEditHistory::Push(std::unique_ptr<TerrainEditCommand> command)
{
    if (m_group_depth > 0)
    {
        m_group.push_back(std::move(command));
        return;
    }

    command->id = m_next_id++;
    m_redo.clear();
    m_undo.push_back(std::move(command));
    if (m_undo.size() > UNDO_STEPS_MAX)
    {
        m_base_id = m_undo.front()->id;
        m_undo.erase(m_undo.begin());
    }
}

bool TerrainEditHistory::Undo()
{
    if (m_undo.empty())
        return false;

    m_undo.back()->Undo();
    m_redo.push_back(std::move(m_undo.back()));
    m_undo.pop_back();
    return true;
}

bool TerrainEditHistory::Redo()
{
    if (m_redo.empty())
        return false;

    m_redo.back()->Redo();
    m_undo.push_back(std::move(m_redo.back()));
    m_redo.pop_back();
    return true;
}

int TerrainEditHistory::GetUnsavedCount() const
{
    if (!this->HasUnsavedChanges())
        return 0;

    // The saved state is either behind us (undo stack) or ahead of us (redo stack)
    for (size_t i = 0; i < m_redo.size(); i++)
    {
        if (m_redo[m_redo.size() - 1 - i]->id == m_saved_id)
            return static_cast<int>(i) + 1;
    }
    int count = 0;
    for (auto it = m_undo.rbegin(); it != m_undo.rend() && (*it)->id != m_saved_id; ++it)
    {
        count++;
    }
    return std::max(count, 1);
}

void TerrainEditHistory::RevertToSaved()
{
    const bool saved_is_ahead = std::any_of(m_redo.begin(), m_redo.end(),
        [this](std::unique_ptr<TerrainEditCommand> const& c) { return c->id == m_saved_id; });
    while (this->HasUnsavedChanges())
    {
        // If the saved state fell out of the history, this goes back as far as possible
        if (!(saved_is_ahead ? this->Redo() : this->Undo()))
            break;
    }
}
