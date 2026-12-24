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
/// @brief The picture of tracks in soft ground.

#pragma once

#include "GroundDeformation.h"

#include <Ogre.h>
#include <RTShaderSystem/OgreRTShaderSystem.h>

#include <memory>
#include <unordered_map>
#include <vector>

namespace Ogre { class Terrain; class TerrainQuadTreeNode; }

namespace RoR {

class SkyXManager;

/// @addtogroup Gfx
/// @{

/// The terrain has a point every meter or two, much too coarse for tracks. Where there are any near the camera, fine meshes with a
/// point every 10 cm show the ground instead, and the pixels of the terrain are left out there. Both have the same material and,
/// around the tracks, the same shape: the patches reach a bit below the terrain, so there is no seam. Tracks in lying snow (`SnowTracks`) get their shape the same way.
///
/// There is one terrain at a time, and one object of this class with it. The shader side is in RoRLib_Ground.glsl and RoRLib_GroundSurface.glsl.
class GroundPatches
{
public:
    static bool IsSupported(); //!< The materials of maps can't do it, see `Terrn2Document::custom_material_name`

    GroundPatches();
    ~GroundPatches();

    void SetTerrain(Ogre::Terrain* page, GroundDeformation const* deformation);
    void SetEnabled(bool v) { m_is_enabled = v; } //!< Generate the materials again after it has changed
    bool IsEnabled() const { return m_is_enabled && !m_has_failed; }
    void NotifyHeightsEdited() { m_are_heights_edited = true; }
    void Update(Ogre::Vector3 const& camera_position, SkyXManager* sky); //!< Call it before the scene is rendered

    /// For the material of OGRE's terrain
    static void AddShaderStage(Ogre::RTShader::RenderState* render_state);

    /// What the shaders of both kinds of terrain materials need
    class ShaderInputs
    {
    public:
        bool AddTexture(Ogre::Pass* pass, int num_shadow_maps); //!< `false` = switched off, or no room for it
        void AddToVertexShader(Ogre::RTShader::ProgramSet* program_set);
        void AddToPixelShader(Ogre::RTShader::Program* program);
        void Update(Ogre::Renderable* renderable);

        Ogre::RTShader::ParameterPtr        vs_delta;
        Ogre::RTShader::UniformParameterPtr vs_is_patch, vs_area, vs_bounds;
        Ogre::RTShader::UniformParameterPtr ps_is_patch, ps_area, ps_bounds, ps_texture;
    private:
        int m_texture_unit = 0;
    };

private:
    static constexpr uint32_t PATCH_PARAMETER = 7102;   //!< Index of the custom parameter, see `LightReach::PARAMETER`
    static constexpr int TILE = GroundDeformation::TILE;
    static constexpr int SLOTS = 32;                //!< Tiles per side of the texture, a power of two. 205 m
    static constexpr int REACH = 15;                    //!< Tiles around the camera, more than GROUND_FADE_END
    static constexpr int LEVELS = 3;                    //!< Of detail

    class Patch;
    struct Slot
    {
        int64_t  key = 0;
        unsigned version = 0;                       //!< 0 = the texture is empty there
    };

    void UpdateTexture(int centre_x, int centre_z);
    void UpdatePatches(int centre_x, int centre_z, Ogre::Vector3 const& camera_position, SkyXManager* sky);
    bool IsPatchNeeded(int x, int z, SkyXManager* sky) const;
    void FillShape(Patch& patch) const;             //!< The ground of the map
    void FillDepths(Patch& patch, SkyXManager* sky, int level) const;
    void CreateSquares();
    void FindLeaves(Ogre::TerrainQuadTreeNode* node);
    void KeepDetailOfTerrain();                     //!< Below the patches

    Ogre::TexturePtr                 m_texture;
    Ogre::Vector4                    m_area = Ogre::Vector4(1.0e6f, 1.0e6f, 1.f, 0.f);  //!< Camera (X, Z), 1 / size
    Ogre::Vector4                    m_bounds = Ogre::Vector4::ZERO;                    //!< Corners (X, Z) of where patches can be
    Ogre::Terrain*                   m_terrain = nullptr;
    GroundDeformation const*         m_deformation = nullptr;
    std::vector<Slot>                m_slots;
    std::vector<uint16_t>            m_pixels;
    std::unordered_map<int64_t, std::unique_ptr<Patch>> m_patches;
    std::vector<std::vector<uint16_t>> m_squares[LEVELS]; //!< Indices, a square is as long as one step of the level
    std::vector<Ogre::TerrainQuadTreeNode*> m_leaves;     //!< Of the terrain
    bool                             m_is_enabled = false;
    bool                             m_has_failed = false;
    bool                             m_are_heights_edited = false;
};

/// @} // addtogroup Gfx

} // namespace RoR
