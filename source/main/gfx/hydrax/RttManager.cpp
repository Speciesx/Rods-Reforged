/*
--------------------------------------------------------------------------------
This source file is part of Hydrax.
Visit ---

Copyright (C) 2008 Xavier Verguín González <xavierverguin@hotmail.com>
                                           <xavyiy@gmail.com>

This program is free software; you can redistribute it and/or modify it under
the terms of the GNU Lesser General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.

This program is distributed in the hope that it will be useful, but WITHOUT
ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
FOR A PARTICULAR PURPOSE. See the GNU Lesser General Public License for more details.

You should have received a copy of the GNU Lesser General Public License along with
this program; if not, write to the Free Software Foundation, Inc., 59 Temple
Place - Suite 330, Boston, MA 02111-1307, USA, or go to
http://www.gnu.org/copyleft/lesser.txt.
--------------------------------------------------------------------------------
*/

#pragma warning(disable:4267)

#include "RttManager.h"

#include "Hydrax.h"
#include "CameraCulling.h"

#include <algorithm>
#include <cmath>

#define _def_Hydrax_Reflection_Rtt_Name        "HydraxReflectionMap"
#define _def_Hydrax_Refraction_Rtt_Name        "HydraxRefractionMap"
#define _def_Hydrax_Depth_Rtt_Name             "HydraxDepthMap"
#define _def_Hydrax_Depth_Reflection_Rtt_Name  "HydraxDepthReflectionMap"
#define _def_Hydrax_API_Rtt_Name               "HydraxAPIMap"
#define _def_Hydrax_GPU_Normal_Map_Rtt_Name    "HydraxNormalMap"

namespace Hydrax
{
	/// RoR: without the clip plane, everything on the shore would be drawn, too. This leaves out what lies completely above it.
	class RttManager::BelowWaterCulling : public RoR::CameraCulling
	{
	public:
		void begin(Hydrax* h)
		{
			if (h->_isCurrentFrameUnderwater())
				return;

			mMaxHeight = h->getPosition().y + h->getPlanesError();
			this->Begin(h->getCamera());
		}

	protected:
		bool IsWanted(const Ogre::AxisAlignedBox& bound) const override { return bound.getMinimum().y < mMaxHeight; }

	private:
		Ogre::Real mMaxHeight = 0;
	};

	/// RoR: leaves out what can't be seen in the water, because there is land where it would be mirrored. That's most of an island.
	class RttManager::ReflectionCulling : public RoR::CameraCulling
	{
	public:
		/// Before the camera is mirrored
		void begin(Hydrax* h)
		{
			mHydrax = h;
			mPosition = h->getCamera()->getDerivedPosition();
			mHeight = mPosition.y - h->getPosition().y;
			const Ogre::Real MIN_HEIGHT = 1.0f; // The waves are too close to the camera
			if (h->_isCurrentFrameUnderwater() || !h->getWaterAreaFunction() || mHeight < MIN_HEIGHT)
				return;

			// The waves shift the picture. Relative to its size, which is about one meter in a distance of one meter.
			const Ogre::Real STEEP_WAVE = 0.5f;
			mShift = h->getNormalDistortion() * STEEP_WAVE;
			this->Begin(h->getCamera());
		}

	protected:
		bool IsWanted(const Ogre::AxisAlignedBox& bound) const override
		{
			const Ogre::Real Water = mHydrax->getPosition().y;
			if (bound.getMaximum().y < Water - mHydrax->getPlanesError())
				return false;

			// The way from the camera to the mirrored corner goes through the surface at this place. In between, straight lines stay straight.
			const Ogre::Real FAR_AWAY = 1.0e6f;
			Ogre::Vector2 AreaMin(FAR_AWAY, FAR_AWAY), AreaMax(-FAR_AWAY, -FAR_AWAY);
			for (const Ogre::Vector3& Corner : bound.getAllCorners())
			{
				const Ogre::Real Above = std::max<Ogre::Real>(Corner.y - Water, 0);
				const Ogre::Vector2 Way = Ogre::Vector2(Corner.x - mPosition.x, Corner.z - mPosition.z) * (mHeight / (mHeight + Above));
				const Ogre::Real Distance = std::max<Ogre::Real>(Way.length(), 0.01f);
				const Ogre::Real Shift = mShift * std::sqrt(Distance * Distance + mHeight * mHeight); // Sideways
				const Ogre::Real Rest = mHeight - mShift * Distance;
				const Ogre::Real Farthest = (Rest > 0.001f * mHeight) ? mHeight / Rest * (Distance + mShift * mHeight) : FAR_AWAY; // Up in the picture
				const Ogre::Real Nearest = std::max<Ogre::Real>(mHeight * (Distance - mShift * mHeight) / (mHeight + mShift * Distance), 0); // Down
				for (Ogre::Real Length : { Nearest, Farthest })
				{
					const Ogre::Vector2 Place = Ogre::Vector2(mPosition.x, mPosition.z) + Way * (Length / Distance);
					const Ogre::Real Sideways = Shift * std::max<Ogre::Real>(Length / Distance, 1);
					AreaMin.makeFloor(Place - Sideways);
					AreaMax.makeCeil(Place + Sideways);
				}
			}
			return mHydrax->getWaterAreaFunction()(AreaMin.x, AreaMin.y, AreaMax.x, AreaMax.y);
		}

