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

#pragma once

// Content often uses materials with vertex colour tracking ('diffuse vertexcolour' etc.) on submeshes
// that have no vertex colours. The fixed function pipeline (D3D9) silently uses white then, but the
// RTSS shaders (D3D11, GL3+, Vulkan) read COLOR0 and D3D11 throws "consumes semantic COLOR0 but no
// such VertexElement provided" - a fatal error while loading the vehicle.
// Fix: when a mesh has been loaded, give such submeshes a copy of the material without vertex colour tracking.
//
// Same for texture coordinates: meshes without UVs crash D3D11 as soon as a shader reads TEXCOORD0 - e.g. the
// texture shadow caster, which keeps the texture of alpha-blended/alpha-tested passes ("consumes semantic
// TEXCOORD0 but no such VertexElement provided"). Fix: such vertex data gets a zero UV channel.
//
// Tangent space, on every render system: vertex programs that read tangents/binormals (e.g. the normal mapped
// lighting of ETTerrainMaterial) get zeros on meshes without them; normalize(0) is NaN and the mesh renders black
// (D3D11, GL3+, Vulkan) or with dark bands (D3D9). Fix: such meshes get tangents and binormals built from their
// normals and texture coordinates.

#include <Ogre.h>
#include <vector>

#include "RTSSManager.h"

namespace RoR {

class MeshVertexColourFix : public Ogre::MeshSerializerListener
{
public:
    static void Install()
    {
        static MeshVertexColourFix s_instance;
        Ogre::RenderSystem* rs = Ogre::Root::getSingleton().getRenderSystem();
        // D3D9/GL: fixed function handles missing vertex colours and texture coordinates itself
        s_instance.m_is_fixed_function = rs && rs->getCapabilities() && rs->getCapabilities()->hasCapability(Ogre::RSC_FIXED_FUNCTION);
        if (Ogre::MeshManager::getSingleton().getListener() == nullptr)
            Ogre::MeshManager::getSingleton().setListener(&s_instance);
    }

    void processMaterialName(Ogre::Mesh* mesh, Ogre::String* name) override {}
    void processSkeletonName(Ogre::Mesh* mesh, Ogre::String* name) override {}

    void processMeshCompleted(Ogre::Mesh* mesh) override
    {
        AddTangentSpace(mesh);
        if (m_is_fixed_function)
            return;

        if (mesh->sharedVertexData)
            AddZeroTexCoords(mesh, mesh->sharedVertexData);
        for (Ogre::SubMesh* sub : mesh->getSubMeshes())
        {
            if (!sub->useSharedVertices && sub->vertexData)
                AddZeroTexCoords(mesh, sub->vertexData);
        }

        for (Ogre::SubMesh* sub : mesh->getSubMeshes())
        {
            const Ogre::VertexData* vd = sub->useSharedVertices ? mesh->sharedVertexData : sub->vertexData;
            if (vd == nullptr || vd->vertexDeclaration->findElementBySemantic(Ogre::VES_DIFFUSE) != nullptr)
                continue;

            const Ogre::String& matName = sub->getMaterialName();
            if (matName.empty())
                continue;
            Ogre::MaterialPtr mat = Ogre::MaterialManager::getSingleton().getByName(matName, mesh->getGroup());
            if (!mat || !TracksVertexColour(mat))
                continue;

            const Ogre::String fixedName = matName + "/NoVertexColour";
            Ogre::MaterialPtr fixed = Ogre::MaterialManager::getSingleton().getByName(fixedName, mat->getGroup());
            if (!fixed)
            {
                fixed = RoR::RTSSManager::CloneMaterial(*mat, fixedName);
                for (Ogre::Technique* tech : fixed->getTechniques())
                    for (Ogre::Pass* pass : tech->getPasses())
                        pass->setVertexColourTracking(Ogre::TVC_NONE);
                Ogre::LogManager::getSingleton().logMessage("[RoR|VertexColour] mesh '" + mesh->getName() + "' has no vertex colours, material '"
                    + matName + "' tracks them - using '" + fixedName + "'");
            }
            sub->setMaterialName(fixedName, fixed->getGroup());
        }
    }

private:
    bool m_is_fixed_function = false;

