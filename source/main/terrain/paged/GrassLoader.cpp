/*-------------------------------------------------------------------------------------
Copyright (c) 2006 John Judnich

This software is provided 'as-is', without any express or implied warranty. In no event will the authors be held liable for any damages arising from the use of this software.
Permission is granted to anyone to use this software for any purpose, including commercial applications, and to alter it and redistribute it freely, subject to the following restrictions:
	1. The origin of this software must not be misrepresented; you must not claim that you wrote the original software. If you use this software in a product, an acknowledgment in the product documentation would be appreciated but is not required.
	2. Altered source versions must be plainly marked as such, and must not be misrepresented as being the original software.
	3. This notice may not be removed or altered from any source distribution.
-------------------------------------------------------------------------------------*/

#include "OgreRoot.h"
#include "OgreTimer.h"
#include "OgreCamera.h"
#include <OgreVector.h>
#include "OgreQuaternion.h"
#include "OgreEntity.h"
#include "OgreString.h"
#include "OgreStringConverter.h"
#include "OgreMaterialManager.h"
#include "OgreControllerManager.h"
#include "OgreMaterial.h"
#include "OgreHardwareBufferManager.h"
#include "OgreHardwareBuffer.h"
#include "OgreMeshManager.h"
#include "OgreMesh.h"
#include "OgreSubMesh.h"
#include "OgreLogManager.h"
#include "OgreTextureManager.h"
#include "OgreHardwarePixelBuffer.h"
#include "OgreRenderSystem.h"
#include "OgreRenderSystemCapabilities.h"
#include "OgreHighLevelGpuProgram.h"
#include "OgreHighLevelGpuProgramManager.h"
#include <OgreTechnique.h>
#include <OgreSceneNode.h>

#include "GrassLoader.h"
#include "Application.h"
#include "PagedGeometry.h"
#include "PagedD3D11.h"
#include "PagedLighting.h"
#include "PagedShadows.h"
#include "PropertyMaps.h"
#include "RandomTable.h"

#include <fmt/format.h>

#include <algorithm> //for copy
#include <cmath>
#include <limits> //for numeric_limits
#include <memory>  //for unique_ptr
#include <cstring> //for memcpy
#include <cctype>  //for isalnum

using namespace Ogre;

namespace Forests {

namespace
{
	//Writes the two-triangle index list for 'quadCount' consecutive quads (4 vertices per quad)
	template <typename IndexT>
	void fillQuadIndices(IndexT *pI, unsigned int quadCount)
	{
		for (unsigned int i = 0; i < quadCount; ++i)
		{
			const IndexT offset = static_cast<IndexT>(i * 4);

			*pI++ = static_cast<IndexT>(0 + offset);
			*pI++ = static_cast<IndexT>(2 + offset);
			*pI++ = static_cast<IndexT>(1 + offset);

			*pI++ = static_cast<IndexT>(1 + offset);
			*pI++ = static_cast<IndexT>(2 + offset);
			*pI++ = static_cast<IndexT>(3 + offset);
		}
	}