	private:
		Hydrax* mHydrax = nullptr;
		Ogre::Vector3 mPosition = Ogre::Vector3::ZERO;
		Ogre::Real mHeight = 0; ///< Above the water
		Ogre::Real mShift = 0;
	};

	/// RoR: draws solid objects with the depth material. The render queue asks for each one which is in the picture: going through
	/// all entities of the map before took longer than drawing. Others (trees, particles) have their own shaders for their shape.
	class RttManager::DepthMaterials : public Ogre::RenderQueue::RenderableListener, public Ogre::MaterialManager::Listener
	{
	public:
		void begin(Hydrax* h, Ogre::Viewport* viewport)
		{
			mHydrax = h;
			mScheme = viewport->getMaterialScheme();
			const Ogre::MaterialPtr Material = h->getMaterialManager()->getMaterial(MaterialManager::MAT_DEPTH);
			Material->load();
			mTechnique = Material->getTechnique(0);
			mWater = h->getMesh()->getEntity()->getSubEntity(0); // Has its own material if it's in this picture at all
			mHydrax->getSceneManager()->getRenderQueue()->setRenderableListener(this);
			Ogre::MaterialManager::getSingleton().addListener(this, mScheme);
		}
		void end()
		{
			mHydrax->getSceneManager()->getRenderQueue()->setRenderableListener(nullptr);
			Ogre::MaterialManager::getSingleton().removeListener(this, mScheme);
		}

		// Ogre::RenderQueue::RenderableListener
		bool renderableQueued(Ogre::Renderable* rend, Ogre::uint8 groupID, Ogre::ushort priority, Ogre::Technique** ppTech, Ogre::RenderQueue* pQueue) override
		{
			if (_isSolidObject(rend))
			{
				*ppTech = mTechnique;
			}
			return true;
		}

		// Ogre::MaterialManager::Listener
		/// Before that. Without an answer, the shader generator would create shaders for the usual look, which are never used.
		Ogre::Technique* handleSchemeNotFound(unsigned short schemeIndex, const Ogre::String& schemeName, Ogre::Material* originalMaterial,
			unsigned short lodIndex, const Ogre::Renderable* rend) override
		{
			// Batched objects look for their technique without telling who they are, only they do
			if (rend != nullptr && !_isSolidObject(rend))
				return nullptr;

			// The render queue only prepared it. OGRE wouldn't compile it again once the shader generator has changed it for the picture
			originalMaterial->load();
			return mTechnique;
		}

	private:
		bool _isSolidObject(const Ogre::Renderable* rend) const
		{
			return rend != mWater
				&& (dynamic_cast<const Ogre::SubEntity*>(rend) != nullptr || dynamic_cast<const Ogre::StaticGeometry::GeometryBucket*>(rend) != nullptr);
		}

		Hydrax* mHydrax = nullptr;
		Ogre::String mScheme;
		Ogre::Technique* mTechnique = nullptr;
		const Ogre::Renderable* mWater = nullptr;
	};

	RttManager::RttManager(Hydrax *h)
		: mHydrax(h)
		, mPlanesSceneNode(0)
		, mReflectionDisplacementError(0.5f)
		, mBelowWaterCulling(new BelowWaterCulling())
		, mReflectionCulling(new ReflectionCulling())
		, mDepthMaterials(new DepthMaterials())
	{
		Ogre::String RttNames[6] = 
		    {_def_Hydrax_Reflection_Rtt_Name,
			 _def_Hydrax_Refraction_Rtt_Name,
			 _def_Hydrax_Depth_Rtt_Name,
			 _def_Hydrax_Depth_Reflection_Rtt_Name,
			 _def_Hydrax_API_Rtt_Name,
		     _def_Hydrax_GPU_Normal_Map_Rtt_Name};

		for (int k = 0; k < 6; k++)
		{
			mPlanes[k] = static_cast<Ogre::MovablePlane*>(NULL);
			mTextures[k].reset();
			mRttOptions[k].Name  = RttNames[k];
			mRttOptions[k].Size_ = Size(0);
			mRttOptions[k].NumberOfChannels_ = NOC_3;
			mRttOptions[k].BitsPerChannel_ = BPC_8;
		}

		mReflectionListener.mRttManager = this;
		mReflectionListener.mCReflectionQueueListener.mRttManager = this;
		mReflectionListener.mCReflectionQueueListener.mActive = false;
		mRefractionListener.mRttManager = this;
		mDepthListener.mRttManager = this;
		mDepthReflectionListener.mRttManager = this;
		mDepthReflectionListener.mRttManager = this;
		mGPUNormalMapListener.mRttManager = this;
	}

