/*-------------------------------------------------------------------------------------
Copyright (c) 2006 John Judnich

This software is provided 'as-is', without any express or implied warranty. In no event will the authors be held liable for any damages arising from the use of this software.
Permission is granted to anyone to use this software for any purpose, including commercial applications, and to alter it and redistribute it freely, subject to the following restrictions:
1. The origin of this software must not be misrepresented; you must not claim that you wrote the original software. If you use this software in a product, an acknowledgment in the product documentation would be appreciated but is not required.
2. Altered source versions must be plainly marked as such, and must not be misrepresented as being the original software.
3. This notice may not be removed or altered from any source distribution.
-------------------------------------------------------------------------------------*/

#include <OgreRoot.h>
#include <OgrePrerequisites.h>
#include <OgrePixelFormat.h>
#include <OgreTexture.h>
#include <OgreTextureManager.h>
#include <OgreHardwarePixelBuffer.h>
#include <OgreRenderSystem.h>
#include <OgreString.h>
#include <OgreStringConverter.h>
#include <OgreImage.h>
#include <OgreLogManager.h>

#include "PropertyMaps.h"
#include "PagedGeometry.h"

using namespace Ogre;

namespace Forests {

static void DecodeDxtColourBlock(const uint8* b, uint8 rgba[16][4], bool allow_1bit_alpha)
{
	const uint16 c0 = (uint16)(b[0] | (b[1] << 8));
	const uint16 c1 = (uint16)(b[2] | (b[3] << 8));
	uint8 pal[4][4];
	auto expand = [](uint16 c, uint8* o)
	{
		o[0] = (uint8)(((c >> 11) & 31) * 255 / 31);
		o[1] = (uint8)(((c >> 5) & 63) * 255 / 63);
		o[2] = (uint8)((c & 31) * 255 / 31);
		o[3] = 255;
	};
	expand(c0, pal[0]);
	expand(c1, pal[1]);
	for (int k = 0; k < 3; ++k)
	{
		if (c0 > c1 || !allow_1bit_alpha)
		{
			pal[2][k] = (uint8)((2 * pal[0][k] + pal[1][k]) / 3);
			pal[3][k] = (uint8)((pal[0][k] + 2 * pal[1][k]) / 3);
		}
		else
		{
			pal[2][k] = (uint8)((pal[0][k] + pal[1][k]) / 2);
			pal[3][k] = 0;
		}
	}
	pal[2][3] = 255;
	pal[3][3] = (c0 > c1 || !allow_1bit_alpha) ? 255 : 0;
	const uint32 idx = (uint32)(b[4] | (b[5] << 8) | (b[6] << 16) | ((uint32)b[7] << 24));
	for (int i = 0; i < 16; ++i)
		memcpy(rgba[i], pal[(idx >> (2 * i)) & 3], 4);
}

/// DXT1/3/5 (BC1-3) to RGBA on the CPU. OGRE's DDS codec only decompresses if the render system has no DXT support,
/// so density/colour maps stored as compressed DDS can't be converted with bulkPixelConversion().
static bool DecompressDxt(const Image& src, Image& dst)
{
	const PixelFormat pf = src.getFormat();
	const bool dxt1 = (pf == PF_DXT1), dxt3 = (pf == PF_DXT2 || pf == PF_DXT3), dxt5 = (pf == PF_DXT4 || pf == PF_DXT5);
	if (!dxt1 && !dxt3 && !dxt5)
		return false;

	const uint32 w = src.getWidth(), h = src.getHeight();
	dst.create(PF_BYTE_RGBA, w, h);
	const uint8* in = src.getData();
	uint8* out = dst.getData();
	const size_t block_size = dxt1 ? 8 : 16;

	for (uint32 by = 0; by < (h + 3) / 4; ++by)
	{
		for (uint32 bx = 0; bx < (w + 3) / 4; ++bx, in += block_size)
		{
			uint8 rgba[16][4];
			DecodeDxtColourBlock(dxt1 ? in : in + 8, rgba, dxt1);
			if (dxt3)
			{
				for (int i = 0; i < 16; ++i)
				{
					const uint8 nib = (in[i / 2] >> ((i & 1) * 4)) & 15;
					rgba[i][3] = (uint8)(nib * 17);
				}
			}
			else if (dxt5)
			{
				const uint8 a0 = in[0], a1 = in[1];
				uint8 apal[8] = { a0, a1 };
				for (int k = 1; k < 7; ++k)
				{
					if (a0 > a1)
						apal[k + 1] = (uint8)(((7 - k) * a0 + k * a1) / 7);
					else if (k < 5)
						apal[k + 1] = (uint8)(((5 - k) * a0 + k * a1) / 5);
				}
				if (a0 <= a1) { apal[6] = 0; apal[7] = 255; }
				uint64 bits = 0;
				for (int k = 0; k < 6; ++k)
					bits |= (uint64)in[2 + k] << (8 * k);
				for (int i = 0; i < 16; ++i)
					rgba[i][3] = apal[(bits >> (3 * i)) & 7];
			}
			for (int i = 0; i < 16; ++i)
			{
				const uint32 x = bx * 4 + (i & 3), y = by * 4 + (i >> 2);
				if (x < w && y < h)
					memcpy(out + (y * w + x) * 4, rgba[i], 4);
			}
		}
	}
	return true;
}

ColourValue GetMeanColour(const Image& image, bool hasAlpha)
{
	Image raw;
	if (PixelUtil::isCompressed(image.getFormat()) && !DecompressDxt(image, raw))
		OGRE_EXCEPT(Exception::ERR_NOT_IMPLEMENTED, "unsupported compressed format " + PixelUtil::getFormatName(image.getFormat()), "GetMeanColour");
	const Image& source = PixelUtil::isCompressed(image.getFormat()) ? raw : image;

	const uint32 NUM_SAMPLES = 128; // In each direction
	const uint32 stepX = std::max<uint32>(source.getWidth() / NUM_SAMPLES, 1), stepY = std::max<uint32>(source.getHeight() / NUM_SAMPLES, 1);
	ColourValue sum(0.f, 0.f, 0.f, 0.f);
	for (uint32 y = 0; y < source.getHeight(); y += stepY)
	{
		for (uint32 x = 0; x < source.getWidth(); x += stepX)
		{
			const ColourValue colour = source.getColourAt(x, y, 0);
			sum += ColourValue(colour.r, colour.g, colour.b, 1.f) * (hasAlpha ? colour.a : 1.f);
		}
	}
	return (sum.a > 0.f) ? ColourValue(sum.r / sum.a, sum.g / sum.a, sum.b / sum.a) : ColourValue::White;
}

/// Reads the pixels of a map texture into 'dst' (converting the format).
/// Reads the image file instead of the GPU texture: GPU read-back (blitToMemory) is not reliable on
/// all render systems (Direct3D11 returns zeros -> no grass / transparent grass).
static void ReadMapPixels(const TexturePtr& map, const HardwarePixelBufferSharedPtr& buff, const PixelBox& dst)
{
	try
	{
		Image img;
		img.load(map->getName(), map->getGroup());
		if (PixelUtil::isCompressed(img.getFormat()))
		{
			Image raw;
			if (!DecompressDxt(img, raw))
				OGRE_EXCEPT(Exception::ERR_NOT_IMPLEMENTED, "unsupported compressed format " + PixelUtil::getFormatName(img.getFormat()), "ReadMapPixels");
			img = raw;
		}
		if (img.getWidth() != dst.getWidth() || img.getHeight() != dst.getHeight())
			img.resize((ushort)dst.getWidth(), (ushort)dst.getHeight());
		PixelUtil::bulkPixelConversion(img.getPixelBox(), dst);
		LogManager::getSingleton().logMessage("[RoR|PagedGeometry] map '" + map->getName() + "' read from image file");
		return;
	}
	catch (Ogre::Exception& e)
	{
		LogManager::getSingleton().logMessage("[RoR|PagedGeometry] map '" + map->getName() + "' image read failed, using GPU read-back: " + e.getDescription());
	}
	buff->blitToMemory(dst);
}

/// Texel pair and weights for a bilinear lookup with clamp-to-edge: the last row and column are
/// interpolated with themselves instead of reading past the map
struct BilinearTexels
{
	uint32 x0, x1, z0, z1;
	Ogre::Real xRatio, zRatio;
};

static BilinearTexels GetBilinearTexels(Ogre::Real x, Ogre::Real z, const TRect<Ogre::Real> &mapBounds, uint32 mapWidth, uint32 mapHeight)
{
	const Ogre::Real xf = Math::Clamp<Ogre::Real>(mapWidth * (x - mapBounds.left) / mapBounds.width() - 0.5f, 0.f, Ogre::Real(mapWidth - 1));
	const Ogre::Real zf = Math::Clamp<Ogre::Real>(mapHeight * (z - mapBounds.top) / mapBounds.height() - 0.5f, 0.f, Ogre::Real(mapHeight - 1));
	BilinearTexels t;
	t.x0 = uint32(xf);
	t.z0 = uint32(zf);
	t.x1 = std::min(t.x0 + 1, mapWidth - 1);
	t.z1 = std::min(t.z0 + 1, mapHeight - 1);
	t.xRatio = xf - t.x0;
	t.zRatio = zf - t.z0;
	return t;
}

/// Texel for a nearest lookup; float rounding can put x == right on index == width
static uint32 GetNearestTexel(Ogre::Real pos, Ogre::Real start, Ogre::Real size, uint32 count)
{
	return std::min(uint32(count * (pos - start) / size), count - 1);
}

std::map<String, DensityMap*> DensityMap::selfList;

DensityMap *DensityMap::load(const String &fileName, MapChannel channel)
{
	//Load image
	TexturePtr map = TextureManager::getSingleton().load(fileName, ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, TEX_TYPE_2D, 0);

	//Copy image to pixelbox
	return load(map, channel);
}

DensityMap *DensityMap::load(TexturePtr texture, MapChannel channel)
{
	const String key = texture->getName() + StringConverter::toString((int)channel);

	std::map<String, DensityMap*>::iterator i;
	i = selfList.find(key);

	DensityMap *m;
	if (i != selfList.end())
		m = i->second;
	else
		m = new DensityMap(texture, channel);

	++(m->refCount);
	return m;
}

void DensityMap::unload()
{
	--refCount;
	if (refCount == 0)
		delete this;
}

DensityMap::~DensityMap()
{
	assert(pixels);
	delete[] static_cast<uint8*>(pixels->data);
	delete pixels;

	//Remove self from selfList
	selfList.erase(selfKey);
}

DensityMap::DensityMap(TexturePtr map, MapChannel channel)
{
	assert(map.isNull() == false);
	filter = MAPFILTER_BILINEAR;

	//Add self to selfList
	selfKey = map->getName() + StringConverter::toString((int)channel);
	selfList.insert(std::pair<String, DensityMap*>(selfKey, this));
	refCount = 0;

	//Get the texture buffer
	HardwarePixelBufferSharedPtr buff = map->getBuffer();

	//Prepare a PixelBox (8-bit greyscale) to receive the density values
	pixels = new PixelBox(Box(0, 0, buff->getWidth(), buff->getHeight()), PF_BYTE_L);
	pixels->data = new uint8[pixels->getConsecutiveSize()];

	if (channel == CHANNEL_COLOR){
		//Copy to the greyscale density map directly if no channel extraction is necessary
		ReadMapPixels(map, buff, *pixels);
	} else {
		//If channel extraction is necessary, first convert to a PF_R8G8B8A8 format PixelBox
		//This is necessary for the code below to properly extract the desired channel
		PixelBox tmpPixels(Box(0, 0, buff->getWidth(), buff->getHeight()), PF_R8G8B8A8);
		tmpPixels.data = new uint8[tmpPixels.getConsecutiveSize()];
		ReadMapPixels(map, buff, tmpPixels);

		//Pick out a channel from the pixel buffer
		size_t channelOffset;
		switch (channel){
			case CHANNEL_RED: channelOffset = 3; break;
			case CHANNEL_GREEN: channelOffset = 2; break;
			case CHANNEL_BLUE: channelOffset = 1; break;
			case CHANNEL_ALPHA: channelOffset = 0; break;
			default: OGRE_EXCEPT(Exception::ERR_INVALIDPARAMS, "Invalid channel", "GrassLayer::setDensityMap()"); break;
		}

		//And copy that channel into the density map
		uint8 *inputPtr = (uint8*)tmpPixels.data + channelOffset;
		uint8 *outputPtr = (uint8*)pixels->data;
		uint8 *outputEndPtr = outputPtr + pixels->getConsecutiveSize();
		while (outputPtr != outputEndPtr){
			*outputPtr++ = *inputPtr;
			inputPtr += 4;
		}

		//Finally, delete the temporary PF_R8G8B8A8 pixel buffer
		delete[] static_cast<uint8*>(tmpPixels.data);
	}
}


//Returns the density map value at the given location
//Make sure a density map exists before calling this.
Ogre::Real DensityMap::_getDensityAt_Unfiltered(Ogre::Real x, Ogre::Real z, const TRect<Real> &mapBounds)
{
	assert(pixels);

	// Early out if the coordinates are outside map bounds.
	if(x < mapBounds.left || x >= mapBounds.right || z < mapBounds.top || z >= mapBounds.bottom)
      return 0.f;

	size_t mapWidth = pixels->getWidth(), mapHeight = pixels->getHeight();

/* not needed anymore
#if OGRE_PLATFORM != OGRE_PLATFORM_APPLE
	// Patch incorrect PixelBox::getWidth() in OpenGL mode
	if (Root::getSingleton().getRenderSystem()->getName() == "OpenGL Rendering Subsystem")
		--mapWidth;
#endif //OGRE_PLATFORM_APPLE
*/

	size_t xindex = GetNearestTexel(x, mapBounds.left, mapBounds.width(), uint32(mapWidth));
	size_t zindex = GetNearestTexel(z, mapBounds.top, mapBounds.height(), uint32(mapHeight));

	uint8 *data = reinterpret_cast<uint8*>(pixels->data);
	return data[mapWidth * zindex + xindex] * 0.00392157f; // 1/255.0f;
}

//Returns the density map value at the given location with bilinear filtering
//Make sure a density map exists before calling this.
Ogre::Real DensityMap::_getDensityAt_Bilinear(Ogre::Real x, Ogre::Real z, const TRect<Ogre::Real> &mapBounds)
{
	assert(pixels);

	// Early out if the coordinates are outside map bounds.
	if(x < mapBounds.left || x >= mapBounds.right || z < mapBounds.top || z >= mapBounds.bottom)
		return 0.f;

	uint32 mapWidth = (uint32)pixels->getWidth();
	uint32 mapHeight = (uint32)pixels->getHeight();

/* not needed anymore
#if OGRE_PLATFORM != OGRE_PLATFORM_APPLE
	//Patch incorrect PixelBox::getWidth() in OpenGL mode
	if (Root::getSingleton().getRenderSystem()->getName() == "OpenGL Rendering Subsystem")
		--mapWidth;
#endif //OGRE_PLATFORM_APPLE
*/

	const BilinearTexels t = GetBilinearTexels(x, z, mapBounds, mapWidth, mapHeight);
	Ogre::Real xRatio = t.xRatio;
	Ogre::Real xRatioInv = 1.f - xRatio;
	Ogre::Real zRatio = t.zRatio;
	Ogre::Real zRatioInv = 1.f - zRatio;

	uint8 *data = (uint8*)pixels->data;

	Ogre::Real val11 = data[mapWidth * t.z0 + t.x0] * 0.0039215686274509803921568627451f;
	Ogre::Real val21 = data[mapWidth * t.z0 + t.x1] * 0.0039215686274509803921568627451f;
	Ogre::Real val12 = data[mapWidth * t.z1 + t.x0] * 0.0039215686274509803921568627451f;
	Ogre::Real val22 = data[mapWidth * t.z1 + t.x1] * 0.0039215686274509803921568627451f;

	Ogre::Real val1 = xRatioInv * val11 + xRatio * val21;
	Ogre::Real val2 = xRatioInv * val12 + xRatio * val22;

	return zRatioInv * val1 + zRatio * val2;
}



//----------------------------------------------------------------------------------------------

std::map<String, ColorMap*> ColorMap::selfList;

ColorMap *ColorMap::load(const String &fileName, MapChannel channel)
{
	//Load image
	TexturePtr map = TextureManager::getSingleton().load(fileName, ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);

	//Copy image to pixelbox
	return load(map, channel);
}

ColorMap *ColorMap::load(TexturePtr texture, MapChannel channel)
{
	const String key = texture->getName() + StringConverter::toString((int)channel);

	std::map<String, ColorMap*>::iterator i;
	i = selfList.find(key);

	ColorMap *m;
	if (i != selfList.end())
		m = i->second;
	else
		m = new ColorMap(texture, channel);

	++(m->refCount);
	return m;
}

void ColorMap::unload()
{
	--refCount;
	if (refCount == 0)
		delete this;
}

ColorMap::~ColorMap()
{
	assert(pixels);
	delete[] static_cast<uint8*>(pixels->data);
	delete pixels;

	//Remove self from selfList
	selfList.erase(selfKey);
}

ColorMap::ColorMap(TexturePtr map, MapChannel channel)
{
	assert(map.isNull() == false);
	filter = MAPFILTER_BILINEAR;

	//Add self to selfList
	selfKey = map->getName() + StringConverter::toString((int)channel);
	selfList.insert(std::pair<String, ColorMap*>(selfKey, this));
	refCount = 0;

	//Get the texture buffer
	HardwarePixelBufferSharedPtr buff = map->getBuffer();

	//Prepare a PixelBox (24-bit RGB) to receive the color values
#if OGRE_VERSION_MAJOR >= 13
	// OGRE 13+: vertex colours are always VET_UBYTE4_NORM (RGBA byte order, same layout as the old VET_COLOUR_ABGR)
	VertexElementType format = VET_COLOUR_ABGR;
#else
	VertexElementType format = Root::getSingleton().getRenderSystem()->getColourVertexElementType();
#endif
	switch (format){
#if OGRE_VERSION_MAJOR < 13
		case VET_COLOUR_ARGB:
			//DirectX9
			pixels = new PixelBox(Box(0, 0, buff->getWidth(), buff->getHeight()), PF_A8R8G8B8);
			break;
#endif
		case VET_COLOUR_ABGR:
			//OpenGL
			pixels = new PixelBox(Box(0, 0, buff->getWidth(), buff->getHeight()), PF_A8B8G8R8);
			//Patch for Ogre's incorrect blitToMemory() when copying from PF_L8 in OpenGL
			if (buff->getFormat() == PF_L8)
				channel = CHANNEL_RED;
			break;
		default:
			OGRE_EXCEPT(Exception::ERR_INVALIDPARAMS, "Unknown RenderSystem color format", "GrassLayer::setColorMap()");
			break;
	}

	pixels->data = new uint8[pixels->getConsecutiveSize()];

	if (channel == CHANNEL_COLOR){
		//Copy to the color map directly if no channel extraction is necessary
		ReadMapPixels(map, buff, *pixels);
	} else {
		//If channel extraction is necessary, first convert to a PF_R8G8B8A8 format PixelBox
		//This is necessary for the code below to properly extract the desired channel
		PixelBox tmpPixels(Box(0, 0, buff->getWidth(), buff->getHeight()), PF_R8G8B8A8);
		tmpPixels.data = new uint8[tmpPixels.getConsecutiveSize()];
		ReadMapPixels(map, buff, tmpPixels);

		//Pick out a channel from the pixel buffer
		size_t channelOffset;
		switch (channel){
			case CHANNEL_RED: channelOffset = 3; break;
			case CHANNEL_GREEN: channelOffset = 2; break;
			case CHANNEL_BLUE: channelOffset = 1; break;
			case CHANNEL_ALPHA: channelOffset = 0; break;
			default: OGRE_EXCEPT(Exception::ERR_INVALIDPARAMS, "Invalid channel", "ColorMap::ColorMap()"); break;
		}

		//And copy that channel into the density map
		uint8 *inputPtr = (uint8*)tmpPixels.data + channelOffset;
		uint8 *outputPtr = (uint8*)pixels->data;
		uint8 *outputEndPtr = outputPtr + pixels->getConsecutiveSize();
		while (outputPtr != outputEndPtr){
			*outputPtr++ = *inputPtr;
			*outputPtr++ = *inputPtr;
			*outputPtr++ = *inputPtr;
			*outputPtr++ = 0xFF;	//Full alpha
			inputPtr += 4;
		}

		//Finally, delete the temporary PF_R8G8B8A8 pixel buffer
		delete[] static_cast<uint8*>(tmpPixels.data);
	}
}

//Returns the color map value at the given location
uint32 ColorMap::_getColorAt(Ogre::Real x, Ogre::Real z, const TRect<Real> &mapBounds)
{
	assert(pixels);

	// Early out if the coordinates are outside map bounds.
	if(x < mapBounds.left || x >= mapBounds.right || z < mapBounds.top || z >= mapBounds.bottom)
	{
		return 0xFFFFFFFF;
	}

	uint32 mapWidth = (uint32)pixels->getWidth();
	uint32 mapHeight = (uint32)pixels->getHeight();

	uint32 xindex = GetNearestTexel(x, mapBounds.left, mapBounds.width(), mapWidth);
	uint32 zindex = GetNearestTexel(z, mapBounds.top, mapBounds.height(), mapHeight);

	uint32 *data = (uint32*)pixels->data;
	return data[mapWidth * zindex + xindex];
}

uint32 ColorMap::_interpolateColor(uint32 color1, uint32 color2, Ogre::Real ratio, Ogre::Real ratioInv)
{
	uint8 a1 = (color1 & 0xFF);
	uint8 b1 = (color1 >> 8 & 0xFF);
	uint8 c1 = (color1 >> 16 & 0xFF);
	uint8 d1 = (color1 >> 24 & 0xFF);

	uint8 a2 = (color2 & 0xFF);
	uint8 b2 = (color2 >> 8 & 0xFF);
	uint8 c2 = (color2 >> 16 & 0xFF);
	uint8 d2 = (color2 >> 24 & 0xFF);

	uint8 a = uint8(ratioInv * a1 + ratio * a2);
	uint8 b = uint8(ratioInv * b1 + ratio * b2);
	uint8 c = uint8(ratioInv * c1 + ratio * c2);
	uint8 d = uint8(ratioInv * d1 + ratio * d2);

	return a | (b << 8) | (c << 16) | (d << 24);
}

uint32 ColorMap::_getColorAt_Bilinear(Ogre::Real x, Ogre::Real z, const TRect<Real> &mapBounds)
{
	assert(pixels);

	// Early out if the coordinates are outside map bounds.
	if(x < mapBounds.left || x >= mapBounds.right || z < mapBounds.top || z >= mapBounds.bottom)
	{
		return 0xFFFFFFFF;
	}

	uint32 mapWidth = (uint32)pixels->getWidth();
	uint32 mapHeight = (uint32)pixels->getHeight();
	const BilinearTexels t = GetBilinearTexels(x, z, mapBounds, mapWidth, mapHeight);
	Ogre::Real xRatio = t.xRatio;
	Ogre::Real xRatioInv = 1.f - xRatio;
	Ogre::Real zRatio = t.zRatio;
	Ogre::Real zRatioInv = 1.f - zRatio;

	uint32 *data = (uint32*)pixels->data;

	uint32 val11 = data[mapWidth * t.z0 + t.x0];
	uint32 val21 = data[mapWidth * t.z0 + t.x1];
	uint32 val12 = data[mapWidth * t.z1 + t.x0];
	uint32 val22 = data[mapWidth * t.z1 + t.x1];

	uint32 val1 = _interpolateColor(val11, val21, xRatio, xRatioInv);
	uint32 val2 = _interpolateColor(val12, val22, xRatio, xRatioInv);

	uint32 val = _interpolateColor(val1, val2, zRatio, zRatioInv);

	return val;
}
}
