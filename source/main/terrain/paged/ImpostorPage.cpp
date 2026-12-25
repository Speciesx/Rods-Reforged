/*-------------------------------------------------------------------------------------
Copyright (c) 2006 John Judnich
Modified 2008 by Erik Hjortsberg (erik.hjortsberg@iteam.se)

This software is provided 'as-is', without any express or implied warranty. In no event will the authors be held liable for any damages arising from the use of this software.
Permission is granted to anyone to use this software for any purpose, including commercial applications, and to alter it and redistribute it freely, subject to the following restrictions:
    1. The origin of this software must not be misrepresented; you must not claim that you wrote the original software. If you use this software in a product, an acknowledgment in the product documentation would be appreciated but is not required.
    2. Altered source versions must be plainly marked as such, and must not be misrepresented as being the original software.
    3. This notice may not be removed or altered from any source distribution.
-------------------------------------------------------------------------------------*/

//ImpostorPage.cpp
//ImposterPage is an extension to PagedGeometry which displays entities as imposters.
//-------------------------------------------------------------------------------------

#include <OgreRoot.h>
#include <OgreTimer.h>
#include <OgreCamera.h>
#include <OgreVector.h>
#include <OgreQuaternion.h>
#include <OgreEntity.h>
#include <OgreSubEntity.h>
#include <OgreHardwarePixelBuffer.h>
#include <OgreViewport.h>
#include <OgreTechnique.h>

#include "ImpostorPage.h"
#include "PagedD3D11.h"
#include "StaticBillboardSet.h"

using namespace Ogre;
using namespace Forests;

// static members initialization
Ogre::uint  Forests::ImpostorPage::s_nImpostorResolution    = 256;
Ogre::uint  Forests::ImpostorPage::s_nSelfInstances         = 0;
Ogre::uint  Forests::ImpostorPage::s_nUpdateInstanceID      = 0;
ColourValue Forests::ImpostorPage::s_clrImpostorBackground  = ColourValue(0.0f, 0.3f, 0.0f, 0.0f);
BillboardOrigin Forests::ImpostorPage::s_impostorPivot      = BBO_CENTER;



//-----------------------------------------------------------------------------
/// Default constructor
ImpostorPage::ImpostorPage() :
m_pSceneMgr    (NULL),
m_pPagedGeom   (NULL),
m_blendMode    (ALPHA_REJECT_IMPOSTOR),
m_nInstanceID  (0),
m_nAveCount    (0),
m_vecCenter    (0, 0, 0)
{
   ++s_nSelfInstances;
}


//-----------------------------------------------------------------------------
/// Destructor
ImpostorPage::~ImpostorPage()
{
   this->removeEntities();
   m_instanced_impostors.reset(); // The last page takes the materials with it, before their resource group goes
   TImpostorBatchs::iterator iter = m_mapImpostorBatches.begin(), iend = m_mapImpostorBatches.end();
   while (iter != iend)
   {
      delete iter->second;
      ++iter;
   }

   if (--s_nSelfInstances == 0 && m_pSceneMgr)
   {
      // RoR: the shared nodes belong to the scene root (see init()), not to the PagedGeometry of the
      // last impostor page - with several tree layers that one never had them (exception on unload).
      // They may also be gone already (scene cleared).
      if (m_pSceneMgr->hasSceneNode("ImpostorPage::renderNode"))
         m_pSceneMgr->destroySceneNode("ImpostorPage::renderNode");
      if (m_pSceneMgr->hasSceneNode("ImpostorPage::cameraNode"))
         m_pSceneMgr->destroySceneNode("ImpostorPage::cameraNode");

      ResourceGroupManager::getSingleton().destroyResourceGroup("Impostors");
   }
}


//-----------------------------------------------------------------------------
///
void ImpostorPage::init(PagedGeometry *geom, const Ogre::Any &data)
{
   assert(geom && "Null pointer to PagedGeometry");
	m_pSceneMgr    = geom->getSceneManager();
	m_pPagedGeom   = geom;
	if (data.has_value())
		m_instanced_impostors = any_cast<std::shared_ptr<InstancedImpostors>>(data);
		
	if (s_nSelfInstances == 1)  // first instance
   {
		// Set up a single instance of a scene node which will be used when rendering impostor textures
		// RoR: under the scene root, so they don't die with the first PagedGeometry (several tree layers)
		m_pSceneMgr->getRootSceneNode()->createChildSceneNode("ImpostorPage::renderNode");
		m_pSceneMgr->getRootSceneNode()->createChildSceneNode("ImpostorPage::cameraNode");
      ResourceGroupManager::getSingleton().createResourceGroup("Impostors");
	}
}