	RttManager::~RttManager()
	{
		removeAll();
	}

	void RttManager::initialize(const RttType& Rtt)
	{
		if (!mPlanesSceneNode)
		{
			mPlanesSceneNode = mHydrax->getSceneManager()->getRootSceneNode()->createChildSceneNode();
			mHydrax->getSceneManager()->addRenderQueueListener(&mReflectionListener.mCReflectionQueueListener);
		}

		switch(Rtt)
		{
		    case RTT_REFLECTION:
			{
				const Ogre::Vector3& WC = mHydrax->getWaterColor();

				bool RenderSkyBox = !mHydrax->_isCurrentFrameUnderwater();

				_initializeRtt(Rtt, Ogre::Vector3::UNIT_Y, Ogre::ColourValue(WC.x, WC.y, WC.z), RenderSkyBox, &mReflectionListener);
			}
			break;

			case RTT_REFRACTION:
			{
				const Ogre::Vector3& WC = mHydrax->getWaterColor();

				bool RenderSkyBox = mHydrax->_isCurrentFrameUnderwater();

				_initializeRtt(Rtt, Ogre::Vector3::NEGATIVE_UNIT_Y, Ogre::ColourValue(WC.x, WC.y, WC.z), RenderSkyBox, &mRefractionListener);
			}
			break;

			case RTT_DEPTH:
			{
				_initializeRtt(Rtt, Ogre::Vector3::NEGATIVE_UNIT_Y, Ogre::ColourValue::Black, false, &mDepthListener, "HydraxDepth", false);
			}
			break;

			case RTT_DEPTH_REFLECTION:
			{
				_initializeRtt(Rtt, Ogre::Vector3::NEGATIVE_UNIT_Y, Ogre::ColourValue::Black, false, &mDepthReflectionListener, "HydraxDepth", false);
			}
			break;

			case RTT_GPU_NORMAL_MAP:
			{
				_initializeRtt(Rtt, Ogre::Vector3::NEGATIVE_UNIT_Y, Ogre::ColourValue(0.5,1,0.5), false, &mGPUNormalMapListener, "", false);
			}
			break;
		}
	}

	void RttManager::setActive(RttType Rtt, bool Active)
	{
		Ogre::TexturePtr &Tex = mTextures[Rtt];

		if (Tex && Tex->isLoaded() && (Tex->getUsage() & Ogre::TU_RENDERTARGET))
		{
			Tex->getBuffer()->getRenderTarget()->setActive(Active);
		}
	}

	void RttManager::remove(const RttType& Rtt)
	{
		Ogre::TexturePtr &Tex = mTextures[Rtt];

		if (Tex)
		{
			// RoR: the texture can already be unloaded (removed by name from the TextureManager while a material
			// still holds it) - then its render target is gone and must not be touched.
			if (Tex->isLoaded() && (Tex->getUsage() & Ogre::TU_RENDERTARGET))
			{
				Ogre::RenderTarget* RT = Tex->getBuffer()->getRenderTarget();
				if (RT)
				{
					RT->removeAllListeners();
					RT->removeAllViewports();
				}
				// Free the GPU texture and its render target now, while its name is still unique. A material
				// (e.g. the underwater one) can still hold the texture: removed from the TextureManager it lives on,
				// and initialize() creates a new texture with the same name. The render system keeps render targets
				// by name - the new one was not registered (duplicate name), and when the material released the old
				// texture later, destroyRenderTarget(name) detached the wrong one. Crash after diving in and out a
				// few times quickly (all render systems; seen in D3D9RenderSystem::detachRenderTargetImpl()).
				Tex->unload();
			}
			else
			{
				Ogre::LogManager::getSingleton().logMessage("[Hydrax] RttManager::remove(" + mRttOptions[Rtt].Name + "): texture not loaded, skipping render target cleanup");
			}

			Ogre::TextureManager::getSingleton().remove(mRttOptions[Rtt].Name);
			Ogre::MeshManager::getSingleton().remove(mRttOptions[Rtt].Name + "ClipPlane");

			Tex.reset();
			if (mPlanes[Rtt]->getParentSceneNode())
			{
				mPlanes[Rtt]->getParentSceneNode()->detachObject(mPlanes[Rtt]);
			}
			delete mPlanes[Rtt];
			mPlanes[Rtt] = static_cast<Ogre::MovablePlane*>(NULL);
		}

		// Check it to avoid any possible problem(texture initializated by createTextureUnit(Name..))
		if (Ogre::TextureManager::getSingleton().resourceExists(mRttOptions[Rtt].Name))
		{
			Ogre::TextureManager::getSingleton().remove(mRttOptions[Rtt].Name);
		}
	}