    /// Builds tangents (with parity in w) and binormals if a vertex program of the mesh's materials reads them
    /// and the mesh has none.
    static void AddTangentSpace(Ogre::Mesh* mesh)
    {
        bool isNeeded = false;
        for (Ogre::SubMesh* sub : mesh->getSubMeshes())
        {
            const Ogre::VertexData* vd = sub->useSharedVertices ? mesh->sharedVertexData : sub->vertexData;
            if (vd == nullptr || vd->vertexDeclaration->findElementBySemantic(Ogre::VES_TANGENT) != nullptr)
                continue;
            const Ogre::MaterialPtr mat = Ogre::MaterialManager::getSingleton().getByName(sub->getMaterialName(), mesh->getGroup());
            if (mat && ReadsTangentSpace(mat))
                isNeeded = true;
        }
        if (!isNeeded)
            return;

        try
        {
            mesh->buildTangentVectors(/*sourceTexCoordSet:*/0, /*splitMirrored:*/false, /*splitRotated:*/false, /*storeParityInW:*/true);
            if (mesh->sharedVertexData)
                AddBinormals(mesh->sharedVertexData);
            for (Ogre::SubMesh* sub : mesh->getSubMeshes())
            {
                if (!sub->useSharedVertices && sub->vertexData)
                    AddBinormals(sub->vertexData);
            }
            Ogre::LogManager::getSingleton().logMessage("[RoR|TangentSpace] mesh '" + mesh->getName()
                + "' has no tangents, its material reads them - built tangents and binormals");
        }
        catch (Ogre::Exception& e)
        {
            Ogre::LogManager::getSingleton().logWarning("[RoR|TangentSpace] mesh '" + mesh->getName()
                + "' has no tangents, its material reads them - cannot build them: " + e.getDescription());
        }
    }

    /// Binormal = cross(normal, tangent) * parity, from the tangents buildTangentVectors() stored with parity in w.
    static void AddBinormals(Ogre::VertexData* vd)
    {
        Ogre::VertexDeclaration* decl = vd->vertexDeclaration;
        const Ogre::VertexElement* normalElem = decl->findElementBySemantic(Ogre::VES_NORMAL);
        const Ogre::VertexElement* tangentElem = decl->findElementBySemantic(Ogre::VES_TANGENT);
        if (decl->findElementBySemantic(Ogre::VES_BINORMAL) != nullptr || normalElem == nullptr || tangentElem == nullptr
            || tangentElem->getType() != Ogre::VET_FLOAT4)
            return;

        const size_t numVerts = vd->vertexCount;
        std::vector<float> binormals(numVerts * 3, 0.f);
        {
            const Ogre::HardwareVertexBufferSharedPtr& nbuf = vd->vertexBufferBinding->getBuffer(normalElem->getSource());
            const Ogre::HardwareVertexBufferSharedPtr& tbuf = vd->vertexBufferBinding->getBuffer(tangentElem->getSource());
            std::vector<unsigned char> ndata(nbuf->getSizeInBytes()), tdata(tbuf->getSizeInBytes());
            nbuf->readData(0, ndata.size(), ndata.data());
            tbuf->readData(0, tdata.size(), tdata.data());
            for (size_t v = 0; v < numVerts; ++v)
            {
                float* n = nullptr;
                float* t = nullptr;
                normalElem->baseVertexPointerToElement(ndata.data() + (vd->vertexStart + v) * nbuf->getVertexSize(), &n);
                tangentElem->baseVertexPointerToElement(tdata.data() + (vd->vertexStart + v) * tbuf->getVertexSize(), &t);
                const Ogre::Vector3 b = Ogre::Vector3(n[0], n[1], n[2]).crossProduct(Ogre::Vector3(t[0], t[1], t[2])) * t[3];
                binormals[v * 3 + 0] = b.x;
                binormals[v * 3 + 1] = b.y;
                binormals[v * 3 + 2] = b.z;
            }
        }

        const unsigned short source = vd->vertexBufferBinding->getNextIndex();
        Ogre::HardwareVertexBufferSharedPtr buf = Ogre::HardwareBufferManager::getSingleton().createVertexBuffer(
            Ogre::VertexElement::getTypeSize(Ogre::VET_FLOAT3), numVerts, Ogre::HardwareBuffer::HBU_STATIC_WRITE_ONLY);
        buf->writeData(0, buf->getSizeInBytes(), binormals.data(), true);
        decl->addElement(source, 0, Ogre::VET_FLOAT3, Ogre::VES_BINORMAL, 0);
        vd->vertexBufferBinding->setBinding(source, buf);
    }