//-----------------------------------------------------------------------------
///
void ImpostorPage::setRegion(Ogre::Real left, Ogre::Real top, Ogre::Real right, Ogre::Real bottom)
{
	// Calculate center of region
	m_vecCenter.x  = (left + right) * 0.5f;
	m_vecCenter.z  = (top + bottom) * 0.5f;
	m_vecCenter.y  = 0.0f; // The center.y value is calculated when the entities are added
	m_nAveCount    = 0;
}


//-----------------------------------------------------------------------------
///
void ImpostorPage::addEntity(Entity *ent, const Vector3 &position, const Quaternion &rotation, const Vector3 &scale, const Ogre::ColourValue &color)
{
	if (m_instanced_impostors != nullptr)
	{
		m_instanced_impostors->AddTree(m_instanced_page, this, ent, position, rotation, scale, color);
		return;
	}

	//Get the impostor batch that this impostor will be added to
	ImpostorBatch *ibatch = ImpostorBatch::getBatch(this, ent);

	//Then add the impostor to the batch
	ibatch->addBillboard(position, rotation, scale, color);

	//Add the Y position to the center.y value (to be averaged later)
	m_vecCenter.y += position.y + ent->getBoundingBox().getCenter().y * scale.y;
	++m_nAveCount;
}


//-----------------------------------------------------------------------------
///
void ImpostorPage::build()
{
   if (!m_instanced_page.pictures.empty())
      m_instanced_impostors->AddPage(&m_instanced_page);

   if (m_mapImpostorBatches.empty())
      return;

	// Calculate the average Y value of all the added entities
   m_vecCenter.y = m_nAveCount > 0 ? m_vecCenter.y /= m_nAveCount : 0;

	//Build all batches
	TImpostorBatchs::iterator it = m_mapImpostorBatches.begin(), iend = m_mapImpostorBatches.end();
   while (it != iend)
   {
      it->second->build();
      ++it;
   }
}

//-----------------------------------------------------------------------------
///
void ImpostorPage::setVisible(bool visible)
{
	// Update visibility status of all batches
	TImpostorBatchs::iterator it = m_mapImpostorBatches.begin(), iend = m_mapImpostorBatches.end();
   while (it != iend)
   {
      it->second->setVisible(visible);
      ++it;
   }
}


//-----------------------------------------------------------------------------
///
void ImpostorPage::setFade(bool enabled, Real visibleDist, Real invisibleDist)
{
	// Update fade status of all batches
	TImpostorBatchs::iterator it = m_mapImpostorBatches.begin(), iend = m_mapImpostorBatches.end();
   while (it != iend)
   {
      it->second->setFade(enabled, visibleDist, invisibleDist);
      ++it;
   }
}


//-----------------------------------------------------------------------------
///
void ImpostorPage::removeEntities()
{
	if (!m_instanced_page.pictures.empty())
	{
		m_instanced_impostors->RemovePage(&m_instanced_page);
		m_instanced_page.pictures.clear();
		m_instanced_page.bounds.setNull();
	}

	TImpostorBatchs::iterator iter = m_mapImpostorBatches.begin(), iend = m_mapImpostorBatches.end();
   while (iter != iend)
   {
      iter->second->clear();
      ++iter;
	}

	//Reset y center
	m_vecCenter.y  = 0;
	m_nAveCount    = 0;
}


//-----------------------------------------------------------------------------
///
void ImpostorPage::update()
{
   if (m_mapImpostorBatches.empty())  // SVA speed up
      return;

	//Calculate the direction the impostor batches should be facing
	Vector3 camPos = m_pPagedGeom->getCamera()->getDerivedPosition();
	
	// Update all batches
   Ogre::Real distX = camPos.x - m_vecCenter.x;
	Ogre::Real distZ = camPos.z - m_vecCenter.z;
	Ogre::Real distY = camPos.y - m_vecCenter.y;
	Ogre::Real distRelZ = Math::Sqrt(distX * distX + distZ * distZ);
	Radian pitch = Math::ATan2(distY, distRelZ);

	Radian yaw;
	const Ogre::Real MIN_DISTANCE = 150.f; // Closer, the trees of a page are seen from too different directions
	if (distRelZ > MIN_DISTANCE)
   {
		yaw = Math::ATan2(distX, distZ);
	}
   else
   {
		Vector3 dir = m_pPagedGeom->getCamera()->getDerivedDirection();
		yaw = Math::ATan2(-dir.x, -dir.z);
	}

   TImpostorBatchs::iterator iter = m_mapImpostorBatches.begin(), iend = m_mapImpostorBatches.end();
   while (iter != iend)
   {
      iter->second->setAngle(pitch.valueDegrees(), yaw.valueDegrees());
      ++iter;
   }
}