	void RttManager::removeAll()
	{
		for (int k = 0; k < 6; k++)
		{
			remove(static_cast<RttType>(k));
		}

	    if (mPlanesSceneNode)
		{
			mPlanesSceneNode->detachAllObjects();
            mPlanesSceneNode->getParentSceneNode()->removeAndDestroyChild(mPlanesSceneNode);
			mPlanesSceneNode = 0;

			// Added together with mPlanesSceneNode in initialize(): without this, every removeAll()/initialize() cycle
			// (hide/show water, map change) registered one more listener, and a deleted Hydrax left a dangling one.
			mHydrax->getSceneManager()->removeRenderQueueListener(&mReflectionListener.mCReflectionQueueListener);
		}
	}

	void RttManager::_initializeRtt(const RttType& Rtt,                        const Ogre::Vector3& PlaneNormal, 
			                        const Ogre::ColourValue& BackgroundColour, const bool& RenderSky, 
									Ogre::RenderTargetListener* RTListener,    const Ogre::String& MaterialScheme, 
									const bool& ShadowsEnabled)
	{
		remove(Rtt);

		mPlanes[Rtt] = new Ogre::MovablePlane(mRttOptions[Rtt].Name + "Plane");
		
		mPlanes[Rtt]->d = 0;
		mPlanes[Rtt]->normal = PlaneNormal;

		Ogre::MeshManager::getSingleton().
			createPlane(mRttOptions[Rtt].Name + "ClipPlane", Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME,
                        *mPlanes[Rtt],
                        mHydrax->getMesh()->getSize().Width,mHydrax->getMesh()->getSize().Height, // PG grid.. <-- look into
                        10,10, true, 1,5,5, Ogre::Vector3::UNIT_Z);

		mPlanes[Rtt]->setCastShadows(false);
		mPlanesSceneNode->attachObject(mPlanes[Rtt]);

		Size TSize = mRttOptions[Rtt].Size_;

		if (TSize.Width == 0 || TSize.Height == 0)
		{
			TSize.Width = mHydrax->getViewport()->getActualWidth();
			TSize.Height = mHydrax->getViewport()->getActualHeight();
		}

		mTextures[Rtt] = Ogre::TextureManager::getSingleton()
			.createManual(mRttOptions[Rtt].Name,
                          Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME,
                          Ogre::TEX_TYPE_2D,
                          TSize.Width, 
						  TSize.Height, 
						  0,
						  getPixelFormat(Rtt),
                          Ogre::TU_RENDERTARGET);

        Ogre::RenderTarget* RT_Texture = mTextures[Rtt]->getBuffer()->getRenderTarget();
            
        Ogre::Viewport *RT_Texture_Viewport = RT_Texture->addViewport(mHydrax->getCamera());
        RT_Texture_Viewport->setClearEveryFrame(true);
        RT_Texture_Viewport->setBackgroundColour(BackgroundColour);
        RT_Texture_Viewport->setOverlaysEnabled(false);
		// The water RTTs don't draw the shadow maps again, their scene uses those of the main view. They share its camera: drawn
		// again (with the custom clip plane), the shadows of the main view would break, and it'd cost 3 extra PSSM passes per RTT.
		(void)ShadowsEnabled;
		RT_Texture_Viewport->setShadowsEnabled(false);
		if (MaterialScheme != "")
		{
            RT_Texture_Viewport->setMaterialScheme(MaterialScheme);
		}
        RT_Texture_Viewport->setSkiesEnabled(RenderSky);

        RT_Texture->addListener(RTListener);
	}

	void RttManager::setTextureSize(const RttType& Rtt, const Size& S)
	{
		mRttOptions[static_cast<int>(Rtt)].Size_ = S;

		if (getTexture(Rtt))
		{
			initialize(Rtt);

			mHydrax->getMaterialManager()->reload(MaterialManager::MAT_WATER);

			if (mHydrax->isComponent(HYDRAX_COMPONENT_UNDERWATER))
			{
				mHydrax->getMaterialManager()->reload(MaterialManager::MAT_UNDERWATER);

				if (mHydrax->_isCurrentFrameUnderwater())
				{
					mHydrax->getMaterialManager()->reload(MaterialManager::MAT_UNDERWATER_COMPOSITOR);
				}
			}
		}
	}

	void RttManager::setTexturesSize(const Size& S)
	{
		bool ReloadMaterialsNeeded = false;

		for(int k = 0; k < 5; k++)
		{
			mRttOptions[static_cast<RttType>(k)].Size_ = S;

            Ogre::TexturePtr& Tex = mTextures[static_cast<RttType>(k)];
			if (Tex)
			{
				initialize(static_cast<RttType>(k));

				ReloadMaterialsNeeded = true;
			}
		}

		if (ReloadMaterialsNeeded)
		{
			mHydrax->getMaterialManager()->reload(MaterialManager::MAT_WATER);

			if (mHydrax->isComponent(HYDRAX_COMPONENT_UNDERWATER))
			{
				mHydrax->getMaterialManager()->reload(MaterialManager::MAT_UNDERWATER);

				if (mHydrax->_isCurrentFrameUnderwater())
				{
					mHydrax->getMaterialManager()->reload(MaterialManager::MAT_UNDERWATER_COMPOSITOR);
				}
			}
		}
	}

