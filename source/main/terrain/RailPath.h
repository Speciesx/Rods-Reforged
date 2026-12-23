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
/// @file
/// @brief Where a railway goes on from its end: smoothly, with curves which aren't tighter than allowed.

#pragma once

#include <OgreVector.h>

#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

/// X, Z. The track runs from `start` in the direction `heading` to `target`
struct RailPath
{
    std::vector<Ogre::Vector2> corners; //!< Between start and target, each one is rounded
    Ogre::Vector2 target = Ogre::Vector2::ZERO;
    bool          is_wanted_target = true; //!< Else that one would need a tighter curve
};

struct RailCurve
{
    float radius;
    bool  has_transitions;
};

/// As close as possible to the wanted target, at the same distance
/// @param heading Zero if the track begins here, then it's straight
RailPath FindRailPath(Ogre::Vector2 const& start, Ogre::Vector2 const& heading, Ogre::Vector2 const& target, RailCurve const& curve);

/// To the end of another track
/// @param target_heading The direction in which the track goes on there
/// @return False if there isn't enough room
bool FindRailPath(Ogre::Vector2 const& start, Ogre::Vector2 const& heading, Ogre::Vector2 const& target, Ogre::Vector2 const& target_heading,
    RailCurve const& curve, RailPath& path);

/// Of the arc which would lead there; 0 if it's straight ahead
float GetNeededRadius(Ogre::Vector2 const& start, Ogre::Vector2 const& heading, Ogre::Vector2 const& target);

/// @} // addtogroup Terrain

} // namespace RoR