void ImpostorPage::regenerate(Entity *ent)
{
	ImpostorTexture *tex = ImpostorTexture::getTexture(NULL, ent);
	if (tex != NULL)
		tex->regenerate();
}

void ImpostorPage::regenerateAll()
{
	ImpostorTexture::regenerateAll();
}


//-------------------------------------------------------------------------------------

unsigned long ImpostorBatch::GUID = 0;

ImpostorBatch::ImpostorBatch(ImpostorPage *group, Entity *entity) :
m_pTexture  (NULL)
{
	// Render impostor texture for this entity
	m_pTexture = ImpostorTexture::getTexture(group, entity);
	
	//Create billboard set
   PagedGeometry *pg = group->getParentPagedGeometry();
   bbset = new StaticBillboardSet(pg->getSceneManager(), pg->getSceneNode());
	bbset->setTextureStacksAndSlices(IMPOSTOR_PITCH_ANGLES, IMPOSTOR_YAW_ANGLES);

	setBillboardOrigin(ImpostorPage::getImpostorPivot());

	//Default the angle to 0 degrees
	pitchIndex = -1;
	yawIndex = -1;
	setAngle(0.0f, 0.0f);

	//Init. variables
	igroup = group;
}

ImpostorBatch::~ImpostorBatch()
{
	//Delete billboard set
	delete bbset;

	// Delete texture
	ImpostorTexture::removeTexture(m_pTexture);
}

//Returns a pointer to an ImpostorBatch for the specified entity in the specified
//ImpostorPage. If one does not already exist, one will automatically be created.
ImpostorBatch *ImpostorBatch::getBatch(ImpostorPage *group, Entity *entity)
{
	//Search for an existing impostor batch for this entity
	String entityKey = ImpostorBatch::generateEntityKey(entity);
   ImpostorBatch *batch = group->getImpostorBatch(entityKey);
   if (batch)  // If found return it
      return batch;

   // Otherwise, create a new batch
   batch = new ImpostorBatch(group, entity);
   group->injectImpostorBatch(entityKey, batch);   // warning! function can return false
   return batch;
}

//Rotates all the impostors to the specified angle (virtually - it actually changes
//their materials to produce this same effect)
void ImpostorBatch::setAngle(Ogre::Real pitchDeg, Ogre::Real yawDeg)
{
	// Calculate pitch material index
	int newPitchIndex = 0;
#ifdef IMPOSTOR_RENDER_ABOVE_ONLY
	if (pitchDeg > 0)
   {
		float maxPitchIndexDeg = (90.0f * (IMPOSTOR_PITCH_ANGLES-1)) / IMPOSTOR_PITCH_ANGLES;
		newPitchIndex = (int)(IMPOSTOR_PITCH_ANGLES * (pitchDeg / maxPitchIndexDeg));
		if (newPitchIndex > IMPOSTOR_PITCH_ANGLES-1) newPitchIndex = IMPOSTOR_PITCH_ANGLES-1;
	}
#else
	float minPitchIndexDeg = -90.0f;
	float maxPitchIndexDeg = ((180.0f * (IMPOSTOR_PITCH_ANGLES-1)) / IMPOSTOR_PITCH_ANGLES) - 90.0f;
	newPitchIndex = (int)(IMPOSTOR_PITCH_ANGLES * ((pitchDeg - minPitchIndexDeg) / (maxPitchIndexDeg - minPitchIndexDeg)));
	if (newPitchIndex > IMPOSTOR_PITCH_ANGLES-1) newPitchIndex = IMPOSTOR_PITCH_ANGLES-1;
	if (newPitchIndex < 0) newPitchIndex = 0;
#endif
	
	// Calculate yaw material index
   int newYawIndex = yawDeg > 0 ? int(IMPOSTOR_YAW_ANGLES * (yawDeg / 360.0f) + 0.5f) % IMPOSTOR_YAW_ANGLES :
      int(IMPOSTOR_YAW_ANGLES + IMPOSTOR_YAW_ANGLES * (yawDeg / 360.0f) + 0.5f) % IMPOSTOR_YAW_ANGLES;
	
	// Change materials if necessary
	if (newPitchIndex != pitchIndex || newYawIndex != yawIndex)
   {
		pitchIndex = newPitchIndex;
		yawIndex = newYawIndex;
		bbset->setMaterial(m_pTexture->material[pitchIndex][yawIndex]->getName());
	}
}

