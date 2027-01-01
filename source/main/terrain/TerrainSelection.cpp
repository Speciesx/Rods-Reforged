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

#include "TerrainSelection.h"

#include <algorithm>

using namespace RoR;

static bool IsSame(TerrainSelection::Object const& a, TerrainSelection::Object const& b) { return a.object == b.object; }
static bool IsSame(TerrainSelection::Tree const& a, TerrainSelection::Tree const& b) { return a.id == b.id; }
static bool IsSame(TerrainSelection::RoadPiece const& a, TerrainSelection::RoadPiece const& b) { return a.handle == b.handle; }
static bool IsSame(TerrainRiverBuilder::RiverPtr const& a, TerrainRiverBuilder::RiverPtr const& b) { return a == b; }

template <typename T> static void AddMembers(std::vector<T>& members, std::vector<T> const& others, bool is_toggle)
{
    for (T const& other : others)
    {
        const auto found = std::find_if(members.begin(), members.end(), [&other](T const& member) { return IsSame(member, other); });
        if (found == members.end())
            members.push_back(other);
        else if (is_toggle)
            members.erase(found);
    }
}

void TerrainSelection::Add(TerrainSelection const& other)
{
    AddMembers(objects, other.objects, /*is_toggle:*/false);
    AddMembers(trees, other.trees, /*is_toggle:*/false);
    AddMembers(road_pieces, other.road_pieces, /*is_toggle:*/false);
    AddMembers(waters, other.waters, /*is_toggle:*/false);
}

void TerrainSelection::Toggle(TerrainSelection const& other)
{
    AddMembers(objects, other.objects, /*is_toggle:*/true);
    AddMembers(trees, other.trees, /*is_toggle:*/true);
    AddMembers(road_pieces, other.road_pieces, /*is_toggle:*/true);
    AddMembers(waters, other.waters, /*is_toggle:*/true);
}