	const Ogre::PixelFormat RttManager::getPixelFormat(const RttType& Rtt) const
	{ 
		switch (mRttOptions[Rtt].NumberOfChannels_)
		{
			// One channel (R)
		    case NOC_1 :
			{
				switch (mRttOptions[Rtt].BitsPerChannel_)
				{
					// 8 bits
				    case BPC_8 :
					{
						return Ogre::PF_L8;
					}
					break;

					// 16 bits
				    case BPC_16 :
					{
						return Ogre::PF_FLOAT16_R;
					}
					break;

					// 32 bits
				    case BPC_32 :
					{
						return Ogre::PF_FLOAT32_R;
					}
					break;
				}
			}
			break;

			// Two channels (RG)
		    case NOC_2 :
			{
				switch (mRttOptions[Rtt].BitsPerChannel_)
				{
					// 8 bits
				    case BPC_8 :
					{
						//...
					}
					break;

					// 16 bits
				    case BPC_16 :
					{
						return Ogre::PF_FLOAT16_GR;
					}
					break;

					// 32 bits
				    case BPC_32 :
					{
						return Ogre::PF_FLOAT32_GR;
					}
					break;
				}
			}
			break;

			// Three channels (RGB)
		    case NOC_3 :
			{
				switch (mRttOptions[Rtt].BitsPerChannel_)
				{
					// 8 bits
				    case BPC_8 :
					{
						return Ogre::PF_B8G8R8;
					}
					break;

					// 16 bits
				    case BPC_16 :
					{
						return Ogre::PF_FLOAT16_RGB;
					}
					break;

					// 32 bits
				    case BPC_32 :
					{
						return Ogre::PF_FLOAT32_RGB;
					}
					break;
				}
			}
			break;

			// Four channels (RGBA)
		    case NOC_4 :
			{
				switch (mRttOptions[Rtt].BitsPerChannel_)
				{
					// 8 bits
				    case BPC_8 :
					{
						return Ogre::PF_B8G8R8A8;
					}
					break;

					// 16 bits
				    case BPC_16 :
					{
						return Ogre::PF_FLOAT16_RGBA;
					}
					break;

					// 32 bits
				    case BPC_32 :
					{
						return Ogre::PF_FLOAT32_RGBA;
					}
					break;
				}
			}
			break;

		}
	
		// >= than needed
		return Ogre::PF_FLOAT32_RGBA;
	}

	/// -------------------------------------------------------------------------------

	void RttManager::CReflectionListener::_skipSmallEntities(Ogre::RenderTarget* RT)
	{
		// The waves blur the reflection anyway: mirrors, wheel nuts or signs in the distance only cost draw calls there.
		const Ogre::Real MIN_SIZE = 0.01f; // Part of the picture's height
		const Ogre::Real MinPixels = MIN_SIZE * RT->getHeight();

		// Only counts for cameras which ask for it, so the picture itself keeps everything
		auto const& Entities = mRttManager->mHydrax->getSceneManager()->getMovableObjects("Entity");
		if (Entities.size() != mNumEntities || MinPixels != mMinPixels) // Each frame would take long, maps have thousands
		{
			for (auto const& it : Entities)
			{
				it.second->setRenderingMinPixelSize(MinPixels);
			}
			mNumEntities = Entities.size();
			mMinPixels = MinPixels;
		}
		mRttManager->mHydrax->getCamera()->setUseMinPixelSize(true);
	}

	void RttManager::CReflectionListener::preRenderTargetUpdate(const Ogre::RenderTargetEvent& evt)
    {
		Hydrax *mHydrax = mRttManager->mHydrax;

		_skipSmallEntities(evt.source);
		mRttManager->mReflectionCulling->begin(mHydrax);

		mCReflectionQueueListener.mActive = true;

        mHydrax->getMesh()->getEntity()->setVisible(false);
        
		if (mHydrax->_isCurrentFrameUnderwater())
		{
            mRttManager->mPlanes[RTT_REFLECTION]->getParentNode()->translate(0,-mHydrax->getPlanesError(),0);
		}
		else
		{
			mRttManager->mPlanes[RTT_REFLECTION]->getParentNode()->translate(0,+mHydrax->getPlanesError(),0);
		}

        bool IsInUnderwaterError = false;

		// Underwater
		if ( mHydrax->_isCurrentFrameUnderwater() &&
			(mHydrax->getCamera()->getDerivedPosition().y > mRttManager->mPlanes[RTT_REFLECTION]->getParentNode()->getPosition().y))
		{
			mCameraPlaneDiff = 0;
			IsInUnderwaterError = true;
		}
		// Overwater
		else if ((!mHydrax->_isCurrentFrameUnderwater()) &&
			     (mHydrax->getCamera()->getDerivedPosition().y < mRttManager->mPlanes[RTT_REFLECTION]->getParentNode()->getPosition().y))
		{
			mCameraPlaneDiff = mRttManager->mPlanes[RTT_REFLECTION]->getParentNode()->getPosition().y-mHydrax->getCamera()->getDerivedPosition().y+mRttManager->mReflectionDisplacementError;
			mRttManager->mPlanes[RTT_REFLECTION]->getParentNode()->translate(0,-mCameraPlaneDiff,0);
		}
		else
		{
			mCameraPlaneDiff = 0;
		}

		if (mHydrax->isComponent(HYDRAX_COMPONENT_UNDERWATER))
		{
			if (mHydrax->_isCurrentFrameUnderwater())
			{
			    mRttManager->mPlanes[RTT_REFLECTION]->normal = -mRttManager->mPlanes[RTT_REFLECTION]->normal;
			}
		}

        mHydrax->getCamera()->enableReflection(mRttManager->mPlanes[RTT_REFLECTION]);

        if (IsInUnderwaterError)
		{
			mCReflectionQueueListener.mActive = false;
		}
		else
		{ 
			mHydrax->getCamera()->enableCustomNearClipPlane(mRttManager->mPlanes[RTT_REFLECTION]);
		}
    }