void ImpostorBatch::setBillboardOrigin(BillboardOrigin origin)
{
	bbset->setBillboardOrigin(origin);

	if (bbset->getBillboardOrigin() == BBO_CENTER)
		entityBBCenter = m_pTexture->entityCenter;
	else if (bbset->getBillboardOrigin() == BBO_BOTTOM_CENTER)
		entityBBCenter = Vector3(m_pTexture->entityCenter.x, m_pTexture->entityCenter.y - m_pTexture->entityRadius, m_pTexture->entityCenter.z);
}

String ImpostorBatch::generateEntityKey(Entity *entity)
{
	Ogre::StringStream entityKey;
	entityKey << entity->getMesh()->getName();
	for (unsigned int i = 0; i < entity->getNumSubEntities(); ++i)
   {
		entityKey << "-" << entity->getSubEntity(i)->getMaterialName();
	}
	entityKey << "-" << IMPOSTOR_YAW_ANGLES << "_" << IMPOSTOR_PITCH_ANGLES;
#ifdef IMPOSTOR_RENDER_ABOVE_ONLY
	entityKey << "_RAO";
#endif
	return entityKey.str();
}

//-------------------------------------------------------------------------------------

bool ImpostorTexture::CanBeUnlit(Material const& material)
{
	for (Technique const* technique : material.getTechniques())
	{
		if (technique->getSchemeName() == MSN_SHADERGEN)
			continue;
		for (Pass const* pass : technique->getPasses())
		{
			if (pass->isProgrammable())
				return false;
		}
	}
	return material.getNumTechniques() > 0 && material.getTechnique(0)->getNumPasses() > 0;
}

float ImpostorTexture::GetDiffuseScale(Entity* entity)
{
	float scale = 0.01f;
	for (SubEntity* subentity : entity->getSubEntities())
	{
		if (CanBeUnlit(*subentity->getMaterial()))
		{
			ColourValue const& diffuse = subentity->getMaterial()->getTechnique(0)->getPass(0)->getDiffuse();
			scale = std::max(scale, std::max(diffuse.r, std::max(diffuse.g, diffuse.b)));
		}
	}
	return scale;
}

/// What a view of the picture shows. The light comes when the picture is shown, so it suits any time of day
enum class PictureContent
{
	COLOURS,
	NORMALS //!< Of the mesh: they tell where the light falls
};

