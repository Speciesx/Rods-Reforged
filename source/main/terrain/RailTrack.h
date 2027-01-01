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
/// @brief Shapes of the rail pieces shipped with the game.

#pragma once

#include <OgreQuaternion.h>
#include <OgreVector.h>

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

/// An end of a rail piece in the piece's own frame (X, Z horizontal, the top of the rails is at 0)
struct RailEnd
{
    float x, z;
    float heading; //!< Degrees, outward; 0 is +X, 90 is -Z
};

/// Centre line of a track on top of the rails, in world space. Straight between the points
typedef std::vector<Ogre::Vector3> RailTrack;

/// By .odef name
std::map<std::string, std::vector<RailEnd>> const& GetRailPieces();

/// Straight pieces and curves; the moving parts of a turnout and the end of a track aren't something to drive across
bool IsPlainTrack(std::string const& odef_name);

/// Of plain track
RailTrack MakeRailTrack(std::string const& odef_name, Ogre::Vector3 const& position, Ogre::Quaternion const& orientation);

/// Of any piece; turnouts have two
std::vector<RailTrack> MakeRailTracks(std::string const& odef_name, Ogre::Vector3 const& position, Ogre::Quaternion const& orientation);

/// In world space
struct WorldRailEnd
{
    Ogre::Vector3 position;
    Ogre::Vector3 direction; //!< Outward
};
std::vector<WorldRailEnd> GetRailEnds(std::string const& odef_name, Ogre::Vector3 const& position, Ogre::Quaternion const& orientation);

const char* const TURNOUT_LEFT = "rail1tPnt190r634dL";
const char* const TURNOUT_RIGHT = "rail1tPnt190r634dR";
/// The moving rails and the lever of a turnout, at the same place; empty for other pieces. On foot beside it, the first two command keys set it
std::string GetSwitchName(std::string const& odef_name);
bool IsSwitch(std::string const& vehicle_name);

/// Where something stands on a track
struct TrackPlace
{
    Ogre::Vector3 position;
    Ogre::Vector3 direction; //!< Along the track, one way or the other
};

/// For something rigid like a train: the nearest place where the track is straight for some meters to both sides; the nearest one at all if there is none around
/// @param get_target Where to search, for tracks at this height
/// @param range From the target to the track, seen from above
bool FindStraightTrack(std::vector<RailTrack> const& tracks, std::function<Ogre::Vector3(float height)> const& get_target, float range, TrackPlace& place);

/// What stands at the position, turned in the direction, is on rails; not just beside or across them
bool FindTrackUnder(std::vector<RailTrack> const& tracks, Ogre::Vector3 const& position, Ogre::Vector3 const& direction, TrackPlace& place);

/// For `TerrainEditorObject::rotation`; the X axis points along the direction
Ogre::Vector3 GetTrackRotation(Ogre::Vector3 const& direction);

/// @} // addtogroup Terrain

} // namespace RoR