    void RttManager::CReflectionListener::postRenderTargetUpdate(const Ogre::RenderTargetEvent& evt)
    {
		Hydrax *mHydrax = mRttManager->mHydrax;

        mHydrax->getMesh()->getEntity()->setVisible(true);

		if (mCameraPlaneDiff != 0)
		{
			mRttManager->mPlanes[RTT_REFLECTION]->getParentNode()->translate(0,mCameraPlaneDiff,0);
		}

        if (mHydrax->_isCurrentFrameUnderwater())
		{
            mRttManager->mPlanes[RTT_REFLECTION]->getParentNode()->translate(0,mHydrax->getPlanesError(),0);
		}
		else
		{
			mRttManager->mPlanes[RTT_REFLECTION]->getParentNode()->translate(0,-mHydrax->getPlanesError(),0);
		}

        mHydrax->getCamera()->disableReflection();
        mHydrax->getCamera()->disableCustomNearClipPlane();
		mHydrax->getCamera()->setUseMinPixelSize(false);
		mRttManager->mReflectionCulling->End();

		if (mHydrax->isComponent(HYDRAX_COMPONENT_UNDERWATER))
		{
			if (mHydrax->_isCurrentFrameUnderwater())
			{
			    mRttManager->mPlanes[RTT_REFLECTION]->normal = -mRttManager->mPlanes[RTT_REFLECTION]->normal;
			}
		}

		mCReflectionQueueListener.mActive = false;
    }

	// RoR: OGRE 14.6 caches the projection matrix of the shader auto parameters per viewport render and only
	// marks it dirty in setCurrentCamera(). The sky queue is rendered first, so the projection without the custom
	// near clip plane got cached and was used for the whole reflection RTT -> everything below the water plane
	// was mirrored up into the reflection (the 'wall'). Re-set the camera to drop the cached matrices.
	static void _invalidateAutoParamProjection(Hydrax* h)
	{
		Ogre::SceneManager* sm = h->getSceneManager();
		Ogre::AutoParamDataSource* src = const_cast<Ogre::AutoParamDataSource*>(sm->_getAutoParamDataSource());
		if (src)
		{
			src->setCurrentCamera(h->getCamera(), sm->getCameraRelativeRendering());
		}
	}

	void RttManager::CReflectionListener::CReflectionQueueListener::renderQueueStarted(Ogre::uint8 queueGroupId, const Ogre::String &invocation, bool

		&skipThisInvocation)
	{
		if ((queueGroupId == Ogre::RENDER_QUEUE_SKIES_EARLY || queueGroupId == Ogre::RENDER_QUEUE_SKIES_LATE || queueGroupId ==

			(Ogre::RENDER_QUEUE_SKIES_EARLY + 2))
			&& mActive)
		{
			mRttManager->mHydrax->getCamera()->disableCustomNearClipPlane();
			Ogre::Root::getSingleton().getRenderSystem()->_setProjectionMatrix(mRttManager->mHydrax->getCamera()->getProjectionMatrix());
			_invalidateAutoParamProjection(mRttManager->mHydrax);
		}
	}

	void RttManager::CReflectionListener::CReflectionQueueListener::renderQueueEnded(Ogre::uint8 queueGroupId, const Ogre::String &invocation, bool

		&skipThisInvocation)
	{
		if ((queueGroupId == Ogre::RENDER_QUEUE_SKIES_EARLY || queueGroupId == Ogre::RENDER_QUEUE_SKIES_LATE || queueGroupId ==

			(Ogre::RENDER_QUEUE_SKIES_EARLY + 2))
			&& mActive)
		{
			mRttManager->mHydrax->getCamera()->enableCustomNearClipPlane(mRttManager->mPlanes[RTT_REFLECTION]);
			Ogre::Root::getSingleton().getRenderSystem()->_setProjectionMatrix(mRttManager->mHydrax->getCamera()->getProjectionMatrix());
			_invalidateAutoParamProjection(mRttManager->mHydrax);
		}
	}