static MaterialPtr CreatePictureMaterial(SubEntity* subentity, MaterialPtr const& original, PictureContent content, float diffuseScale)
{
	Pass const* source = original->getTechnique(0)->getPass(0);
	VertexDeclaration const* declaration = (subentity->getSubMesh()->useSharedVertices ? subentity->getSubMesh()->parent->sharedVertexData
		: subentity->getSubMesh()->vertexData)->vertexDeclaration;
	const bool has_colours = declaration->findElementBySemantic(VES_DIFFUSE) != nullptr;
	const bool has_normals = declaration->findElementBySemantic(VES_NORMAL) != nullptr;

	String vertex_defines = has_colours ? "VERTEXCOLOUR," : "";
	String fragment_defines = (source->getAlphaRejectFunction() != CMPF_ALWAYS_PASS) ? "ALPHA_TEST," : "";
	if (content == PictureContent::NORMALS)
	{
		vertex_defines += has_normals ? "LIGHTING," : "";
		fragment_defines += has_normals ? "PICTURE_NORMALS," : "PICTURE_NORMALS,NO_NORMALS,";
	}
	else
	{
		fragment_defines += "PICTURE_COLOURS,";
	}

	MaterialPtr material = MaterialManager::getSingleton().create(
		(content == PictureContent::NORMALS ? "ImpostorNormals|" : "ImpostorColours|") + original->getName(), "Impostors");
	material->setReceiveShadows(false);
	Pass* pass = material->getTechnique(0)->getPass(0);
	pass->setLightingEnabled(false);
	pass->setAlphaRejectSettings(source->getAlphaRejectFunction(), source->getAlphaRejectValue());
	pass->setCullingMode(source->getCullingMode());
	pass->setManualCullingMode(source->getManualCullingMode());
	if (source->getNumTextureUnitStates() > 0)
		pass->addTextureUnitState(OGRE_NEW TextureUnitState(pass, *source->getTextureUnitState(0)));

	HighLevelGpuProgramPtr program = PagedD3D11::GetUnifiedProgram("ImpostorPicture_vp_" + vertex_defines, "BatchPage_vp.glsl",
		vertex_defines, GPT_VERTEX_PROGRAM);
	if (program == nullptr)
	{
		OGRE_EXCEPT(Exception::ERR_INTERNAL_ERROR, "BatchPage_vp.glsl (" + vertex_defines + ") does not compile, see the log");
	}
	pass->setVertexProgram(program->getName());
	pass->getVertexProgramParameters()->setNamedAutoConstant("worldViewProj", GpuProgramParameters::ACT_WORLDVIEWPROJ_MATRIX);
	if (!PagedD3D11::ApplyUnifiedFragmentProgram(pass, fragment_defines))
	{
		OGRE_EXCEPT(Exception::ERR_INTERNAL_ERROR, "Default_fp.glsl (" + fragment_defines + ") does not compile, see the log");
	}
	if (content == PictureContent::COLOURS)
	{
		pass->getFragmentProgramParameters()->setNamedConstant("materialColour", source->getDiffuse() / diffuseScale);
	}
	material->load();
	return material;
}

//-------------------------------------------------------------------------------------


std::map<String, ImpostorTexture *> ImpostorTexture::selfList;
unsigned long ImpostorTexture::GUID = 0;

//Do not use this constructor yourself - instead, call getTexture()
//to get/create an ImpostorTexture for an Entity.
ImpostorTexture::ImpostorTexture(ImpostorPage *group, Entity *entity)
{
	//Store scene manager and entity
   ImpostorTexture::sceneMgr = group->getParentPagedGeometry()->getSceneManager();
	ImpostorTexture::entity = entity;
	ImpostorTexture::group = group;

	//Add self to list of ImpostorTexture's
	entityKey = ImpostorBatch::generateEntityKey(entity);
	typedef std::pair<String, ImpostorTexture *> ListItem;
	selfList.insert(ListItem(entityKey, this));
	
	//Calculate the entity's bounding box and it's diameter
	boundingBox = entity->getBoundingBox();

	entityRadius = Math::boundingRadiusFromAABB(boundingBox);
	entityDiameter = 2.0f * entityRadius;
	entityCenter = boundingBox.getCenter();
	
	//Render impostor textures
	renderTextures(false);
	
	//Set up materials
	for (int o = 0; o < IMPOSTOR_YAW_ANGLES; ++o){
	for (int i = 0; i < IMPOSTOR_PITCH_ANGLES; ++i){
		material[i][o] = MaterialManager::getSingleton().create(getUniqueID("ImpostorMaterial"), "Impostors");

		Material *m = material[i][o].get();
		Pass *p = m->getTechnique(0)->getPass(0);
		
		TextureUnitState *t = p->createTextureUnitState(texture->getName());
		
		t->setTextureUScroll((float)o / IMPOSTOR_YAW_ANGLES);
		t->setTextureVScroll((float)i / IMPOSTOR_PITCH_ANGLES);

		p->setLightingEnabled(false);
		m->setReceiveShadows(false);
		
		if (group->getBlendMode() == ALPHA_REJECT_IMPOSTOR){
			p->setAlphaRejectSettings(CMPF_GREATER_EQUAL, 128);
			//p->setAlphaRejectSettings(CMPF_GREATER_EQUAL, 64);
		} else if (group->getBlendMode() == ALPHA_BLEND_IMPOSTOR){
			p->setSceneBlending(SBF_SOURCE_ALPHA, SBF_ONE_MINUS_SOURCE_ALPHA);
			p->setDepthWriteEnabled(false);  
		}
	}
	}
}

