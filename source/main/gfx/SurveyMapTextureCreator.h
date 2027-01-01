/*
    This source file is part of Rigs of Rods
    Copyright 2005-2012 Pierre-Michel Ricordel
    Copyright 2007-2012 Thomas Fischer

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

#pragma once

#include "Application.h"
#include <OgreRenderTargetListener.h>

namespace RoR {

class SurveyMapTextureCreator : public Ogre::RenderTargetListener
{
public:

    SurveyMapTextureCreator(Ogre::Real terrain_height);
    ~SurveyMapTextureCreator();

    bool init(int res, int fsaa);
    void update(Ogre::Vector2 center, Ogre::Vector2 size);
    Ogre::TexturePtr convertTextureToStatic(const std::string& texName, const std::string& rgName);

protected:

    void preRenderTargetUpdate(const Ogre::RenderTargetEvent &evt);
    void postRenderTargetUpdate(const Ogre::RenderTargetEvent &evt);
    void createHydraxStandIn();
    void createRiverStandIn();
    void createTreeSymbols();
    void clearShadows();
    void hideMovingObjects(Ogre::SceneNode* node); //!< Whatever isn't part of the terrain, below this node
    void applyMapLighting();
    void restoreSceneLighting();

    Ogre::Real mTerrainHeight;
    Ogre::String mTextureName;

    Ogre::Camera* mCamera;
    Ogre::TexturePtr mTexture;
    Ogre::RenderTarget* mRttTex;

    // Hydrax can't render for the map camera (see preRenderTargetUpdate()) - a flat plane stands in for it.
    Ogre::ManualObject* mWaterPlane = nullptr;
    Ogre::MaterialPtr mWaterPlaneMat;
    bool mHydraxWasVisible = false;

    // The water of the rivers reflects the sky and lets the ground through, like the sea it is one colour on the map
    Ogre::ManualObject* mRivers = nullptr;
    Ogre::MaterialPtr mRiverMaterial;

    // The vegetation is only loaded around the player. On the map, each tree is a disc instead.
    Ogre::ManualObject* mTrees = nullptr;
    std::vector<Ogre::MaterialPtr> mTreeMaterials; //!< Edge and middle of each kind of tree

    std::vector<Ogre::MovableObject*> mHiddenObjects; //!< While the map is rendered: vehicles, characters, particles...

    // The map is lit the same at every time of day (see applyMapLighting()): the scene's lights, ambient light
    // and fog are swapped for a neutral daylight while the map renders.
    Ogre::Light* mMapLight = nullptr;
    std::vector<std::pair<Ogre::Light*, bool>> mSceneLights; //!< scene lights and their visibility during the map render
    Ogre::ColourValue mSavedAmbient;
    Ogre::FogMode mSavedFogMode = Ogre::FOG_NONE;
    Ogre::ColourValue mSavedFogColour;
    Ogre::Real mSavedFogDensity = 0.f, mSavedFogStart = 0.f, mSavedFogEnd = 0.f;
};

} // namespace RoR
