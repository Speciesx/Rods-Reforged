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
/// @brief Draws the plain objects of the map together instead of one by one.

#pragma once

#include "ForwardDeclarations.h"

#include <Ogre.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

/// Everything of a square field of the map which has the same material is one draw call. The fields come in several sizes: small ones
/// nearby, as most of them are outside of the picture, and larger ones in the distance, where hundreds of small ones would be seen.
/// The larger ones are made of the simpler meshes which the objects have for this distance ('_clod_', '_lod' or made by OGRE).
class StaticObjectFields
{
public:
    StaticObjectFields();
    ~StaticObjectFields();

    /// Takes an entity over, it leaves the scene in `Build()`
    /// @return False if OGRE can't put it together with others, it's still in the scene then
    bool Add(TerrainEditorObject* object, Ogre::Entity* entity);
    void Build();                                                                       //!< Puts everything together that was added since the last call
    void Update(Ogre::Vector3 const& camera_position, float view_distance);             //!< Each frame, chooses what's in the scene
    void ShowAll();                                                                     //!< In full detail, until the next `Update()`
    void Remove(TerrainEditorObject* object);                                           //!< Its entities are back in the scene
    void Find(Ogre::Ray const& ray, std::vector<std::pair<Ogre::Real, Ogre::MovableObject*>>& results) const;
    void Queue(Ogre::Camera* camera, Ogre::RenderQueue* queue, Ogre::VisibleObjectsBoundsInfo* bounds); //!< In full detail

private:
    struct Member
    {
        TerrainEditorObject* object;
        Ogre::Entity*        entity;
        Ogre::SceneNode*     parent_node; //!< Where the node of the object goes when it leaves the field
    };
    struct Field
    {
        Ogre::StaticGeometry* geometry = nullptr; //!< One region. Null for a large field: the smaller ones are always drawn
        Ogre::AxisAlignedBox  bounds;
        std::vector<Member>   members;            //!< Only of the smallest fields
        std::vector<Field*>   parts;              //!< The smaller fields inside of it
        bool                  is_in_scene = false;
        bool                  is_far = false;     //!< Drawn instead of its parts
        bool                  is_new = true;      //!< Has to be built
    };
    typedef std::pair<int, int> FieldIndex;
    typedef std::map<FieldIndex, Field> FieldMap;
    typedef std::pair<int, bool> LayerKey; //!< Rendering distance (0 = unlimited), casts shadows
    typedef std::vector<FieldMap> Layer;   //!< Per field size, the smallest first

    /// Copy of a mesh as it looks from some distance, in the main memory. Reading the one on the graphics card for each object takes ages
    struct Source;

    Field&         GetField(Layer& layer, size_t size, FieldIndex const& index);
    void           BuildField(LayerKey const& key, size_t size, Field& field);
    bool           BuildGeometry(LayerKey const& key, size_t size, Field& field, std::vector<Member const*> const& members);
    void           DestroyGeometry(Field& field);
    void           UpdateField(LayerKey const& key, size_t size, Field& field, Ogre::Vector3 const& camera_position, float view_distance);
    void           SetInScene(Field& field, bool is_in_scene);
    void           HideParts(Field& field);
    void           CollectMembers(Field const& field, std::vector<Member const*>& members) const;
    Source const&  GetSource(Ogre::Entity* entity, float scale, float distance);
    static void    ReturnToScene(Member const& member);
    static unsigned short GetLodIndex(Ogre::MeshPtr const& mesh, float scale, float distance);

    static std::string FindObstacle(Ogre::MeshPtr const& mesh);

    std::map<LayerKey, Layer>                      m_layers;
    Ogre::DefaultHardwareBufferManagerBase         m_memory;    //!< Has to outlive the sources
    std::map<std::string, std::unique_ptr<Source>> m_sources;   //!< Only while building
    std::map<std::string, std::string>             m_obstacles; //!< By mesh. Why it has to stay an entity, empty if it hasn't
    size_t                                         m_num_bytes = 0; //!< Built by the last `Build()`, for the log
    int                                            m_next_id = 0;
};

/// @} // addtogroup Terrain

} // namespace RoR