void ImpostorTexture::updateMaterials()
{
	for (int o = 0; o < IMPOSTOR_YAW_ANGLES; ++o){
		for (int i = 0; i < IMPOSTOR_PITCH_ANGLES; ++i){
			Material *m = material[i][o].get();
			Pass *p = m->getTechnique(0)->getPass(0);

			TextureUnitState *t = p->getTextureUnitState(0);

			t->setTextureName(texture->getName());
		}
	}
}

ImpostorTexture::~ImpostorTexture()
{
	//Delete textures
	if (TextureManager::getSingletonPtr())
	{
		TextureManager::getSingleton().remove(texture);
		if (normalTexture != nullptr)
			TextureManager::getSingleton().remove(normalTexture);
	}
	texture.reset();
	normalTexture.reset();

	//Delete materials
	for (int o = 0; o < IMPOSTOR_YAW_ANGLES; ++o){
	for (int i = 0; i < IMPOSTOR_PITCH_ANGLES; ++i){
		if (MaterialManager::getSingletonPtr())
			MaterialManager::getSingleton().remove(material[i][o]);
        material[i][o].reset();
	}
	}
	
	//Remove self from list of ImpostorTexture's
	selfList.erase(entityKey);
}

void ImpostorTexture::regenerate()
{
	if (TextureManager::getSingletonPtr())
	{
		TextureManager::getSingleton().remove(texture);
		if (normalTexture != nullptr)
			TextureManager::getSingleton().remove(normalTexture);
	}
	texture.reset();
	normalTexture.reset();
	renderTextures(true);
	updateMaterials();
}

void ImpostorTexture::regenerateAll()
{
	std::map<String, ImpostorTexture *>::iterator iter;
	for (iter = selfList.begin(); iter != selfList.end(); ++iter){
		iter->second->regenerate();
	}
}

static TexturePtr LoadPicture(String const& fileName)
{
	for (const char* extension : { ".dds", ".png" })
	{
		if (ResourceGroupManager::getSingleton().resourceExists("Impostors", fileName + extension))
			return TextureManager::getSingleton().load(fileName + extension, "Impostors", TEX_TYPE_2D, MIP_UNLIMITED);
	}
	return TexturePtr();
}

/// All views of the entity in one file
void ImpostorTexture::renderPicture(Camera* camera, uint viewSize, ColourValue const& background, String const& path)
{
	TexturePtr renderTexture = TextureManager::getSingleton().createManual(getUniqueID("ImpostorTexture"), "Impostors",
		TEX_TYPE_2D, viewSize * IMPOSTOR_YAW_ANGLES, viewSize * IMPOSTOR_PITCH_ANGLES, 0, PF_BYTE_RGBA, TU_RENDERTARGET);
	RenderTexture* renderTarget = renderTexture->getBuffer()->getRenderTarget();
	renderTarget->setAutoUpdated(false);
	Viewport* renderViewport = renderTarget->addViewport(camera);
	renderViewport->setOverlaysEnabled(false);
	renderViewport->setShadowsEnabled(false);
	renderViewport->setBackgroundColour(background);

	//Clear only once, with an empty picture: Direct3D 11 clears the whole texture and not just the viewport
	renderViewport->setClearEveryFrame(true);
	entity->setVisible(false);
	renderTarget->update();
	entity->setVisible(true);
	renderViewport->setClearEveryFrame(false);

	const float xDivFactor = 1.0f / IMPOSTOR_YAW_ANGLES;
	const float yDivFactor = 1.0f / IMPOSTOR_PITCH_ANGLES;
	for (int o = 0; o < IMPOSTOR_PITCH_ANGLES; ++o){ //4 pitch angle renders
#ifdef IMPOSTOR_RENDER_ABOVE_ONLY
		Radian pitch = Degree((90.0f * o) * yDivFactor); //0, 22.5, 45, 67.5
#else
		Radian pitch = Degree((180.0f * o) * yDivFactor - 90.0f);
#endif

		for (int i = 0; i < IMPOSTOR_YAW_ANGLES; ++i){ //8 yaw angle renders
			Radian yaw = Degree((360.0f * i) * xDivFactor); //0, 45, 90, 135, 180, 225, 270, 315

			//Position camera
			SceneNode* camNode = camera->getParentSceneNode();
			camNode->setPosition(0, 0, 0);
			camNode->setOrientation(Quaternion(yaw, Vector3::UNIT_Y) * Quaternion(-pitch, Vector3::UNIT_X));
			camNode->translate(Vector3(0, 0, entityRadius * 100), Node::TS_LOCAL);

			//Render the impostor
			renderViewport->setDimensions((float)(i) * xDivFactor, (float)(o) * yDivFactor, xDivFactor, yDivFactor);
			renderTarget->update();
		}
	}

	renderTarget->writeContentsToFile(path);
	renderTarget->removeViewport(0);
	TextureManager::getSingleton().remove(renderTexture);
}