	//Creates and fills the index buffer for 'quadCount' quads. 16 bit indices are used whenever
	//they are sufficient (identical to the previous behavior). Only pages with more than 65536
	//vertices switch to 32 bit indices; with 16 bit indices the vertex index would wrap around.
	void createQuadIndexBuffer(IndexData *indexData, unsigned int quadCount)
	{
		indexData->indexStart = 0;
		indexData->indexCount = 6 * quadCount;

		const bool use32Bit = (4u * quadCount > 0x10000u);
		indexData->indexBuffer = HardwareBufferManager::getSingleton().createIndexBuffer(
			use32Bit ? HardwareIndexBuffer::IT_32BIT : HardwareIndexBuffer::IT_16BIT,
			indexData->indexCount, HardwareBuffer::HBU_STATIC_WRITE_ONLY);

		void *pI = indexData->indexBuffer->lock(HardwareBuffer::HBL_DISCARD);
		if (use32Bit)
			fillQuadIndices(static_cast<uint32*>(pI), quadCount);
		else
			fillQuadIndices(static_cast<uint16*>(pI), quadCount);
		indexData->indexBuffer->unlock();
	}
}

unsigned long GrassLoader::GUID = 0;

GrassLoader::GrassLoader(PagedGeometry *geom)
{
	GrassLoader::geom = geom;

	// generate some random numbers
	rTable = new RandomTable();

	heightFunction = NULL;
	heightFunctionUserData = NULL;

	windDir = Vector3::UNIT_X;
	densityFactor = 1.0f;
	renderQueue = geom->getRenderQueue();

	windTimer.reset();
	lastTime = 0;
}

GrassLoader::~GrassLoader()
{
	std::list<GrassLayer*>::iterator it;
	for (it = layerList.begin(); it != layerList.end(); ++it){
		delete *it;
	}
	layerList.clear();

	if(rTable)
	{
		delete(rTable);
		rTable=0;
	}
}

GrassLayer *GrassLoader::addLayer(const String &material)
{
	GrassLayer *layer = new GrassLayer(geom, this);
	layer->setMaterialName(material);
	layerList.push_back(layer);

	return layer;
}

void GrassLoader::deleteLayer(GrassLayer *layer)
{
	discardPreparedPage();
	layerList.remove(layer);
	delete layer;
}

void GrassLoader::frameUpdate()
{
	unsigned long currentTime = windTimer.getMilliseconds();
	unsigned long ellapsedTime = currentTime - lastTime;
	lastTime = currentTime;

	// RoR: scaled by OGRE's time factor, which is 0 while the simulation is paused (GfxScene::UpdateScene)
	float ellapsed = ellapsedTime / 1000.0f * Ogre::ControllerManager::getSingleton().getTimeFactor();

	//Update the vertex shader parameters
	std::list<GrassLayer*>::iterator it;
	for (it = layerList.begin(); it != layerList.end(); ++it){
		GrassLayer *layer = *it;

		layer->_updateShaders();

		if (layer->animate){
			//Increment animation frame
			layer->waveCount += ellapsed * (layer->animSpeed * Math::PI);
			if (layer->waveCount > Math::PI*2) layer->waveCount -= Math::PI*2;

			//Set vertex shader parameters. The shadows move with the grass.
			const Vector3 direction = windDir * layer->animMag;
			for (MaterialPtr const& material : { layer->material, layer->shadowMaterial })
			{
				if (!material)
					continue;
				GpuProgramParametersSharedPtr params = material->getTechnique(0)->getPass(0)->getVertexProgramParameters();
				params->setNamedConstant("time", layer->waveCount);
				params->setNamedConstant("frequency", layer->animFreq);
				params->setNamedConstant("direction", Vector4(direction.x, direction.y, direction.z, 0));
			}
		}
	}
}

void GrassLoader::preparePage(const PageInfo &page)
{
	preparedGrass = calculateGrass(page);
	preparedCenter.reset(new Vector3(page.centerPoint));
}

void GrassLoader::discardPreparedPage()
{
	preparedGrass.clear();
	preparedCenter.reset();
}

void GrassLoader::loadPage(PageInfo &page)
{
	const bool isPrepared = preparedCenter && *preparedCenter == page.centerPoint;
	const std::vector<PreparedGrass> layers = isPrepared ? std::move(preparedGrass) : calculateGrass(page);
	if (isPrepared)
		discardPreparedPage();

	for (PreparedGrass const& grass : layers)
	{
		//NULL if no mesh could be built for this page
		Mesh *mesh = createGrassMesh(page, grass);
		if (mesh)
		{
			//Add the mesh to PagedGeometry
			Entity *entity = geom->getCamera()->getSceneManager()->createEntity(getUniqueID(), mesh->getName());
			entity->setRenderQueueGroup(renderQueue);
			entity->setCastShadows(grass.layer->shadowMaterial != nullptr);
			if (grass.layer->shadowMaterial)
			{
				PagedShadows::LimitCaster(entity, grass.layer->shadowRange);
			}
			entity->setVisibilityFlags(RoR::DEPTHMAP_VEGETATION); // alpha cards must not end up as solid quads in the Hydrax depth map
			addEntity(entity, page.centerPoint, Quaternion::IDENTITY, Vector3::UNIT_SCALE);

			//Store the mesh pointer
			page.meshList.push_back(mesh);
		}
	}
}

std::vector<GrassLoader::PreparedGrass> GrassLoader::calculateGrass(const PageInfo &page)
{
	std::vector<PreparedGrass> layers;

	bool first = true;

	std::list<GrassLayer*>::iterator it;
	for (it = layerList.begin(); it != layerList.end(); ++it){
		GrassLayer *layer = *it;

		if (first)  // once for all layers
			layer->parent->rTable->setRandomIndex(getRandomStart(page));
		first = false;

		// Continue to the next layer if the current page is outside of the layers map boundaries.
		if(layer->mapBounds.right < page.bounds.left || layer->mapBounds.left > page.bounds.right ||
		   layer->mapBounds.bottom < page.bounds.top || layer->mapBounds.top > page.bounds.bottom)
		{
			continue;
		}
		
		//Calculate how much grass needs to be added
		Ogre::Real volume = page.bounds.width() * page.bounds.height();
		unsigned int grassCount = (unsigned int)(layer->density * densityFactor * volume);

		//The vertex buffer can't be allocated until the exact number of polygons is known,
		//so the locations of all grasses in this page must be precalculated.

		//Precompute grass locations into an array of floats. A plain array is used for speed;
		//there's no need to use a dynamic sized array since a maximum size is known.
		std::unique_ptr<float[]> positionStorage(new float[grassCount*4]);
		float *position = positionStorage.get();
		if (layer->densityFunction){
			grassCount = layer->_populateGrassList_Function(page, position, grassCount);
		} else if (layer->densityMap){
			if (layer->densityMap->getFilter() == MAPFILTER_NONE)
				grassCount = layer->_populateGrassList_UnfilteredDM(page, position, grassCount);
			else if (layer->densityMap->getFilter() == MAPFILTER_BILINEAR)
				grassCount = layer->_populateGrassList_BilinearDM(page, position, grassCount);
		} else {
			grassCount = layer->_populateGrassList_Uniform(page, position, grassCount);
		}

		grassCount = removeExcludedGrass(layer, position, grassCount);

		if (grassCount == 0)
			continue;

		PreparedGrass grass;
		grass.layer = layer;
		switch (layer->renderTechnique)
		{
			case GRASSTECH_QUAD:
				generateGrass_QUAD(page, position, grassCount, grass);
				break;
			case GRASSTECH_CROSSQUADS:
				generateGrass_CROSSQUADS(page, position, grassCount, grass);
				break;
			case GRASSTECH_TUFTS:
				generateGrass_TUFTS(page, position, grassCount, grass);
				break;
			case GRASSTECH_SPRITE:
				generateGrass_SPRITE(page, position, grassCount, grass);
				break;
		}
		layers.push_back(std::move(grass));

		//The position list is released automatically (positionStorage)
	}
	return layers;
}

unsigned long GrassLoader::getRandomStart(const PageInfo &page) const
{
	if (randomSeed == 0)
		return 0;

	const auto x = static_cast<uint32>(static_cast<int32>(std::floor(page.centerPoint.x)));
	const auto z = static_cast<uint32>(static_cast<int32>(std::floor(page.centerPoint.z)));
	uint32 hash = randomSeed ^ (x * 73856093u) ^ (z * 19349663u);
	hash = (hash ^ (hash >> 13)) * 1274126177u;
	return hash ^ (hash >> 16);
}

/// The rest keeps its place
unsigned int GrassLoader::removeExcludedGrass(GrassLayer *layer, float *grassPositions, unsigned int grassCount) const
{
	if (!exclusionFunction)
		return grassCount;

	const float radius = layer->maxWidth * 0.5f;
	unsigned int kept = 0;
	for (unsigned int i = 0; i < grassCount; ++i)
	{
		const float *grass = grassPositions + i * 4; // x, z, size, rotation
		if (!exclusionFunction(grass[0], grass[1], radius))
		{
			std::copy(grass, grass + 4, grassPositions + kept * 4);
			++kept;
		}
	}
	return kept;
}

void GrassLoader::unloadPage(PageInfo &page)
{
	// we unload the page in the page's destructor
}

void GrassLoader::generateGrass_QUAD(const PageInfo &page, const float *grassPositions, unsigned int grassCount, PreparedGrass &grass) const
{
	const GrassLayer *layer = grass.layer;
	grass.quadCount = grassCount;
	grass.vertices.resize(grass.quadCount * 4 * 6); // Values per corner
	float *pReal = grass.vertices.data();

	//Calculate size variance
	Ogre::Real rndWidth = layer->maxWidth - layer->minWidth;
	Ogre::Real rndHeight = layer->maxHeight - layer->minHeight;

	Ogre::Real minY = Math::POS_INFINITY, maxY = Math::NEG_INFINITY;
	const float *posPtr = grassPositions;	//Position array "iterator"
	for (unsigned int i = 0; i < grassCount; ++i)
	{
		//Get the x and z positions from the position array
		float x = *posPtr++;
		float z = *posPtr++;

		//Get the color at the grass position
		uint32 color;
		if (layer->colorMap)
			color = layer->colorMap->getColorAt(x, z, layer->mapBounds);
		else
			color = 0xFFFFFFFF;

		//Calculate size
		Ogre::Real rnd = *posPtr++;	//The same rnd value is used for width and height to maintain aspect ratio
		Ogre::Real halfScaleX = (layer->minWidth + rndWidth * rnd) * 0.5f;
		Ogre::Real scaleY = (layer->minHeight + rndHeight * rnd);

		//Calculate rotation
		Ogre::Real angle = *posPtr++;
		Ogre::Real xTrans = Math::Cos(angle) * halfScaleX;
		Ogre::Real zTrans = Math::Sin(angle) * halfScaleX;

		//Calculate heights and edge positions
		Ogre::Real x1 = x - xTrans, z1 = z - zTrans;
		Ogre::Real x2 = x + xTrans, z2 = z + zTrans;

		Ogre::Real y1 = 0.f, y2 = 0.f;
		if (heightFunction)
      {
			y1 = heightFunction(x1, z1, heightFunctionUserData);
			y2 = heightFunction(x2, z2, heightFunctionUserData);

			if (layer->getMaxSlope() < (Math::Abs(y1 - y2) / (halfScaleX * 2))) {
				//Degenerate the face
				x2 = x1;
				y2 = y1;
				z2 = z1;
			}
		}

      //Add vertices
      *pReal++ = float(x1 - page.centerPoint.x);
      *pReal++ = float(y1 + scaleY);
      *pReal++ = float(z1 - page.centerPoint.z);   //pos

      std::memcpy(pReal++, &color, sizeof(uint32));                 //color
      *pReal++ = 0.f; *pReal++ = 0.f;              //uv

      *pReal++ = float(x2 - page.centerPoint.x);
      *pReal++ = float(y2 + scaleY);
      *pReal++ = float(z2 - page.centerPoint.z);   //pos
      std::memcpy(pReal++, &color, sizeof(uint32));                 //color
      *pReal++ = 1.f; *pReal++ = 0.f;              //uv

      *pReal++ = float(x1 - page.centerPoint.x);
      *pReal++ = float(y1);
      *pReal++ = float(z1 - page.centerPoint.z);   //pos
      std::memcpy(pReal++, &color, sizeof(uint32));                 //color
      *pReal++ = 0.f; *pReal++ = 1.f;              //uv

      *pReal++ = float(x2 - page.centerPoint.x);
      *pReal++ = float(y2);
      *pReal++ = float(z2 - page.centerPoint.z);   //pos
      std::memcpy(pReal++, &color, sizeof(uint32));                 //color
      *pReal++ = 1.f; *pReal++ = 1.f;              //uv

      //Update bounds
      if (y1 < minY) minY = y1;
      if (y2 < minY) minY = y2;
      if (y1 + scaleY > maxY) maxY = y1 + scaleY;
      if (y2 + scaleY > maxY) maxY = y2 + scaleY;
	}

	grass.minY = minY;
	grass.maxY = maxY;
}

void GrassLoader::generateGrass_CROSSQUADS(const PageInfo &page, const float *grassPositions, unsigned int grassCount, PreparedGrass &grass) const
{
	const GrassLayer *layer = grass.layer;
	grass.quadCount = grassCount * 2;
	grass.vertices.resize(grass.quadCount * 4 * 6); // Values per corner
	float *pReal = grass.vertices.data();

	//Calculate size variance
	Ogre::Real rndWidth = layer->maxWidth - layer->minWidth;
	Ogre::Real rndHeight = layer->maxHeight - layer->minHeight;
	Ogre::Real minY = Math::POS_INFINITY, maxY = Math::NEG_INFINITY;

	const float *posPtr = grassPositions;	//Position array "iterator"
	for (unsigned int i = 0; i < grassCount; ++i)
	{
		//Get the x and z positions from the position array
		Ogre::Real x = *posPtr++;
		Ogre::Real z = *posPtr++;

		//Get the color at the grass position
		uint32 color;
		if (layer->colorMap)
			color = layer->colorMap->getColorAt(x, z, layer->mapBounds);
		else
			color = 0xFFFFFFFF;

		//Calculate size
		Ogre::Real rnd = *posPtr++;	//The same rnd value is used for width and height to maintain aspect ratio
		Ogre::Real halfScaleX = (layer->minWidth + rndWidth * rnd) * 0.5f;
		Ogre::Real scaleY = (layer->minHeight + rndHeight * rnd);

		//Calculate rotation
		Ogre::Real angle = *posPtr++;
		Ogre::Real xTrans = Math::Cos(angle) * halfScaleX;
		Ogre::Real zTrans = Math::Sin(angle) * halfScaleX;

		//Calculate heights and edge positions
		Ogre::Real x1 = x - xTrans, z1 = z - zTrans;
		Ogre::Real x2 = x + xTrans, z2 = z + zTrans;

      Ogre::Real y1 = 0.f, y2 = 0.f;
      if (heightFunction)
      {
         y1 = heightFunction(x1, z1, heightFunctionUserData);
         y2 = heightFunction(x2, z2, heightFunctionUserData);

         if (layer->getMaxSlope() < (Math::Abs(y1 - y2) / (halfScaleX * 2)))
         {
            //Degenerate the face
            x2 = x1;
            y2 = y1;
            z2 = z1;
         }
      }

		//Add vertices
		*pReal++ = float(x1 - page.centerPoint.x);
      *pReal++ = float(y1 + scaleY);
      *pReal++ = float(z1 - page.centerPoint.z);   //pos
		std::memcpy(pReal++, &color, sizeof(uint32));                 //color
		*pReal++ = 0.f; *pReal++ = 0.f;              //uv

		*pReal++ = float(x2 - page.centerPoint.x);
      *pReal++ = float(y2 + scaleY);
      *pReal++ = float(z2 - page.centerPoint.z);   //pos
		std::memcpy(pReal++, &color, sizeof(uint32));                 //color
		*pReal++ = 1.f; *pReal++ = 0.f;              //uv

		*pReal++ = float(x1 - page.centerPoint.x);
      *pReal++ = float(y1);
      *pReal++ = float(z1 - page.centerPoint.z);   //pos
		std::memcpy(pReal++, &color, sizeof(uint32));                 //color
		*pReal++ = 0.f; *pReal++ = 1.f;              //uv

		*pReal++ = float(x2 - page.centerPoint.x);
      *pReal++ = float(y2);
      *pReal++ = float(z2 - page.centerPoint.z);   //pos
		std::memcpy(pReal++, &color, sizeof(uint32));                 //color
		*pReal++ = 1.f; *pReal++ = 1.f;              //uv

		//Update bounds
		if (y1 < minY) minY = y1;
		if (y2 < minY) minY = y2;
		if (y1 + scaleY > maxY) maxY = y1 + scaleY;
		if (y2 + scaleY > maxY) maxY = y2 + scaleY;

		//Calculate heights and edge positions
		Ogre::Real x3 = x + zTrans, z3 = z - xTrans;
		Ogre::Real x4 = x - zTrans, z4 = z + xTrans;

		Ogre::Real y3 = 0.f, y4 = 0.f;
		if (heightFunction)
      {
			if (layer->getMaxSlope() < (Math::Abs(y1 - y2) / (halfScaleX * 2)))
         {
				//Degenerate the face
				x2 = x1;
				y2 = y1;
				z2 = z1;
			}

			y3 = heightFunction(x3, z3, heightFunctionUserData);
			y4 = heightFunction(x4, z4, heightFunctionUserData);
		}

		//Add vertices
		*pReal++ = float(x3 - page.centerPoint.x);
      *pReal++ = float(y3 + scaleY);
      *pReal++ = float(z3 - page.centerPoint.z);   //pos
		std::memcpy(pReal++, &color, sizeof(uint32));                 //color
		*pReal++ = 0.f; *pReal++ = 0.f;              //uv

		*pReal++ = float(x4 - page.centerPoint.x);
      *pReal++ = float(y4 + scaleY);
      *pReal++ = float(z4 - page.centerPoint.z);   //pos
		std::memcpy(pReal++, &color, sizeof(uint32));                 //color
		*pReal++ = 1.f; *pReal++ = 0.f;              //uv

		*pReal++ = float(x3 - page.centerPoint.x);
      *pReal++ = float(y3); 
      *pReal++ = float(z3 - page.centerPoint.z);   //pos
		std::memcpy(pReal++, &color, sizeof(uint32));                 //color
		*pReal++ = 0.f; *pReal++ = 1.f;              //uv

		*pReal++ = float(x4 - page.centerPoint.x);
      *pReal++ = float(y4);
      *pReal++ = float(z4 - page.centerPoint.z);   //pos
		std::memcpy(pReal++, &color, sizeof(uint32));                 //color
		*pReal++ = 1.f; *pReal++ = 1.f;              //uv

		//Update bounds
		if (y3 < minY) minY = y3;
		if (y4 < minY) minY = y4;
		if (y3 + scaleY > maxY) maxY = y3 + scaleY;
		if (y4 + scaleY > maxY) maxY = y4 + scaleY;
	}

	grass.minY = minY;
	grass.maxY = maxY;
}

void GrassLoader::generateGrass_TUFTS(const PageInfo &page, const float *grassPositions, unsigned int grassCount, PreparedGrass &grass) const
{
	static const unsigned int QUADS = 3;
	static const float FOOT_DISTANCE = 0.12f; // From the middle, part of the width
	static const float DARKEST = 0.82f;

	const GrassLayer *layer = grass.layer;
	grass.quadCount = grassCount * QUADS;
	grass.vertices.resize(grass.quadCount * 4 * 6); // Values per corner
	float *out = grass.vertices.data();
	grass.minY = Math::POS_INFINITY;
	grass.maxY = Math::NEG_INFINITY;

	for (unsigned int i = 0; i < grassCount; ++i)
	{
		const float *tuft = grassPositions + i * 4; // x, z, size, rotation
		const float width = layer->minWidth + (layer->maxWidth - layer->minWidth) * tuft[2];
		const float height = layer->minHeight + (layer->maxHeight - layer->minHeight) * tuft[2];
		// Seen from above, the quads show their faces instead of a star of thin lines
		const float lean = std::min(0.35f * height, 0.25f * width + 0.05f);

		//More random numbers from the one there is
		auto random = [tuft](float factor) { const float value = tuft[3] * factor; return value - std::floor(value); };
		const uint32 shade = static_cast<uint32>((DARKEST + (1.f - DARKEST) * random(5.31f)) * 255.f);
		uint32 color = 0xFF000000u | (shade << 16) | (shade << 8) | shade;
		if (layer->colorMap)
			color = layer->colorMap->getColorAt(tuft[0], tuft[1], layer->mapBounds);

		for (unsigned int quad = 0; quad < QUADS; ++quad)
		{
			const float angle = tuft[3] + static_cast<float>(Math::TWO_PI) * quad / QUADS;
			const float alongX = std::cos(angle), alongZ = std::sin(angle);
			const float outX = -alongZ, outZ = alongX;
			const float picture = random(7.13f + 3.7f * quad);
			const bool isMirrored = picture * 2.f - std::floor(picture * 2.f) < 0.5f;
			const float left = (picture < 0.5f) ? 0.f : 0.5f;

			float corner[2][3]; //Left and right foot, on the ground
			for (int side = 0; side < 2; ++side)
			{
				const float along = (side == 0 ? -0.5f : 0.5f) * width;
				corner[side][0] = tuft[0] + alongX * along + outX * FOOT_DISTANCE * width;
				corner[side][2] = tuft[1] + alongZ * along + outZ * FOOT_DISTANCE * width;
				corner[side][1] = heightFunction ? static_cast<float>(heightFunction(corner[side][0], corner[side][2], heightFunctionUserData)) : 0.f;
				grass.minY = std::min<Real>(grass.minY, corner[side][1]);
				grass.maxY = std::max<Real>(grass.maxY, corner[side][1] + height);
			}
			if (layer->getMaxSlope() < Math::Abs(corner[0][1] - corner[1][1]) / width)
				std::copy(corner[0], corner[0] + 3, corner[1]); //Degenerate the face

			for (int isFoot = 0; isFoot < 2; ++isFoot)
			{
				for (int side = 0; side < 2; ++side)
				{
					const float reach = isFoot ? 0.f : lean;
					*out++ = static_cast<float>(corner[side][0] + outX * reach - page.centerPoint.x);
					*out++ = corner[side][1] + (isFoot ? 0.f : height);
					*out++ = static_cast<float>(corner[side][2] + outZ * reach - page.centerPoint.z);
					std::memcpy(out++, &color, sizeof(uint32));
					*out++ = left + (((side == 1) != isMirrored) ? 0.5f : 0.f);
					*out++ = static_cast<float>(isFoot);
				}
			}
		}
	}
}

void GrassLoader::generateGrass_SPRITE(const PageInfo &page, const float *grassPositions, unsigned int grassCount, PreparedGrass &grass) const
{
	const GrassLayer *layer = grass.layer;
	grass.quadCount = grassCount;
	grass.vertices.resize(grass.quadCount * 4 * 10); // Values per corner
	float *pReal = grass.vertices.data();

	//Calculate size variance
	Ogre::Real rndWidth = layer->maxWidth - layer->minWidth;
	Ogre::Real rndHeight = layer->maxHeight - layer->minHeight;
	Ogre::Real minY = Math::POS_INFINITY, maxY = Math::NEG_INFINITY;

	const float *posPtr = grassPositions;	//Position array "iterator"
	for (unsigned int i = 0; i < grassCount; ++i)
	{
		//Get the x and z positions from the position array
		float x = *posPtr++;
		float z = *posPtr++;
      float y = heightFunction ? (float)heightFunction(x, z, heightFunctionUserData) : 0.f;

		float x1 = float(x - page.centerPoint.x);
		float z1 = float(z - page.centerPoint.z);

		//Get the color at the grass position
      uint32 color = layer->colorMap ? layer->colorMap->getColorAt(x, z, layer->mapBounds) : 0xFFFFFFFF;

		//Calculate size
		float rnd = *posPtr++;	//The same rnd value is used for width and height to maintain aspect ratio
		float halfXScale = float(layer->minWidth + rndWidth * rnd) * 0.5f;
		float scaleY = float(layer->minHeight + rndHeight * rnd);

		//Randomly mirror grass textures
		float uvLeft = 1.f, uvRight = 0.f;
		if (*posPtr++ > 0.5f)
      {
			uvLeft = 0.f;
			uvRight = 1.f;
		}

		//Add vertices
      *pReal++ = x1; *pReal++ = y; *pReal++ = z1;                                //center position
      *pReal++ = -halfXScale; *pReal++ = scaleY; *pReal++ = 0.f; *pReal++ = 0.f; //normal (used to store relative corner positions)
      std::memcpy(pReal++, &color, sizeof(uint32));                                               //color
      *pReal++ = uvLeft; *pReal++ = 0.f;                                         //uv

      *pReal++ = x1; *pReal++ = y; *pReal++ = z1;                                //center position
      *pReal++ = +halfXScale; *pReal++ = scaleY; *pReal++ = 0.f; *pReal++ = 0.f; //normal (used to store relative corner positions)
      std::memcpy(pReal++, &color, sizeof(uint32));                                               //color
      *pReal++ = uvRight; *pReal++ = 0.f;                                        //uv

		*pReal++ = x1; *pReal++ = y; *pReal++ = z1;                                //center position
		*pReal++ = -halfXScale; *pReal++ = 0.f; *pReal++ = 0.f; *pReal++ = 0.f;    //normal (used to store relative corner positions)
		std::memcpy(pReal++, &color, sizeof(uint32));                                               //color
		*pReal++ = uvLeft; *pReal++ = 1.f;                                         //uv

		*pReal++ = x1; *pReal++ = y; *pReal++ = z1;                                //center position
		*pReal++ = +halfXScale; *pReal++ = 0.f; *pReal++ = 0.f; *pReal++ = 0.f;    //normal (used to store relative corner positions)
		std::memcpy(pReal++, &color, sizeof(uint32));                                               //color
		*pReal++ = uvRight; *pReal++ = 1.f;                                        //uv

		//Update bounds
		if (y < minY) minY = y;
		if (y + scaleY > maxY) maxY = y + scaleY;
	}

	grass.minY = minY;
	grass.maxY = maxY;
}

Mesh *GrassLoader::createGrassMesh(const PageInfo &page, const PreparedGrass &grass) const
{
	// check for overflows of the uint16's
	const unsigned int maxUInt16 = std::numeric_limits<uint16>::max();
	if (grass.quadCount > maxUInt16)
	{
		LogManager::getSingleton().logMessage("quad count overflow: you tried to use more than " + StringConverter::toString(maxUInt16) + " (thats the maximum) grass meshes for one page");
		return 0;
	}

	//Create manual mesh to store grass quads
	MeshPtr mesh = MeshManager::getSingleton().createManual(getUniqueID(), ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
	SubMesh *subMesh = mesh->createSubMesh();
	subMesh->useSharedVertices = false;

	//Setup vertex format information
	subMesh->vertexData = new VertexData;
	subMesh->vertexData->vertexStart = 0;
	subMesh->vertexData->vertexCount = 4 * grass.quadCount;

	VertexDeclaration* dcl = subMesh->vertexData->vertexDeclaration;
	size_t offset = 0;
	dcl->addElement(0, offset, VET_FLOAT3, VES_POSITION);
	offset += VertexElement::getTypeSize(VET_FLOAT3);
	if (grass.layer->renderTechnique == GRASSTECH_SPRITE)
	{
		dcl->addElement(0, offset, VET_FLOAT4, VES_NORMAL);
		offset += VertexElement::getTypeSize(VET_FLOAT4);
	}
	dcl->addElement(0, offset, VET_COLOUR, VES_DIFFUSE);
	offset += VertexElement::getTypeSize(VET_COLOUR);
	dcl->addElement(0, offset, VET_FLOAT2, VES_TEXTURE_COORDINATES);
	offset += VertexElement::getTypeSize(VET_FLOAT2);

	HardwareVertexBufferSharedPtr vbuf = HardwareBufferManager::getSingleton()
		.createVertexBuffer(offset, subMesh->vertexData->vertexCount, HardwareBuffer::HBU_STATIC_WRITE_ONLY, false);
	ROR_ASSERT(vbuf->getSizeInBytes() == grass.vertices.size() * sizeof(float));
	vbuf->writeData(0, vbuf->getSizeInBytes(), grass.vertices.data(), true);
	subMesh->vertexData->vertexBufferBinding->setBinding(0, vbuf);

	//Populate index buffer
	createQuadIndexBuffer(subMesh->indexData, grass.quadCount);

	//Finish up mesh
	AxisAlignedBox bounds(page.bounds.left - page.centerPoint.x, grass.minY, page.bounds.top - page.centerPoint.z,
		page.bounds.right - page.centerPoint.x, grass.maxY, page.bounds.bottom - page.centerPoint.z);
	mesh->_setBounds(bounds);
	Vector3 temp = bounds.getMaximum() - bounds.getMinimum();
	mesh->_setBoundingSphereRadius(temp.length() * 0.5f);

	LogManager::getSingleton().setLogDetail(static_cast<LoggingLevel>(0));
	mesh->load();
	LogManager::getSingleton().setLogDetail(LL_NORMAL);

	//Apply grass material to mesh
	subMesh->setMaterialName(grass.layer->material->getName());

	//Return the mesh
	return mesh.get();
}

GrassLayer::GrassLayer(PagedGeometry *geom, GrassLoader *ldr)
{
	GrassLayer::geom = geom;
	GrassLayer::parent = ldr;

	density = 1.0f;
	minWidth = 1.0f; maxWidth = 1.0f;
	minHeight = 1.0f; maxHeight = 1.0f;
	minY = 0; maxY = 0;
	maxSlope = 1000;
	renderTechnique = GRASSTECH_QUAD;
	fadeTechnique = FADETECH_ALPHA;
	animMag = 1.0f;
	animSpeed = 1.0f;
	animFreq = 1.0f;
	waveCount = 0.0f;
	animate = false;
	blend = false;
	lighting = false;
	shaderNeedsUpdate = true;

	densityMap = NULL;
	densityMapFilter = MAPFILTER_BILINEAR;
	colorMap = NULL;
	colorMapFilter = MAPFILTER_BILINEAR;
}

GrassLayer::~GrassLayer()
{
	if (densityMap)
		densityMap->unload();
	if (colorMap)
		colorMap->unload();
}

void GrassLayer::setMaterialName(const String &matName)
{
	if (!material || matName != material->getName()){
		material = Ogre::static_pointer_cast<Material>(MaterialManager::getSingleton().getByName(matName));
		if (!material)
			OGRE_EXCEPT(Exception::ERR_INVALIDPARAMS, "The specified grass material does not exist", "GrassLayer::setMaterialName()");

		// Every grass quad shows its texture once (UV 0..1). With the default 'wrap', filtering at the top edge
		// blends in the bottom row: roots floating above the grass. Clamped here for every grass material, the
		// maps' own included (resources/paged/grass.material only covers the built-in ones).
		for (Technique* tech : material->getTechniques())
		{
			for (Pass* pass : tech->getPasses())
			{
				for (TextureUnitState* tus : pass->getTextureUnitStates())
				{
					tus->setTextureAddressingMode(TextureUnitState::TAM_CLAMP);
				}
			}
		}
		shaderNeedsUpdate = true;
	}
}

void GrassLayer::setMinimumSize(float width, float height)
{
	minWidth = width;
	minHeight = height;
}

void GrassLayer::setMaximumSize(float width, float height)
{
	maxWidth = width;
	if (maxHeight != height){
		maxHeight = height;
		shaderNeedsUpdate = true;
	}
}

void GrassLayer::setRenderTechnique(GrassTechnique style, bool blendBase)
{
    ROR_ASSERT(style>=GRASSTECH_MIN && style<=GRASSTECH_MAX);

	if (blend != blendBase || renderTechnique != style){
		blend = blendBase;
		renderTechnique = style;
		shaderNeedsUpdate = true;
	}
}

void GrassLayer::setFadeTechnique(FadeTechnique style)
{
	if (fadeTechnique != style){
		fadeTechnique = style;
		shaderNeedsUpdate = true;
	}
}

void GrassLayer::setAnimationEnabled(bool enabled)
{
	if (animate != enabled){
		animate = enabled;
		shaderNeedsUpdate = true;
	}
}

void GrassLayer::setLightingEnabled(bool enabled)
{
	lighting = enabled;
}

void GrassLayer::setDensityMap(const String &mapFile, MapChannel channel)
{
	if (densityMap){
		densityMap->unload();
		densityMap = NULL;
	}
	if (mapFile != ""){
		densityMap = DensityMap::load(mapFile, channel);
		densityMap->setFilter(densityMapFilter);
	}
}
void GrassLayer::setDensityMap(TexturePtr map, MapChannel channel)
{
	if (densityMap){
		densityMap->unload();
		densityMap = NULL;
	}
	if (map){
		densityMap = DensityMap::load(map, channel);
		densityMap->setFilter(densityMapFilter);
	}
}

void GrassLayer::setDensityMapFilter(MapFilter filter)
{
	densityMapFilter = filter;
	if (densityMap)
		densityMap->setFilter(densityMapFilter);
}

unsigned int GrassLayer::_populateGrassList_Uniform(PageInfo page, float *posBuff, unsigned int grassCount)
{
	float *posPtr = posBuff;

	//parent->rTable->resetRandomIndex();

	//No density map
	if (!minY && !maxY)
   {
		//No height range
		for (unsigned int i = 0; i < grassCount; ++i)
      {
			//Pick a random position
			float x = parent->rTable->getRangeRandom((float)page.bounds.left, (float)page.bounds.right);
			float z = parent->rTable->getRangeRandom((float)page.bounds.top, (float)page.bounds.bottom);

			//Add to list in within bounds (all four values of an entry are written together)
			if (!colorMap || (x >= mapBounds.left && x <= mapBounds.right && z >= mapBounds.top && z <= mapBounds.bottom))
			{
				*posPtr++ = x;
				*posPtr++ = z;
				*posPtr++ = parent->rTable->getUnitRandom();
				*posPtr++ = parent->rTable->getRangeRandom(0, (float)Math::TWO_PI);
			}
		}
	}
   else
   {
		//Height range
		Real min, max;
		if (minY) min = minY; else min = Math::NEG_INFINITY;
		if (maxY) max = maxY; else max = Math::POS_INFINITY;

		for (unsigned int i = 0; i < grassCount; ++i){
			//Pick a random position
			float x = parent->rTable->getRangeRandom((float)page.bounds.left, (float)page.bounds.right);
			float z = parent->rTable->getRangeRandom((float)page.bounds.top, (float)page.bounds.bottom);

			//Calculate height
			float y = (float)parent->heightFunction(x, z, parent->heightFunctionUserData);

			//Add to list if in range
			if (y >= min && y <= max){
				//Add to list in within bounds
				if (!colorMap){
					*posPtr++ = x;
					*posPtr++ = z;
					*posPtr++ = parent->rTable->getUnitRandom();
					*posPtr++ = parent->rTable->getRangeRandom(0, (float)Math::PI);
				} else if (x >= mapBounds.left && x <= mapBounds.right && z >= mapBounds.top && z <= mapBounds.bottom){
					*posPtr++ = x;
					*posPtr++ = z;
					*posPtr++ = parent->rTable->getUnitRandom();
					*posPtr++ = parent->rTable->getRangeRandom(0, (float)Math::PI);
				}
			}
		}
	}

	grassCount = (posPtr - posBuff) / 4;
	return grassCount;
}

unsigned int GrassLayer::_populateGrassList_UnfilteredDM(PageInfo page, float *posBuff, unsigned int grassCount)
{
	float *posPtr = posBuff;

	//parent->rTable->resetRandomIndex();

	//Use density map
	if (!minY && !maxY){
		//No height range
		for (unsigned int i = 0; i < grassCount; ++i){
			//Pick a random position
			float x = parent->rTable->getRangeRandom((float)page.bounds.left, (float)page.bounds.right);
			float z = parent->rTable->getRangeRandom((float)page.bounds.top, (float)page.bounds.bottom);

			//Determine whether this grass will be added based on the local density.
			//For example, if localDensity is .32, grasses will be added 32% of the time.
			if (parent->rTable->getUnitRandom() < densityMap->_getDensityAt_Unfiltered(x, z, mapBounds)){
				//Add to list
				*posPtr++ = x;
				*posPtr++ = z;
				*posPtr++ = parent->rTable->getUnitRandom();
				*posPtr++ = parent->rTable->getRangeRandom(0, (float)Math::TWO_PI);
			}
			else
			{
				parent->rTable->getUnitRandom();
				parent->rTable->getUnitRandom();
			}

		}
	} else {
		//Height range
		Real min, max;
		if (minY) min = minY; else min = Math::NEG_INFINITY;
		if (maxY) max = maxY; else max = Math::POS_INFINITY;

		for (unsigned int i = 0; i < grassCount; ++i){
			//Pick a random position
			float x = parent->rTable->getRangeRandom((float)page.bounds.left, (float)page.bounds.right);
			float z = parent->rTable->getRangeRandom((float)page.bounds.top, (float)page.bounds.bottom);

			//Determine whether this grass will be added based on the local density.
			//For example, if localDensity is .32, grasses will be added 32% of the time.
			if (parent->rTable->getUnitRandom() < densityMap->_getDensityAt_Unfiltered(x, z, mapBounds)){
				//Calculate height
				float y = (float)parent->heightFunction(x, z, parent->heightFunctionUserData);

				//Add to list if in range
				if (y >= min && y <= max){
					//Add to list
					*posPtr++ = x;
					*posPtr++ = z;
					*posPtr++ = parent->rTable->getUnitRandom();
					*posPtr++ = parent->rTable->getRangeRandom(0, (float)Math::TWO_PI);
				}
				else
				{
					parent->rTable->getUnitRandom();
					parent->rTable->getUnitRandom();
				}
			}
			else
			{
				parent->rTable->getUnitRandom();
				parent->rTable->getUnitRandom();
			}
		}
	}

	grassCount = (posPtr - posBuff) / 4;
	return grassCount;
}

unsigned int GrassLayer::_populateGrassList_BilinearDM(PageInfo page, float *posBuff, unsigned int grassCount)
{
	float *posPtr = posBuff;

	//parent->rTable->resetRandomIndex();

	if (!minY && !maxY){
		//No height range
		for (unsigned int i = 0; i < grassCount; ++i){
			//Pick a random position
			float x = parent->rTable->getRangeRandom((float)page.bounds.left, (float)page.bounds.right);
			float z = parent->rTable->getRangeRandom((float)page.bounds.top, (float)page.bounds.bottom);

			//Determine whether this grass will be added based on the local density.
			//For example, if localDensity is .32, grasses will be added 32% of the time.
			if (parent->rTable->getUnitRandom() < densityMap->_getDensityAt_Bilinear(x, z, mapBounds)){
				//Add to list
				*posPtr++ = x;
				*posPtr++ = z;
				*posPtr++ = parent->rTable->getUnitRandom();
				*posPtr++ = parent->rTable->getRangeRandom(0, (float)Math::TWO_PI);
			}
			else
			{
            // why???????????????????????????????????
				parent->rTable->getUnitRandom();
				parent->rTable->getUnitRandom();
			}
		}
	} else {
		//Height range
		Real min, max;
		if (minY) min = minY; else min = Math::NEG_INFINITY;
		if (maxY) max = maxY; else max = Math::POS_INFINITY;

		for (unsigned int i = 0; i < grassCount; ++i){
			//Pick a random position
			float x = parent->rTable->getRangeRandom((float)page.bounds.left, (float)page.bounds.right);
			float z = parent->rTable->getRangeRandom((float)page.bounds.top, (float)page.bounds.bottom);

			//Determine whether this grass will be added based on the local density.
			//For example, if localDensity is .32, grasses will be added 32% of the time.
			if (parent->rTable->getUnitRandom() < densityMap->_getDensityAt_Bilinear(x, z, mapBounds)){
				//Calculate height
				float y = (float)parent->heightFunction(x, z, parent->heightFunctionUserData);

				//Add to list if in range
				if (y >= min && y <= max){
					//Add to list
					*posPtr++ = x;
					*posPtr++ = z;
					*posPtr++ = parent->rTable->getUnitRandom();
					*posPtr++ = parent->rTable->getRangeRandom(0, (float)Math::TWO_PI);
				}
				else
				{
					parent->rTable->getUnitRandom();
					parent->rTable->getUnitRandom();
				}
			}
			else
			{
				parent->rTable->getUnitRandom();
				parent->rTable->getUnitRandom();
			}
		}
	}

	grassCount = (posPtr - posBuff) / 4;
	return grassCount;
}

unsigned int GrassLayer::_populateGrassList_Function(const PageInfo &page, float *posBuff, unsigned int grassCount)
{
	const Real min = minY ? minY : Math::NEG_INFINITY;
	const Real max = maxY ? maxY : Math::POS_INFINITY;
	float *posPtr = posBuff;
	for (unsigned int i = 0; i < grassCount; ++i)
	{
		//Always take five random numbers, so the rest stays where it is when the density changes
		const float x = parent->rTable->getRangeRandom((float)page.bounds.left, (float)page.bounds.right);
		const float z = parent->rTable->getRangeRandom((float)page.bounds.top, (float)page.bounds.bottom);
		const float threshold = parent->rTable->getUnitRandom();
		const float size = parent->rTable->getUnitRandom();
		const float rotation = parent->rTable->getRangeRandom(0, (float)Math::TWO_PI);
		if (threshold >= densityFunction(x, z))
			continue;

		if (minY || maxY)
		{
			const Real y = parent->heightFunction(x, z, parent->heightFunctionUserData);
			if (y < min || y > max)
				continue;
		}
		*posPtr++ = x;
		*posPtr++ = z;
		*posPtr++ = size;
		*posPtr++ = rotation;
	}
	return static_cast<unsigned int>((posPtr - posBuff) / 4);
}

void GrassLayer::setColorMap(const String &mapFile, MapChannel channel)
{
	if (colorMap){
		colorMap->unload();
		colorMap = NULL;
	}
	if (mapFile != ""){
		colorMap = ColorMap::load(mapFile, channel);
		colorMap->setFilter(colorMapFilter);
	}
}

void GrassLayer::setColorMap(TexturePtr map, MapChannel channel)
{
	if (colorMap){
		colorMap->unload();
		colorMap = NULL;
	}
	if (map){
		colorMap = ColorMap::load(map, channel);
		colorMap->setFilter(colorMapFilter);
	}
}

void GrassLayer::setColorMapFilter(MapFilter filter)
{
	colorMapFilter = filter;
	if (colorMap)
		colorMap->setFilter(colorMapFilter);
}

void GrassLayer::_updateShaders()
{
	if (shaderNeedsUpdate){
		shaderNeedsUpdate = false;

		//Proceed only if there is no custom vertex shader and the user's computer supports vertex shaders
		const RenderSystemCapabilities *caps = Root::getSingleton().getRenderSystem()->getCapabilities();
		if (caps->hasCapability(RSC_VERTEX_PROGRAM) && geom->getShadersEnabled())
		{
			//Calculate fade range
			float farViewDist = (float)geom->getDetailLevels().front()->getFarRange();
			float fadeRange = farViewDist / 1.2247449f;
			//Note: 1.2247449 ~= sqrt(1.5), which is necessary since the far view distance is measured from the centers
			//of pages, while the vertex shader needs to fade grass completely out (including the closest corner)
			//before the page center is out of range.

			//Generate a string ID that identifies the current set of vertex shader options
			Ogre::StringStream tmpName;
			tmpName << "GrassVS_";
			if (animate)
				tmpName << "anim_";
			if (blend)
				tmpName << "blend_";
			if (lighting)
				tmpName << "lighting_";
			tmpName << renderTechnique << "_";
			tmpName << fadeTechnique << "_";
			if (fadeTechnique == FADETECH_GROW || fadeTechnique == FADETECH_ALPHAGROW)
				tmpName << maxHeight << "_";
			tmpName << farViewDist << "_";
			tmpName << "vp";
			const String vsName = tmpName.str();

			//Generate a string ID that identifies the material combined with the vertex shader
			const String matName = material->getName() + "_" + (lighting ? PagedShadows::GetSignature() : "") + fmt::format("{:.2f}_", maxHeight) + vsName;

			//Check if the desired material already exists (if not, create it)
			MaterialPtr tmpMat = MaterialManager::getSingleton().getByName(matName);
			if (!tmpMat)
			{
				//Clone the original material
				tmpMat = material->clone(matName);

				//Disable lighting
				tmpMat->setLightingEnabled(false);
				//tmpMat->setReceiveShadows(false);

				//Check if the desired shader already exists (if not, compile it)
				String shaderLanguage;
				HighLevelGpuProgramPtr vertexShader = Ogre::static_pointer_cast<HighLevelGpuProgram>(HighLevelGpuProgramManager::getSingleton().getByName(vsName));
				const String unifiedLanguage = PagedD3D11::UnifiedShaderLanguage();
				if (!vertexShader && !unifiedLanguage.empty())
				{
					//Direct3D 11 / OpenGL 3+ / Vulkan: the unified shader file, lit per pixel
					String defines;
					if (lighting)
					{
						defines += "LIGHTING,";
					}
					if (animate)
					{
						defines += "ANIMATE,";
					}
					if (blend)
					{
						defines += "BLEND,";
					}
					if (renderTechnique == GRASSTECH_SPRITE)
					{
						defines += "GRASSTECH_SPRITE,";
					}
					if (fadeTechnique == FADETECH_ALPHA || fadeTechnique == FADETECH_ALPHAGROW)
					{
						defines += "FADETECH_ALPHA,";
					}
					if (fadeTechnique == FADETECH_GROW || fadeTechnique == FADETECH_ALPHAGROW)
					{
						defines += "FADETECH_GROW,";
					}
					vertexShader = PagedD3D11::GetUnifiedProgram(vsName, "Grass_vp.glsl", defines, GPT_VERTEX_PROGRAM);
					if (!vertexShader)
					{
						OGRE_EXCEPT(Exception::ERR_INTERNAL_ERROR, "Grass_vp.glsl (" + defines + ") does not compile, see the log", "GrassLayer::_updateShaders()");
					}
					shaderLanguage = unifiedLanguage;
				}
				else if (!vertexShader)
				{
					HighLevelGpuProgramManager& mgr = HighLevelGpuProgramManager::getSingleton();
					if (mgr.isLanguageSupported("hlsl"))
						shaderLanguage = "hlsl";
					else if(mgr.isLanguageSupported("glsl"))
						shaderLanguage = "glsl";
					else
						shaderLanguage = "cg";

					//Generate the grass shader
					String vertexProgSource;

					if(!shaderLanguage.compare("hlsl") || !shaderLanguage.compare("cg"))
					{

						{
							if (lighting)
								vertexProgSource = PagedLighting::Source(true);
							vertexProgSource +=
								"void main( \n"
								"	float4 iPosition : POSITION, \n"
								"	float4 iColor : COLOR, \n"
								"	float2 iUV       : TEXCOORD0,	\n"
								"	out float4 oPosition : POSITION, \n"
								"	out float4 oColor : COLOR, \n"
								"	out float oFog : FOG, \n"
								"	out float2 oUV       : TEXCOORD0,	\n";

							if (animate) vertexProgSource +=
								"	uniform float time,	\n"
								"	uniform float frequency,	\n"
								"	uniform float4 direction,	\n";

							if (fadeTechnique == FADETECH_GROW || fadeTechnique == FADETECH_ALPHAGROW) vertexProgSource +=
								"	uniform float grassHeight,	\n";

							if (renderTechnique == GRASSTECH_SPRITE || lighting) vertexProgSource +=
								"   float4 iNormal : NORMAL, \n";

							vertexProgSource +=
								"	uniform float4x4 worldViewProj,	\n"
								"	uniform float3 camPos, \n"
								"	uniform float fadeRange ) \n"
								"{	\n";
						}
						vertexProgSource +=
							"	oColor.rgb = iColor.rgb;   \n"
							"	float4 position = iPosition;	\n"
							"	float dist = distance(camPos.xz, position.xz);	\n";

						if (lighting)
						{
							vertexProgSource +=
							// grass is lit like the ground it grows on (normal up)
							"   oColor = float4(lightAmbient.xyz + pagedLighting(iPosition.xyz, float3(0, 1, 0), 1.0), 1.0) * iColor; \n";
						}
						else
						{
							vertexProgSource +=
							"   oColor.rgb = iColor.rgb;               \n";
						}

						if (fadeTechnique == FADETECH_ALPHA || fadeTechnique == FADETECH_ALPHAGROW) vertexProgSource +=
							//Fade out in the distance
							"	oColor.a = 2.0f - (2.0f * dist / fadeRange);   \n";
						else vertexProgSource +=
							"	oColor.a = 1.0f;   \n";

						vertexProgSource +=
							"	float oldposx = position.x;	\n";

						if (renderTechnique == GRASSTECH_SPRITE) vertexProgSource +=
							//Face the camera
							"	float3 dirVec = (float3)position - (float3)camPos;		\n"
							"	float3 p = normalize(cross(float4(0,1,0,0), dirVec));	\n"
							"	position += float4(p.x * iNormal.x, iNormal.y, p.z * iNormal.x, 0);	\n";

						if (animate) vertexProgSource +=
							"	if (iUV.y == 0.0f){	\n"
							//Wave grass in breeze
							"		float offset = sin(time + oldposx * frequency);	\n"
							"		position += direction * offset;	\n"
							"	}	\n";

						if (blend && animate) vertexProgSource +=
							"	else {	\n";
						else if (blend) vertexProgSource +=
							"	if (iUV.y != 0.0f){	\n";

						if (blend) vertexProgSource +=
							//Blend the base of nearby grass into the terrain
							"		oColor.a = clamp(oColor.a, 0, 1) * 4.0f * ((dist / fadeRange) - 0.1f);	\n"
							"	}	\n";

						if (fadeTechnique == FADETECH_GROW || fadeTechnique == FADETECH_ALPHAGROW) vertexProgSource +=
							"	float offset = (2.0f * dist / fadeRange) - 1.0f; \n"
							"	position.y -= grassHeight * clamp(offset, 0, 1); ";

						vertexProgSource +=
							"	oPosition = mul(worldViewProj, position);  \n"
							"	oFog = oPosition.w; \n";

						vertexProgSource +=
							"	oUV = iUV;\n"
							"}";
					}
					else
					{
						//Must be glsl
						if (lighting)
						{
							vertexProgSource = PagedLighting::Source(false);
						}

						if (animate)
						{
							vertexProgSource +=
							"uniform float time; \n"
							"uniform float frequency; \n"
							"uniform vec4 direction; \n";
						}

						if (fadeTechnique == FADETECH_GROW || fadeTechnique == FADETECH_ALPHAGROW)
						{
							vertexProgSource +=
							"uniform float grassHeight;	\n";
						}

						vertexProgSource +=
                            "uniform mat4 worldViewProj; \n"
							"uniform vec3 camPos; \n"
							"uniform float fadeRange; \n"
							"\n"
							"void main()"
							"{ \n"
							"    vec4 color = gl_Color; \n"
							"    vec4 position = gl_Vertex;	\n"
							"    float dist = distance(camPos.xz, position.xz);	\n";

						if (lighting)
						{
							vertexProgSource +=
							// grass is lit like the ground it grows on (normal up)
							"    color = vec4(lightAmbient.xyz + pagedLighting(gl_Vertex.xyz, vec3(0.0, 1.0, 0.0), 1.0), 1.0) * gl_Color; \n";
						}
						else
						{
							vertexProgSource +=
							"    color.xyz = gl_Color.xyz; \n";
						}

						if (fadeTechnique == FADETECH_ALPHA || fadeTechnique == FADETECH_ALPHAGROW)
						{
							vertexProgSource +=
							//Fade out in the distance
							"    color.w = 2.0 - (2.0 * dist / fadeRange); \n";
						}
						else
						{
							vertexProgSource +=
							"    color.w = 1.0; \n";
						}

						if (renderTechnique == GRASSTECH_SPRITE)
						{
							vertexProgSource +=
							//Face the camera
							"    vec3 dirVec = position.xyz - camPos.xyz; \n"
							"    vec3 p = normalize(cross(vec3(0.0,1.0,0.0), dirVec)); \n"
							"    position += vec4(p.x * gl_Normal.x, gl_Normal.y, p.z * gl_Normal.x, 0.0); \n";
						}

						if (animate)
						{
							vertexProgSource +=
							"    if (gl_MultiTexCoord0.y == 0.0) \n"
							"    { \n"
							//Wave grass in breeze
							"        position += direction * sin(time + gl_Vertex.x * frequency); \n"
							"    } \n";
						}

						if (blend && animate)
						{
							vertexProgSource +=
							"    else \n"
							"    { \n";
						}
						else if (blend)
						{
							vertexProgSource +=
							"    if (gl_MultiTexCoord0.y != 0.0) \n"
							"    { \n";
						}

						if (blend)
						{
							vertexProgSource +=
							//Blend the base of nearby grass into the terrain
							"        color.w = clamp(color.w, 0.0, 1.0) * 4.0 * ((dist / fadeRange) - 0.1); \n"
							"    } \n";
						}

						if (fadeTechnique == FADETECH_GROW || fadeTechnique == FADETECH_ALPHAGROW)
						{
							vertexProgSource +=
							"    position.y -= grassHeight * clamp((2.0 * dist / fadeRange) - 1.0, 0.0, 1.0); \n";
						}

						vertexProgSource +=
						"    gl_Position = worldViewProj * position; \n"
						"    gl_FrontColor = color; \n"
						"    gl_TexCoord[0] = gl_MultiTexCoord0; \n"
						"    gl_FogFragCoord = gl_Position.w; \n"
						"}";
					}

					vertexShader = HighLevelGpuProgramManager::getSingleton().createProgram(
						vsName,
						ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME,
						shaderLanguage, GPT_VERTEX_PROGRAM);

					vertexShader->setSource(vertexProgSource);

					if (shaderLanguage == "hlsl")
					{
						vertexShader->setParameter("target", "vs_2_0"); // vs_2_0: loop over the lights (PagedLighting)
						vertexShader->setParameter("entry_point", "main");
					}
					else if(shaderLanguage == "cg")
					{
						vertexShader->setParameter("profiles", "vs_1_1 arbvp1");
						vertexShader->setParameter("entry_point", "main");
					}
					// GLSL can only have one entry point "main".

					vertexShader->load();
				} else
				{
					shaderLanguage = vertexShader->getLanguage();
				}

				//Now the vertex shader (vertexShader) has either been found or just generated
				//(depending on whether or not it was already generated).

				//Apply the shader to the material
				Pass *pass = tmpMat->getTechnique(0)->getPass(0);
				pass->setVertexProgram(vsName);
				String fragmentDefines = "ALPHA_TEST,";
				if (lighting)
				{
					fragmentDefines += "LIGHTING,GRASS," + PagedLighting::Defines() + PagedShadows::Defines();
				}
				if (!unifiedLanguage.empty() && !PagedD3D11::ApplyUnifiedFragmentProgram(pass, fragmentDefines))
				{
					OGRE_EXCEPT(Exception::ERR_INTERNAL_ERROR, "Default_fp.glsl does not compile, see the log", "GrassLayer::_updateShaders()");
				}
				if (lighting)
				{
					PagedShadows::SetupReceiver(pass);
					if (pass->getFragmentProgramParameters()->_findNamedConstantDefinition("grassHeight") != nullptr)
					{
						pass->getFragmentProgramParameters()->setNamedConstant("grassHeight", static_cast<float>(maxHeight));
					}
				}

				GpuProgramParametersSharedPtr params = pass->getVertexProgramParameters();
				// RoR: the shader compiler drops uniforms the generated shader doesn't use (e.g. 'camPos'
				// without fading) - setting them must not abort the terrain loading.
				params->setIgnoreMissingParams(true);
                params->setNamedAutoConstant("worldViewProj", GpuProgramParameters::ACT_WORLDVIEWPROJ_MATRIX);
				params->setNamedAutoConstant("camPos", GpuProgramParameters::ACT_CAMERA_POSITION_OBJECT_SPACE);
				params->setNamedAutoConstant("fadeRange", GpuProgramParameters::ACT_CUSTOM, 1);

				if (animate){
					params->setNamedAutoConstant("time", GpuProgramParameters::ACT_CUSTOM, 1);
					params->setNamedAutoConstant("frequency", GpuProgramParameters::ACT_CUSTOM, 1);
					params->setNamedAutoConstant("direction", GpuProgramParameters::ACT_CUSTOM, 4);
				}

				if (lighting){
					PagedLighting::SetParameters(pass);
				}

				if (fadeTechnique == FADETECH_GROW || fadeTechnique == FADETECH_ALPHAGROW){
					params->setNamedAutoConstant("grassHeight", GpuProgramParameters::ACT_CUSTOM, 1);
					params->setNamedConstant("grassHeight", maxHeight * 1.05f);
				}

				pass->getVertexProgramParameters()->setNamedConstant("fadeRange", fadeRange);
			}
			//Now the material (tmpMat) has either been found or just created (depending on whether or not it was already
			//created). The appropriate vertex shader should be applied and the material is ready for use.

			_updateShadowMaterial(*tmpMat, fadeRange);

			//Apply the new material
			material = tmpMat;
		}
	}
}


/// Same shape as the grass, but lower and lower towards the end of its range: the shadows don't end at a line
void GrassLayer::_updateShadowMaterial(Material &grassMaterial, float fadeRange)
{
	shadowMaterial.reset();
	shadowRange = lighting ? std::min(PagedShadows::GetSmallCasterRange(maxHeight), fadeRange) : 0.f;
	if (shadowRange <= 0.f)
		return;

	const String name = fmt::format("{}|{:.2f}|{:.2f}/ShadowCaster", grassMaterial.getName(), shadowRange, maxHeight);
	MaterialPtr caster = MaterialManager::getSingleton().getByName(name, grassMaterial.getGroup());
	if (!caster)
	{
		const String defines = String(animate ? "ANIMATE," : "") + (renderTechnique == GRASSTECH_SPRITE ? "GRASSTECH_SPRITE," : "") + "FADETECH_GROW,SHADOW_CASTER,";
		const HighLevelGpuProgramPtr vertexShader = PagedD3D11::GetUnifiedProgram("GrassShadowVS_" + defines, "Grass_vp.glsl", defines, GPT_VERTEX_PROGRAM);
		if (!vertexShader)
			return;

		const Pass *source = grassMaterial.getTechnique(0)->getPass(0);
		if (source->getNumTextureUnitStates() == 0)
			return;

		caster = MaterialManager::getSingleton().create(name, grassMaterial.getGroup());
		caster->setReceiveShadows(false);
		Pass *pass = caster->getTechnique(0)->getPass(0);
		pass->setLightingEnabled(false);
		if (source->getAlphaRejectFunction() != CMPF_ALWAYS_PASS)
			pass->setAlphaRejectSettings(source->getAlphaRejectFunction(), source->getAlphaRejectValue());
		else
			pass->setAlphaRejectSettings(CMPF_GREATER_EQUAL, 128); //See-through grass
		pass->setCullingMode(source->getCullingMode());
		pass->setManualCullingMode(source->getManualCullingMode());
		//No depth bias: grass has no shadows from itself, and it would push the shadows away from the blades
		pass->addTextureUnitState(OGRE_NEW TextureUnitState(pass, *source->getTextureUnitState(0)));
		pass->setVertexProgram(vertexShader->getName());
		if (!PagedD3D11::ApplyUnifiedFragmentProgram(pass, "ALPHA_TEST,"))
		{
			MaterialManager::getSingleton().remove(caster);
			return;
		}

		GpuProgramParametersSharedPtr params = pass->getVertexProgramParameters();
		params->setIgnoreMissingParams(true);
		params->setNamedAutoConstant("worldViewProj", GpuProgramParameters::ACT_WORLDVIEWPROJ_MATRIX);
		params->setNamedAutoConstant("camPos", GpuProgramParameters::ACT_LOD_CAMERA_POSITION_OBJECT_SPACE); //The viewer, not the light
		if (renderTechnique == GRASSTECH_SPRITE)
			params->setNamedAutoConstant("lightPos", GpuProgramParameters::ACT_CAMERA_POSITION_OBJECT_SPACE);
		params->setNamedConstant("fadeRange", shadowRange);
		params->setNamedConstant("grassHeight", maxHeight * 1.05f);
		caster->load();
	}
	shadowMaterial = caster;
	for (Technique *technique : grassMaterial.getTechniques())
	{
		technique->setShadowCasterMaterial(shadowMaterial);
	}
	PagedShadows::SetupCaster(grassMaterial);
}

unsigned long GrassPage::GUID = 0;

void GrassPage::init(PagedGeometry *geom, const Ogre::Any &data)
{
	sceneMgr = geom->getSceneManager();
	rootNode = geom->getSceneNode();
}

GrassPage::~GrassPage()
{
	removeEntities();
}

void GrassPage::addEntity(Entity *entity, const Vector3 &position, const Quaternion &rotation, const Vector3 &scale, const Ogre::ColourValue &color)
{
	SceneNode *node = rootNode->createChildSceneNode();
	node->setPosition(position);
	nodeList.push_back(node);

	node->attachObject(entity);
}

void GrassPage::removeEntities()
{
	std::list<SceneNode*>::iterator i;
	for (i = nodeList.begin(); i != nodeList.end(); ++i)
	{
		SceneNode *node = *i;
		int numObjs = node->numAttachedObjects();
		for(int j = 0; j < numObjs; j++)
		{
			Entity *ent = static_cast<Entity*>(node->getAttachedObject(j));
			if(!ent) continue;
			// remove the mesh
			MeshManager::getSingleton().remove(ent->getMesh()->getName());
			// then the entity
			sceneMgr->destroyEntity(ent);
			// and finally the scene node
			sceneMgr->destroySceneNode(node);
		}
	}
	nodeList.clear();
}

void GrassPage::setVisible(bool visible)
{
	std::list<SceneNode*>::iterator i;
	for (i = nodeList.begin(); i != nodeList.end(); ++i){
		SceneNode *node = *i;
		node->setVisible(visible);
	}
}


}