	/// RoR: offset of the refraction/depth clip plane from the water ('planes error'), kept at least
	/// MIN_CAMERA_DISTANCE away from the camera. An oblique near clip plane right in front of the camera ruins the depth
	/// precision of the whole projection: wrong occlusion, black areas and stretched streaks in the refraction and
	/// depth maps (dark patches in the water at the shore, at some camera heights only). Returns false when the camera
	/// is too close to the water for a clip plane at all.
	static bool _getClipPlaneOffset(Hydrax* h, Ogre::Real& offset)
	{
		const Ogre::Real MIN_CAMERA_DISTANCE = 2.0f;
		const Ogre::Real cameraHeight = Ogre::Math::Abs(h->getPosition().y - h->getCamera()->getDerivedPosition().y);
		offset = std::min<Ogre::Real>(h->getPlanesError(), cameraHeight - MIN_CAMERA_DISTANCE);
		return offset >= 0;
	}

    void RttManager::CRefractionListener::preRenderTargetUpdate(const Ogre::RenderTargetEvent& evt)
    {
		Hydrax *mHydrax = mRttManager->mHydrax;

        mHydrax->getMesh()->getEntity()->setVisible(false);
		evt.source->getViewport(0)->setVisibilityMask(mHydrax->getRefractionVisibilityMask());
		
		mClipping = _getClipPlaneOffset(mHydrax, mPlaneOffset);
		if (mClipping)
		{
			if (mHydrax->_isCurrentFrameUnderwater())
		    {
				mRttManager->mPlanes[RTT_REFRACTION]->normal = -mRttManager->mPlanes[RTT_REFRACTION]->normal;
                mRttManager->mPlanes[RTT_REFRACTION]->getParentNode()->translate(0,-mPlaneOffset,0);
		    }
		    else
		    {
			    mRttManager->mPlanes[RTT_REFRACTION]->getParentNode()->translate(0,mPlaneOffset,0);
		    }   

            mHydrax->getCamera()->enableCustomNearClipPlane(mRttManager->mPlanes[RTT_REFRACTION]);
		}
		else
		{
			mRttManager->mBelowWaterCulling->begin(mHydrax);
		}
    }

	void RttManager::CRefractionListener::postRenderTargetUpdate(const Ogre::RenderTargetEvent& evt)
    {
		Hydrax *mHydrax = mRttManager->mHydrax;

		mRttManager->mBelowWaterCulling->End();

        mHydrax->getMesh()->getEntity()->setVisible(true);

		if (mClipping)
		{
			if (mHydrax->_isCurrentFrameUnderwater())
		    {
				mRttManager->mPlanes[RTT_REFRACTION]->normal = -mRttManager->mPlanes[RTT_REFRACTION]->normal;
                mRttManager->mPlanes[RTT_REFRACTION]->getParentNode()->translate(0,+mPlaneOffset,0);
		    }
		    else
		    {
			    mRttManager->mPlanes[RTT_REFRACTION]->getParentNode()->translate(0,-mPlaneOffset,0);
		    }   

            mHydrax->getCamera()->disableCustomNearClipPlane();
		}
    }

    void RttManager::CDepthListener::preRenderTargetUpdate(const Ogre::RenderTargetEvent& evt)
    {
		Hydrax *mHydrax = mRttManager->mHydrax;

		evt.source->getViewport(0)->setVisibilityMask(mHydrax->getDepthVisibilityMask());

		mRttManager->mDepthMaterials->begin(mHydrax, evt.source->getViewport(0));

		mClipping = _getClipPlaneOffset(mHydrax, mPlaneOffset);
		if (mClipping)
		{
			if (mHydrax->_isCurrentFrameUnderwater())
		    {
				mRttManager->mPlanes[RTT_DEPTH]->normal = -mRttManager->mPlanes[RTT_DEPTH]->normal;
                mRttManager->mPlanes[RTT_DEPTH]->getParentNode()->translate(0,-mPlaneOffset,0);
		    }
		    else
		    {
			    mRttManager->mPlanes[RTT_DEPTH]->getParentNode()->translate(0,mPlaneOffset,0);
				mHydrax->getCamera()->enableCustomNearClipPlane(mRttManager->mPlanes[RTT_DEPTH]);
		    }   
		}
		else
		{
			mRttManager->mBelowWaterCulling->begin(mHydrax);
		}

		if (mHydrax->_isCurrentFrameUnderwater())
		{
            mHydrax->getMesh()->getEntity()->setVisible(true);
			mWaterMaterial = mHydrax->getMesh()->getEntity()->getSubEntity(0)->getMaterial();
			mHydrax->getMesh()->getEntity()->setMaterialName(
				mHydrax->getMaterialManager()->getMaterial(MaterialManager::MAT_SIMPLE_RED)->
				     getName());
			mHydrax->getMesh()->getEntity()->setRenderQueueGroup(Ogre::RENDER_QUEUE_SKIES_EARLY);
			mHydrax->getGodRaysManager()->setVisible(true);
		}
		else
		{
			mHydrax->getMesh()->getEntity()->setVisible(false);
		}
    }