void ImpostorTexture::renderTextures(bool force)
{
	//Calculate the filename hash used to uniquely identity this render
	// Files without this version may only have one of their pictures (Direct3D 11 clears the whole texture)
	const String fileKey = entityKey + (group->isInstanced() ? "|v3 unlit" : "|v2");
	const uint32 key = FastHash(fileKey.c_str(), fileKey.size(), 0);
	const uint viewSize = ImpostorPage::getImpostorResolution();
	const String fileName = StringUtil::format("Impostor.%08X.%d", key, viewSize);
	const String normalFileName = fileName + ".normals";
	const String tempdir = this->group->getParentPagedGeometry()->getTempdir();
	// Add the location only once: every addResourceLocation() appends another entry for the *same* Archive object,
	// and removeResourceLocation() below destroys that archive while the other entries still point to it ->
	// the next resource lookup in any group (e.g. a sound file) crashes in OgreMain.
	ResourceGroupManager& resourceGroups = ResourceGroupManager::getSingleton();
	if (!resourceGroups.resourceLocationExists(tempdir, "Impostors"))
		resourceGroups.addResourceLocation(tempdir, "FileSystem", "Impostors");

	//Attempt to load the pre-render files if allowed
	if (!force)
	{
		texture = LoadPicture(fileName);
		normalTexture = group->isInstanced() ? LoadPicture(normalFileName) : TexturePtr();
		if (texture != nullptr && (normalTexture != nullptr || !group->isInstanced()))
			return;
	}

	//Set up camera
	SceneNode* camNode = sceneMgr->getSceneNode("ImpostorPage::cameraNode");
	Camera* renderCamera = sceneMgr->createCamera(getUniqueID("ImpostorCam"));
	camNode->attachObject(renderCamera);
	renderCamera->setLodBias(1.0e9f); // It looks from far away, but needs the exact shape. OGRE compares squared distances

	//Set up scene node
	SceneNode* node = sceneMgr->getSceneNode("ImpostorPage::renderNode");

	Ogre::SceneNode* oldSceneNode = entity->getParentSceneNode();
	if (oldSceneNode) {
		oldSceneNode->detachObject(entity);
	}

	node->attachObject(entity);
	node->setPosition(-entityCenter);

	//Set up camera FOV
	const Real objDist = entityRadius * 100;
	renderCamera->setAspectRatio(1.0f);
	renderCamera->setFOVy(Math::ATan(entityDiameter / objDist));
	renderCamera->setNearClipDistance(objDist - (entityRadius + 1));
	renderCamera->setFarClipDistance(objDist + (entityRadius + 1));

	//Disable mipmapping (without this, masked textures look bad)
	MaterialManager *mm = MaterialManager::getSingletonPtr();
	FilterOptions oldMinFilter = mm->getDefaultTextureFiltering(FT_MIN);
	FilterOptions oldMagFilter = mm->getDefaultTextureFiltering(FT_MAG);
	FilterOptions oldMipFilter = mm->getDefaultTextureFiltering(FT_MIP);
	mm->setDefaultTextureFiltering(FO_POINT, FO_LINEAR, FO_NONE);

	//Disable fog
	FogMode oldFogMode = sceneMgr->getFogMode();
	ColourValue oldFogColor = sceneMgr->getFogColour();
	Real oldFogDensity = sceneMgr->getFogDensity();
	Real oldFogStart = sceneMgr->getFogStart();
	Real oldFogEnd = sceneMgr->getFogEnd();
	sceneMgr->setFog(FOG_NONE);

	//Only render the entity
	const uint8 renderQueue = group->getParentPagedGeometry()->getRenderQueue() + 1;
	Ogre::SceneManager::SpecialCaseRenderQueueMode oldSpecialCaseRenderQueueMode = sceneMgr->getSpecialCaseRenderQueueMode();
	sceneMgr->setSpecialCaseRenderQueueMode(Ogre::SceneManager::SCRQM_INCLUDE);
	sceneMgr->addSpecialCaseRenderQueue(renderQueue);

	uint8 oldRenderQueueGroup = entity->getRenderQueueGroup();
	entity->setRenderQueueGroup(renderQueue);
	bool oldVisible = entity->getVisible();
	Ogre::Real oldMaxDistance = entity->getRenderingDistance();
	entity->setRenderingDistance(0);

	if (group->isInstanced())
	{
		std::vector<MaterialPtr> materials;
		for (SubEntity* subentity : entity->getSubEntities())
			materials.push_back(subentity->getMaterial());

		const float diffuseScale = GetDiffuseScale(entity);
		for (PictureContent content : { PictureContent::COLOURS, PictureContent::NORMALS })
		{
			const bool has_colours = content == PictureContent::COLOURS;
			for (size_t i = 0; i < materials.size(); ++i)
			{
				if (!has_colours || CanBeUnlit(*materials[i]))
					entity->getSubEntity(i)->setMaterial(CreatePictureMaterial(entity->getSubEntity(i), materials[i], content, diffuseScale));
			}

			// What has no tree has no direction. The shape needs fewer pixels than the colours
			this->renderPicture(renderCamera, has_colours ? viewSize : viewSize / 2,
				has_colours ? ImpostorPage::getImpostorBackgroundColor() : ColourValue(0.5f, 0.5f, 0.5f, 0.f),
				tempdir + (has_colours ? fileName : normalFileName) + ".png");

			for (size_t i = 0; i < materials.size(); ++i)
			{
				SubEntity* subentity = entity->getSubEntity(i);
				if (subentity->getMaterial() != materials[i])
				{
					MaterialManager::getSingleton().remove(subentity->getMaterial());
					subentity->setMaterial(materials[i]);
				}
			}
		}
	}
	else
	{
		this->renderPicture(renderCamera, viewSize, ImpostorPage::getImpostorBackgroundColor(), tempdir + fileName + ".png");
	}

	entity->setVisible(oldVisible);
	entity->setRenderQueueGroup(oldRenderQueueGroup);
	entity->setRenderingDistance(oldMaxDistance);

	// Restore original state
	sceneMgr->removeSpecialCaseRenderQueue(renderQueue);
	sceneMgr->setSpecialCaseRenderQueueMode(oldSpecialCaseRenderQueueMode);

	//Re-enable mipmapping
	mm->setDefaultTextureFiltering(oldMinFilter, oldMagFilter, oldMipFilter);

	//Re-enable fog
	sceneMgr->setFog(oldFogMode, oldFogColor, oldFogDensity, oldFogStart, oldFogEnd);

	//Delete camera
	sceneMgr->destroyCamera(renderCamera);

	//Delete scene node
	node->detachAllObjects();
	if (oldSceneNode) {
		oldSceneNode->attachObject(entity);
	}

	// force re-index (safe: the location exists exactly once, see above)
	resourceGroups.removeResourceLocation(tempdir, "Impostors");
	resourceGroups.addResourceLocation(tempdir, "FileSystem", "Impostors");

	texture = LoadPicture(fileName);
	normalTexture = group->isInstanced() ? LoadPicture(normalFileName) : TexturePtr();
	if (texture == nullptr || (normalTexture == nullptr && group->isInstanced()))
	{
		OGRE_EXCEPT(Exception::ERR_FILE_NOT_FOUND, "The pictures of distant trees can't be saved in " + tempdir);
	}
}

void ImpostorTexture::removeTexture(ImpostorTexture* Texture)
{
	//Search for an existing impostor texture, in case it was already deleted
	for(std::map<String, ImpostorTexture *>::iterator iter=selfList.begin();
		iter!=selfList.end(); ++iter)
	{
		if(iter->second==Texture)
		{
			delete Texture;
			return;
		}
	}
	// no need to anything if it was not found, chances are that it was already deleted
}

ImpostorTexture *ImpostorTexture::getTexture(ImpostorPage *group, Entity *entity)
{
	//Search for an existing impostor texture for the given entity
	String entityKey = ImpostorBatch::generateEntityKey(entity);
	std::map<String, ImpostorTexture *>::iterator iter;
	iter = selfList.find(entityKey);
	
	//If found..
	if (iter != selfList.end()){
		//Return it
		return iter->second;		
	} else {
		if (group){
			//Otherwise, return a new texture
			return (new ImpostorTexture(group, entity));
		} else {
			//But if group is null, return null
			return NULL;
		}
	}
}