    /// Whether a vertex program of the material reads tangents or binormals (HLSL/Cg semantics, GLSL attribute names).
    static bool ReadsTangentSpace(const Ogre::MaterialPtr& mat)
    {
        for (Ogre::Technique* tech : mat->getTechniques())
        {
            for (Ogre::Pass* pass : tech->getPasses())
            {
                if (!pass->hasVertexProgram())
                    continue;
                const Ogre::GpuProgramPtr& vs = pass->getVertexProgram();
                Ogre::String src = vs->getSource();
                if (src.empty() && !vs->getSourceFile().empty())
                {
                    try
                    {
                        src = Ogre::ResourceGroupManager::getSingleton().openResource(vs->getSourceFile(), vs->getGroup())->getAsString();
                    }
                    catch (Ogre::Exception&) {}
                }
                Ogre::StringUtil::toLowerCase(src);
                if (src.find("tangent") != Ogre::String::npos || src.find("binormal") != Ogre::String::npos)
                    return true;
            }
        }
        return false;
    }

    static void AddZeroTexCoords(Ogre::Mesh* mesh, Ogre::VertexData* vd)
    {
        Ogre::VertexDeclaration* decl = vd->vertexDeclaration;
        if (decl->findElementBySemantic(Ogre::VES_TEXTURE_COORDINATES) != nullptr)
            return;
        const Ogre::VertexElement* pos = decl->findElementBySemantic(Ogre::VES_POSITION);
        if (pos == nullptr || !vd->vertexBufferBinding->isBufferBound(pos->getSource()))
            return;
        const size_t numVerts = vd->vertexBufferBinding->getBuffer(pos->getSource())->getNumVertices();
        if (numVerts == 0)
            return;

        const unsigned short source = vd->vertexBufferBinding->getNextIndex();
        Ogre::HardwareVertexBufferSharedPtr buf = Ogre::HardwareBufferManager::getSingleton().createVertexBuffer(
            Ogre::VertexElement::getTypeSize(Ogre::VET_FLOAT2), numVerts, Ogre::HardwareBuffer::HBU_STATIC_WRITE_ONLY);
        std::vector<float> zeros(numVerts * 2, 0.f);
        buf->writeData(0, buf->getSizeInBytes(), zeros.data(), true);
        decl->addElement(source, 0, Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES, 0);
        vd->vertexBufferBinding->setBinding(source, buf);

        Ogre::LogManager::getSingleton().logMessage("[RoR|TexCoords] mesh '" + mesh->getName()
            + "' has no texture coordinates - added a zero UV channel (" + Ogre::StringConverter::toString(numVerts) + " vertices)");
    }

    static bool TracksVertexColour(const Ogre::MaterialPtr& mat)
    {
        for (Ogre::Technique* tech : mat->getTechniques())
            for (Ogre::Pass* pass : tech->getPasses())
                if (pass->getVertexColourTracking() != Ogre::TVC_NONE)
                    return true;
        return false;
    }
};

} // namespace RoR