    void RttManager::CDepthListener::postRenderTargetUpdate(const Ogre::RenderTargetEvent& evt)
    {
		Hydrax *mHydrax = mRttManager->mHydrax;

		mRttManager->mBelowWaterCulling->End();

		mRttManager->mDepthMaterials->end();

        mHydrax->getMesh()->getEntity()->setVisible(true);
		if (mWaterMaterial)
		{
			mHydrax->getMesh()->getEntity()->setMaterial(mWaterMaterial);
			mWaterMaterial.reset();
		}
		mHydrax->getGodRaysManager()->setVisible(false);
		mHydrax->getMesh()->getEntity()->setRenderQueueGroup(Ogre::RENDER_QUEUE_1);

        if (mClipping)
		{
			if (mHydrax->_isCurrentFrameUnderwater())
		    {
				mRttManager->mPlanes[RTT_DEPTH]->normal = -mRttManager->mPlanes[RTT_DEPTH]->normal;
                mRttManager->mPlanes[RTT_DEPTH]->getParentNode()->translate(0,+mPlaneOffset,0);
		    }
		    else
		    {
			    mRttManager->mPlanes[RTT_DEPTH]->getParentNode()->translate(0,-mPlaneOffset,0);
		    }   

            mHydrax->getCamera()->disableCustomNearClipPlane();
		}
    }

	void RttManager::CDepthReflectionListener::preRenderTargetUpdate(const Ogre::RenderTargetEvent& evt)
    {
		Hydrax *mHydrax = mRttManager->mHydrax;

		evt.source->getViewport(0)->setVisibilityMask(mHydrax->getDepthVisibilityMask());

		mHydrax->getMesh()->getEntity()->setVisible(false);

		mRttManager->mDepthMaterials->begin(mHydrax, evt.source->getViewport(0));

        mRttManager->mPlanes[RTT_DEPTH_REFLECTION]->getParentNode()->translate(0,-mHydrax->getPlanesError(),0);
		
        bool IsInUnderwaterError = false;

		if (mHydrax->getCamera()->getDerivedPosition().y > mRttManager->mPlanes[RTT_DEPTH_REFLECTION]->getParentNode()->getPosition().y)
		{
			mCameraPlaneDiff = 0;
			IsInUnderwaterError = true;
		}
		else
		{
			mCameraPlaneDiff = 0;
		}

        mHydrax->getCamera()->enableReflection(mRttManager->mPlanes[RTT_DEPTH_REFLECTION]);

		if (!IsInUnderwaterError)
		{
            mHydrax->getCamera()->enableCustomNearClipPlane(mRttManager->mPlanes[RTT_DEPTH_REFLECTION]);
		}
    }

	void RttManager::CDepthReflectionListener::postRenderTargetUpdate(const Ogre::RenderTargetEvent& evt)
    {
		Hydrax *mHydrax = mRttManager->mHydrax;

		mRttManager->mDepthMaterials->end();

        mHydrax->getMesh()->getEntity()->setVisible(true);

		if (mCameraPlaneDiff != 0)
		{
			mRttManager->mPlanes[RTT_DEPTH_REFLECTION]->getParentNode()->translate(0,mCameraPlaneDiff,0);
		}
		
        mRttManager->mPlanes[RTT_DEPTH_REFLECTION]->getParentNode()->translate(0,mHydrax->getPlanesError(),0);

        mHydrax->getCamera()->disableReflection();
        mHydrax->getCamera()->disableCustomNearClipPlane();
    }

	void RttManager::CGPUNormalMapListener::preRenderTargetUpdate(const Ogre::RenderTargetEvent& evt)
    {
		mOldMaterialName = mRttManager->mHydrax->getMesh()->getMaterialName();
		mRttManager->mHydrax->getMesh()->setMaterialName(mRttManager->mHydrax->getGPUNormalMapManager()->getNormalMapMaterial()->getName());

		Ogre::SceneManager *mSceneMgr = mRttManager->mHydrax->getSceneManager();

		// Render only the Hydrax mesh(Ogre::RENDER_QUEUE_1)
		mSceneMgr->clearSpecialCaseRenderQueues();
        mSceneMgr->addSpecialCaseRenderQueue(Ogre::RENDER_QUEUE_1);
        mSceneMgr->setSpecialCaseRenderQueueMode(Ogre::SceneManager::SCRQM_INCLUDE);
    }

	void RttManager::CGPUNormalMapListener::postRenderTargetUpdate(const Ogre::RenderTargetEvent& evt)
    {
		mRttManager->mHydrax->getMesh()->setMaterialName(mOldMaterialName);

		Ogre::SceneManager *mSceneMgr = mRttManager->mHydrax->getSceneManager();

		// Render all
		mSceneMgr->clearSpecialCaseRenderQueues();
		mSceneMgr->setSpecialCaseRenderQueueMode(Ogre::SceneManager::SCRQM_EXCLUDE); 
    }
}
