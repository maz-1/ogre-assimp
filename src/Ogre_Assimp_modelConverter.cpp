#include "Ogre_Assimp_modelConverter.hpp"
#include "Ogre_Assimp_common.hpp"
#include "Ogre_Assimp_scopeExit.hpp"

#include <Math/Simple/OgreAabb.h>
#include <OgreMemoryAllocatorConfig.h>
#include <OgreMeshManager2.h>
#include <OgreRenderSystem.h>
#include <OgreResourceGroupManager.h>
#include <OgreRoot.h>
#include <OgreSubMesh2.h>
#include <Vao/OgreIndexBufferPacked.h>
#include <Vao/OgreVaoManager.h>
#include <Vao/OgreVertexArrayObject.h>
#include <Vao/OgreVertexBufferPacked.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <sstream>

namespace Ogre_Assimp
{
    std::atomic<size_t> modelConverter::mNextId{ 1 };

    namespace
    {
        template <typename T>
        class GeometryBuffer
        {
        public:
            GeometryBuffer() = default;
            explicit GeometryBuffer(size_t count)
                : mCount(count)
            {
                if(count > 0)
                {
                    mData = reinterpret_cast<T*>(
                        OGRE_MALLOC_SIMD(count * sizeof(T), Ogre::MEMCATEGORY_GEOMETRY));
                    std::memset(mData, 0, count * sizeof(T));
                }
            }

            GeometryBuffer(const GeometryBuffer&) = delete;
            GeometryBuffer& operator=(const GeometryBuffer&) = delete;

            GeometryBuffer(GeometryBuffer&& other) noexcept
                : mData(other.mData), mCount(other.mCount)
            {
                other.mData = nullptr;
                other.mCount = 0;
            }

            GeometryBuffer& operator=(GeometryBuffer&& other) noexcept
            {
                if(this != &other)
                {
                    reset();
                    mData = other.mData;
                    mCount = other.mCount;
                    other.mData = nullptr;
                    other.mCount = 0;
                }
                return *this;
            }

            ~GeometryBuffer() { reset(); }

            void reset()
            {
                if(mData)
                {
                    OGRE_FREE_SIMD(mData, Ogre::MEMCATEGORY_GEOMETRY);
                    mData = nullptr;
                    mCount = 0;
                }
            }

            T* data() { return mData; }
            const T* data() const { return mData; }
            size_t size() const { return mCount; }

        private:
            T* mData = nullptr;
            size_t mCount = 0;
        };

        Ogre::Vector3 safeNormalized(const Ogre::Vector3& v, const Ogre::Vector3& fallback)
        {
            const float len = v.length();
            if(len > 1e-8f)
                return v / len;
            return fallback;
        }

        Ogre::Vector3 pickOrthogonal(const Ogre::Vector3& normal)
        {
            const Ogre::Vector3 axis =
                (std::abs(normal.x) < 0.9f) ? Ogre::Vector3::UNIT_X : Ogre::Vector3::UNIT_Y;
            return safeNormalized(normal.crossProduct(axis), Ogre::Vector3::UNIT_X);
        }

        std::string makeMeshIndicesKey(const std::vector<unsigned int>& indices)
        {
            std::ostringstream ss;
            for(size_t i = 0; i < indices.size(); ++i)
            {
                if(i > 0)
                    ss << '_';
                ss << indices[i];
            }
            return ss.str();
        }
    } // namespace

    modelConverter::modelConverter(materialLoader& matLoader, bool quietMode)
        : mMaterialLoader(matLoader)
        , mQuietMode(quietMode)
        , mId(mNextId.fetch_add(1))
    {
    }

    std::string modelConverter::makeUniqueMeshName(const std::string& baseName) const
    {
        auto& meshMgr = Ogre::MeshManager::getSingleton();
        std::string candidate = baseName;
        unsigned int suffix = 1;
        while(meshMgr.resourceExists(candidate))
        {
            candidate = baseName + "_dup" + std::to_string(suffix++);
        }
        return candidate;
    }

    Ogre::MeshPtr modelConverter::getStaticOgreMesh(const aiScene* scene,
                                                     const std::vector<unsigned int>& meshIndices,
                                                     const Ogre::Matrix4& bakedTransform)
    {
        if(!scene || meshIndices.empty())
            return Ogre::MeshPtr();

        const bool isIdentityTransform = (bakedTransform == Ogre::Matrix4::IDENTITY);
        const std::string cacheKey = makeMeshIndicesKey(meshIndices);
        if(isIdentityTransform)
        {
            auto it = mStaticMeshCache.find(cacheKey);
            if(it != mStaticMeshCache.end() && !it->second.isNull())
                return it->second;
        }

        std::vector<SubMeshBuildDesc> descs;
        descs.reserve(meshIndices.size());
        for(unsigned int idx : meshIndices)
        {
            if(idx < scene->mNumMeshes)
                descs.push_back({ idx, bakedTransform, false });
        }
        if(descs.empty())
            return Ogre::MeshPtr();

        const std::string tag = isIdentityTransform
                                    ? ("static_" + cacheKey)
                                    : ("static_baked_" + cacheKey + "_" + std::to_string(mCreatedMeshNames.size()));
        Ogre::MeshPtr mesh = buildMeshFromDescriptors(scene, descs, tag, nullptr, nullptr);
        if(isIdentityTransform && !mesh.isNull())
            mStaticMeshCache.emplace(cacheKey, mesh);
        return mesh;
    }

    Ogre::MeshPtr modelConverter::getSkinnedOgreMesh(const aiScene* scene,
                                                      const std::vector<SkinnedMeshEntry>& skinnedEntries,
                                                      const SceneAnalysis& analysis,
                                                      const skeletonImporter& skelImporter)
    {
        if(!scene || skinnedEntries.empty())
            return Ogre::MeshPtr();

        std::vector<SubMeshBuildDesc> descs;
        descs.reserve(skinnedEntries.size());
        for(const SkinnedMeshEntry& entry : skinnedEntries)
        {
            if(entry.meshIndex < scene->mNumMeshes)
            {
                const Ogre::Matrix4 meshWorld =
                    entry.node ? analysis.getNodeWorldTransform(entry.node) : Ogre::Matrix4::IDENTITY;
                descs.push_back({ entry.meshIndex, meshWorld, true });
            }
        }
        if(descs.empty())
            return Ogre::MeshPtr();

        Ogre::MeshPtr mesh = buildMeshFromDescriptors(
            scene, descs, "skinned", &analysis, &skelImporter);
        if(!mesh.isNull() && skelImporter.hasSkeleton())
        {
            skelImporter.notifyMeshSkeleton(mesh);
        }
        return mesh;
    }

    Ogre::MeshPtr modelConverter::buildMeshFromDescriptors(
        const aiScene* scene,
        const std::vector<SubMeshBuildDesc>& descs,
        const std::string& suffixTag,
        const SceneAnalysis* analysis,
        const skeletonImporter* skelImporter)
    {
        const std::string prefix = mSourceName.empty() ? "AssimpModel" : sanitizeName(mSourceName);
        const std::string meshName = makeUniqueMeshName(
            "Assimp_mesh_" + std::to_string(mId) + "_" + prefix + "_" + suffixTag);

        Ogre::MeshPtr ogreMesh = Ogre::MeshManager::getSingleton().createManual(
            meshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
        if(ogreMesh.isNull())
        {
            OgreLogError("Failed to create manual Ogre::Mesh '" + meshName + "'");
            return Ogre::MeshPtr();
        }

        mCreatedMeshNames.push_back(meshName);
        mMeshes.push_back(ogreMesh);

        Ogre::Vector3 minBounds(Ogre::Vector3::ZERO);
        Ogre::Vector3 maxBounds(Ogre::Vector3::ZERO);
        bool hasBounds = false;

        std::vector<SubMeshMaterialBinding> bindings;
        bindings.reserve(descs.size());

        for(const SubMeshBuildDesc& desc : descs)
        {
            SubMeshMaterialBinding binding;
            if(convertSubMesh(ogreMesh, scene, desc, analysis, skelImporter,
                              binding, minBounds, maxBounds, hasBounds))
            {
                bindings.push_back(binding);
            }
        }

        if(ogreMesh->getNumSubMeshes() == 0)
        {
            OgreLogWarn("Mesh '" + meshName + "' produced no renderable submeshes; removing empty mesh.");
            mSubMeshBindings.erase(ogreMesh.get());
            mMeshes.pop_back();
            const std::string removedName = mCreatedMeshNames.back();
            mCreatedMeshNames.pop_back();
            ogreMesh.reset();
            Ogre::MeshManager::getSingleton().remove(removedName);
            return Ogre::MeshPtr();
        }

        if(!hasBounds)
        {
            minBounds = Ogre::Vector3(-0.001f);
            maxBounds = Ogre::Vector3(0.001f);
        }
        else
        {
            // Ensure non-degenerate AABB thickness for flat / line / single-point geometry
            for(int axis = 0; axis < 3; ++axis)
            {
                if(maxBounds[axis] - minBounds[axis] < 1e-5f)
                {
                    minBounds[axis] -= 1e-4f;
                    maxBounds[axis] += 1e-4f;
                }
            }
        }

        const Ogre::Aabb aabb = Ogre::Aabb::newFromExtents(minBounds, maxBounds);
        ogreMesh->_setBounds(aabb, true);

        mSubMeshBindings[ogreMesh.get()] = std::move(bindings);

        OgreLogInfo("Converted mesh '" + meshName + "' (" +
                        std::to_string(ogreMesh->getNumSubMeshes()) + " submesh(es))",
                    mQuietMode);
        return ogreMesh;
    }

    bool modelConverter::convertSubMesh(
        Ogre::MeshPtr& ogreMesh,
        const aiScene* scene,
        const SubMeshBuildDesc& desc,
        const SceneAnalysis* analysis,
        const skeletonImporter* skelImporter,
        SubMeshMaterialBinding& outBinding,
        Ogre::Vector3& inOutMin,
        Ogre::Vector3& inOutMax,
        bool& inOutHasBounds)
    {
        if(!scene || desc.meshIndex >= scene->mNumMeshes)
            return false;

        const aiMesh* aiM = scene->mMeshes[desc.meshIndex];
        if(!aiM || aiM->mNumVertices == 0)
            return false;

        auto* root = Ogre::Root::getSingletonPtr();
        if(!root || !root->getRenderSystem() || !root->getRenderSystem()->getVaoManager())
            return false;
        Ogre::VaoManager* vaoMgr = root->getRenderSystem()->getVaoManager();

        // Determine primitive topology and gather index list
        Ogre::OperationType opType = Ogre::OT_TRIANGLE_LIST;
        unsigned int indicesPerFace = 3;
        if(aiM->mNumFaces > 0)
        {
            if((aiM->mPrimitiveTypes & aiPrimitiveType_TRIANGLE) != 0 || aiM->mFaces[0].mNumIndices == 3)
            {
                opType = Ogre::OT_TRIANGLE_LIST;
                indicesPerFace = 3;
            }
            else if((aiM->mPrimitiveTypes & aiPrimitiveType_LINE) != 0 || aiM->mFaces[0].mNumIndices == 2)
            {
                opType = Ogre::OT_LINE_LIST;
                indicesPerFace = 2;
            }
            else if((aiM->mPrimitiveTypes & aiPrimitiveType_POINT) != 0 || aiM->mFaces[0].mNumIndices == 1)
            {
                opType = Ogre::OT_POINT_LIST;
                indicesPerFace = 1;
            }
            else
            {
                OgreLogWarn("Skipping mesh with unsupported primitive vertex count.");
                return false;
            }
        }
        else if((aiM->mPrimitiveTypes & aiPrimitiveType_POINT) != 0)
        {
            opType = Ogre::OT_POINT_LIST;
            indicesPerFace = 1;
        }
        else
        {
            return false;
        }

        Ogre::Matrix3 linear3x3;
        desc.transform.extract3x3Matrix(linear3x3);
        const float det = linear3x3.Determinant();
        const bool flipWinding = (det < 0.0f) && (opType == Ogre::OT_TRIANGLE_LIST);

        Ogre::Matrix3 normalMat = Ogre::Matrix3::IDENTITY;
        if(std::abs(det) > 1e-12f)
            normalMat = linear3x3.Inverse().Transpose();
        else
            normalMat = linear3x3;

        std::vector<std::uint32_t> indices;
        if(aiM->mNumFaces > 0)
        {
            indices.reserve(static_cast<size_t>(aiM->mNumFaces) * indicesPerFace);
            for(unsigned int f = 0; f < aiM->mNumFaces; ++f)
            {
                const aiFace& face = aiM->mFaces[f];
                if(face.mNumIndices != indicesPerFace)
                    continue;
                if(indicesPerFace == 3 && flipWinding)
                {
                    indices.push_back(face.mIndices[0]);
                    indices.push_back(face.mIndices[2]);
                    indices.push_back(face.mIndices[1]);
                }
                else
                {
                    for(unsigned int k = 0; k < indicesPerFace; ++k)
                        indices.push_back(face.mIndices[k]);
                }
            }
        }
        else
        {
            indices.reserve(aiM->mNumVertices);
            for(unsigned int v = 0; v < aiM->mNumVertices; ++v)
                indices.push_back(v);
        }

        if(indices.empty())
            return false;

        const size_t vertexCount = aiM->mNumVertices;
        std::vector<Ogre::Vector3> positions(vertexCount);
        std::vector<Ogre::Vector3> normals(vertexCount, Ogre::Vector3::ZERO);

        for(size_t v = 0; v < vertexCount; ++v)
        {
            const aiVector3D& p = aiM->mVertices[v];
            const Ogre::Vector3 transformed = desc.transform * Ogre::Vector3(p.x, p.y, p.z);
            positions[v] = transformed;

            if(!inOutHasBounds)
            {
                inOutMin = transformed;
                inOutMax = transformed;
                inOutHasBounds = true;
            }
            else
            {
                inOutMin.makeFloor(transformed);
                inOutMax.makeCeil(transformed);
            }
        }

        if(aiM->HasNormals())
        {
            for(size_t v = 0; v < vertexCount; ++v)
            {
                const aiVector3D& n = aiM->mNormals[v];
                normals[v] = safeNormalized(normalMat * Ogre::Vector3(n.x, n.y, n.z), Ogre::Vector3::UNIT_Y);
            }
        }
        else if(opType == Ogre::OT_TRIANGLE_LIST)
        {
            for(size_t i = 0; i + 2 < indices.size(); i += 3)
            {
                const std::uint32_t i0 = indices[i];
                const std::uint32_t i1 = indices[i + 1];
                const std::uint32_t i2 = indices[i + 2];
                if(i0 < vertexCount && i1 < vertexCount && i2 < vertexCount)
                {
                    const Ogre::Vector3 faceNormal =
                        (positions[i1] - positions[i0]).crossProduct(positions[i2] - positions[i0]);
                    normals[i0] += faceNormal;
                    normals[i1] += faceNormal;
                    normals[i2] += faceNormal;
                }
            }
            for(size_t v = 0; v < vertexCount; ++v)
                normals[v] = safeNormalized(normals[v], Ogre::Vector3::UNIT_Y);
        }
        else
        {
            for(size_t v = 0; v < vertexCount; ++v)
                normals[v] = Ogre::Vector3::UNIT_Y;
        }

        // Material + tangent preparation
        const unsigned int matIndex = aiM->mMaterialIndex;
        const bool matHasNormalMap = mMaterialLoader.materialHasNormalMap(matIndex);
        const bool hasAssimpTangents = aiM->HasTangentsAndBitangents();
        const bool canComputeTangents =
            (opType == Ogre::OT_TRIANGLE_LIST) && aiM->HasTextureCoords(0);
        const bool includeTangents =
            hasAssimpTangents || (matHasNormalMap && canComputeTangents);

        std::vector<Ogre::Vector4> tangents;
        if(hasAssimpTangents)
        {
            tangents.resize(vertexCount);
            for(size_t v = 0; v < vertexCount; ++v)
            {
                const Ogre::Vector3 rawT = linear3x3 * Ogre::Vector3(
                    aiM->mTangents[v].x, aiM->mTangents[v].y, aiM->mTangents[v].z);
                const Ogre::Vector3 rawB = linear3x3 * Ogre::Vector3(
                    aiM->mBitangents[v].x, aiM->mBitangents[v].y, aiM->mBitangents[v].z);
                const Ogre::Vector3& n = normals[v];
                const Ogre::Vector3 orthoT = safeNormalized(rawT - n * n.dotProduct(rawT), pickOrthogonal(n));
                const float handedness = (n.crossProduct(orthoT).dotProduct(rawB) < 0.0f) ? -1.0f : 1.0f;
                tangents[v] = Ogre::Vector4(orthoT.x, orthoT.y, orthoT.z, handedness);
            }
        }
        else if(includeTangents)
        {
            // Lengyel tangent generation directly producing Ogre VET_FLOAT4 (T.xyz, handedness)
            std::vector<Ogre::Vector3> tan1(vertexCount, Ogre::Vector3::ZERO);
            std::vector<Ogre::Vector3> tan2(vertexCount, Ogre::Vector3::ZERO);

            for(size_t i = 0; i + 2 < indices.size(); i += 3)
            {
                const std::uint32_t i0 = indices[i];
                const std::uint32_t i1 = indices[i + 1];
                const std::uint32_t i2 = indices[i + 2];
                if(i0 >= vertexCount || i1 >= vertexCount || i2 >= vertexCount)
                    continue;

                const Ogre::Vector3& p0 = positions[i0];
                const Ogre::Vector3& p1 = positions[i1];
                const Ogre::Vector3& p2 = positions[i2];

                const aiVector3D& uv0 = aiM->mTextureCoords[0][i0];
                const aiVector3D& uv1 = aiM->mTextureCoords[0][i1];
                const aiVector3D& uv2 = aiM->mTextureCoords[0][i2];

                const float x1 = p1.x - p0.x;
                const float x2 = p2.x - p0.x;
                const float y1 = p1.y - p0.y;
                const float y2 = p2.y - p0.y;
                const float z1 = p1.z - p0.z;
                const float z2 = p2.z - p0.z;

                const float s1 = uv1.x - uv0.x;
                const float s2 = uv2.x - uv0.x;
                const float t1 = uv1.y - uv0.y;
                const float t2 = uv2.y - uv0.y;

                const float rDen = s1 * t2 - s2 * t1;
                if(std::abs(rDen) <= 1e-12f)
                    continue;

                const float r = 1.0f / rDen;
                const Ogre::Vector3 sdir((t2 * x1 - t1 * x2) * r,
                                         (t2 * y1 - t1 * y2) * r,
                                         (t2 * z1 - t1 * z2) * r);
                const Ogre::Vector3 tdir((s1 * x2 - s2 * x1) * r,
                                         (s1 * y2 - s2 * y1) * r,
                                         (s1 * z2 - s2 * z1) * r);

                tan1[i0] += sdir;
                tan1[i1] += sdir;
                tan1[i2] += sdir;
                tan2[i0] += tdir;
                tan2[i1] += tdir;
                tan2[i2] += tdir;
            }

            tangents.resize(vertexCount);
            for(size_t v = 0; v < vertexCount; ++v)
            {
                const Ogre::Vector3& n = normals[v];
                const Ogre::Vector3& t = tan1[v];
                const Ogre::Vector3 orthoT = safeNormalized(t - n * n.dotProduct(t), pickOrthogonal(n));
                const float handedness = (n.crossProduct(orthoT).dotProduct(tan2[v]) < 0.0f) ? -1.0f : 1.0f;
                tangents[v] = Ogre::Vector4(orthoT.x, orthoT.y, orthoT.z, handedness);
            }
        }

        const bool supportsNormalMap = (!matHasNormalMap) || includeTangents;

        // Gather UV channels
        std::vector<unsigned int> uvChannels;
        const unsigned int maxUvChannels = std::min<unsigned int>(aiM->GetNumUVChannels(), 8u);
        for(unsigned int ch = 0; ch < maxUvChannels; ++ch)
        {
            if(aiM->HasTextureCoords(ch))
                uvChannels.push_back(ch);
        }

        const bool hasVertexColor = aiM->HasVertexColors(0);
        const bool hasSkinning =
            desc.isSkinned && aiM->HasBones() && skelImporter != nullptr && skelImporter->hasSkeleton();

        // Collect bone weights if skinned
        struct VertexBoneWeight
        {
            std::uint8_t localBoneIdx = 0;
            float weight = 0.0f;
        };
        std::vector<std::vector<VertexBoneWeight>> vertexInfluences;
        std::vector<unsigned short> blendIndexToBoneIndexMap;

        if(hasSkinning)
        {
            vertexInfluences.resize(vertexCount);
            std::unordered_map<unsigned short, std::uint8_t> handleToLocalIdx;

            for(unsigned int b = 0; b < aiM->mNumBones; ++b)
            {
                const aiBone* aiB = aiM->mBones[b];
                if(!aiB)
                    continue;

                unsigned short ogreHandle = 0;
                bool foundHandle = false;
                if(analysis)
                {
                    if(const aiNode* boneNode = analysis->findNodeByName(aiB->mName.C_Str()))
                        foundHandle = skelImporter->findBoneHandle(boneNode, ogreHandle);
                }
                if(!foundHandle)
                    foundHandle = skelImporter->findBoneHandleByName(aiB->mName.C_Str(), ogreHandle);
                if(!foundHandle)
                    continue;

                std::uint8_t localIdx = 0;
                auto mapIt = handleToLocalIdx.find(ogreHandle);
                if(mapIt != handleToLocalIdx.end())
                {
                    localIdx = mapIt->second;
                }
                else
                {
                    if(blendIndexToBoneIndexMap.size() >= 256)
                    {
                        OgreLogWarn("SubMesh exceeds 256 referenced bones; extra bone weights dropped.");
                        continue;
                    }
                    localIdx = static_cast<std::uint8_t>(blendIndexToBoneIndexMap.size());
                    blendIndexToBoneIndexMap.push_back(ogreHandle);
                    handleToLocalIdx.emplace(ogreHandle, localIdx);
                }

                for(unsigned int w = 0; w < aiB->mNumWeights; ++w)
                {
                    const aiVertexWeight& vw = aiB->mWeights[w];
                    if(vw.mVertexId < vertexCount && vw.mWeight > 0.0f)
                    {
                        vertexInfluences[vw.mVertexId].push_back({ localIdx, vw.mWeight });
                    }
                }
            }
        }

        const bool emitSkinningElements = hasSkinning && !blendIndexToBoneIndexMap.empty();

        // Build vertex element layout
        Ogre::VertexElement2Vec vertexElements;
        vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
        vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_NORMAL));
        if(includeTangents)
            vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_TANGENT));
        if(hasVertexColor)
            vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_DIFFUSE));
        for(size_t c = 0; c < uvChannels.size(); ++c)
            vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES));
        if(emitSkinningElements)
        {
            vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_UBYTE4, Ogre::VES_BLEND_INDICES));
            vertexElements.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_BLEND_WEIGHTS));
        }

        const size_t vertexStrideBytes = Ogre::VaoManager::calculateVertexSize(vertexElements);
        GeometryBuffer<std::uint8_t> vertexData(vertexCount * vertexStrideBytes);
        std::uint8_t* writePtr = vertexData.data();

        auto writeFloats = [&](const float* src, size_t count) {
            std::memcpy(writePtr, src, count * sizeof(float));
            writePtr += count * sizeof(float);
        };

        for(size_t v = 0; v < vertexCount; ++v)
        {
            const float posVals[3] = { positions[v].x, positions[v].y, positions[v].z };
            writeFloats(posVals, 3);

            const float normVals[3] = { normals[v].x, normals[v].y, normals[v].z };
            writeFloats(normVals, 3);

            if(includeTangents)
            {
                const float tanVals[4] = { tangents[v].x, tangents[v].y, tangents[v].z, tangents[v].w };
                writeFloats(tanVals, 4);
            }

            if(hasVertexColor)
            {
                const aiColor4D& col = aiM->mColors[0][v];
                const float colVals[4] = { col.r, col.g, col.b, col.a };
                writeFloats(colVals, 4);
            }

            for(unsigned int ch : uvChannels)
            {
                const aiVector3D& uv = aiM->mTextureCoords[ch][v];
                const float uvVals[2] = { uv.x, uv.y };
                writeFloats(uvVals, 2);
            }

            if(emitSkinningElements)
            {
                auto& infList = vertexInfluences[v];
                if(infList.size() > 4)
                {
                    std::partial_sort(infList.begin(), infList.begin() + 4, infList.end(),
                                      [](const VertexBoneWeight& a, const VertexBoneWeight& b) {
                                          return a.weight > b.weight;
                                      });
                    infList.resize(4);
                }

                std::uint8_t boneIdxVals[4] = { 0, 0, 0, 0 };
                float weightVals[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
                float totalWeight = 0.0f;
                for(size_t k = 0; k < infList.size() && k < 4; ++k)
                {
                    boneIdxVals[k] = infList[k].localBoneIdx;
                    weightVals[k] = infList[k].weight;
                    totalWeight += infList[k].weight;
                }

                if(totalWeight > 1e-8f)
                {
                    const float invSum = 1.0f / totalWeight;
                    for(size_t k = 0; k < 4; ++k)
                        weightVals[k] *= invSum;
                }
                else
                {
                    boneIdxVals[0] = 0;
                    weightVals[0] = 1.0f;
                }

                std::memcpy(writePtr, boneIdxVals, sizeof(boneIdxVals));
                writePtr += sizeof(boneIdxVals);
                writeFloats(weightVals, 4);
            }
        }

        // Create GPU vertex buffer
        Ogre::VertexBufferPacked* vbo = vaoMgr->createVertexBuffer(
            vertexElements, vertexCount, Ogre::BT_IMMUTABLE, vertexData.data(), false);
        auto vboGuard = makeScopeExit([&]() {
            if(vbo)
                vaoMgr->destroyVertexBuffer(vbo);
        });

        // Create GPU index buffer (16-bit when possible, otherwise 32-bit)
        std::uint32_t maxIndex = 0;
        for(std::uint32_t idx : indices)
        {
            if(idx > maxIndex)
                maxIndex = idx;
        }

        Ogre::IndexBufferPacked* ibo = nullptr;
        if(maxIndex <= 65535u && vertexCount <= 65535u)
        {
            GeometryBuffer<std::uint16_t> indexData16(indices.size());
            std::uint16_t* dst = indexData16.data();
            for(size_t i = 0; i < indices.size(); ++i)
                dst[i] = static_cast<std::uint16_t>(indices[i]);

            ibo = vaoMgr->createIndexBuffer(
                Ogre::IndexBufferPacked::IT_16BIT,
                indices.size(),
                Ogre::BT_IMMUTABLE,
                indexData16.data(),
                false);
        }
        else
        {
            GeometryBuffer<std::uint32_t> indexData32(indices.size());
            std::memcpy(indexData32.data(), indices.data(), indices.size() * sizeof(std::uint32_t));
            ibo = vaoMgr->createIndexBuffer(
                Ogre::IndexBufferPacked::IT_32BIT,
                indices.size(),
                Ogre::BT_IMMUTABLE,
                indexData32.data(),
                false);
        }

        auto iboGuard = makeScopeExit([&]() {
            if(ibo)
                vaoMgr->destroyIndexBuffer(ibo);
        });

        Ogre::VertexBufferPackedVec vertexBuffers;
        vertexBuffers.push_back(vbo);

        Ogre::VertexArrayObject* vao = vaoMgr->createVertexArrayObject(vertexBuffers, ibo, opType);
        auto vaoGuard = makeScopeExit([&]() {
            if(vao)
                vaoMgr->destroyVertexArrayObject(vao);
        });

        Ogre::SubMesh* subMesh = ogreMesh->createSubMesh();
        subMesh->mVao[Ogre::VpNormal].push_back(vao);
        subMesh->mVao[Ogre::VpShadow].push_back(vao);

        // VAO now owns VBO and IBO, and SubMesh owns VAO
        vaoGuard.release();
        iboGuard.release();
        vboGuard.release();

        if(emitSkinningElements)
        {
            subMesh->mBlendIndexToBoneIndexMap.reserve(blendIndexToBoneIndexMap.size());
            for(unsigned short boneHandle : blendIndexToBoneIndexMap)
                subMesh->mBlendIndexToBoneIndexMap.push_back(boneHandle);
        }

        const unsigned int availableUvCount = static_cast<unsigned int>(uvChannels.size());
        const std::string datablockName = mMaterialLoader.getDatablockNameForMesh(
            matIndex, supportsNormalMap, availableUvCount);
        if(!datablockName.empty())
            subMesh->setMaterialName(datablockName);

        outBinding.materialIndex = matIndex;
        outBinding.supportsNormalMap = supportsNormalMap;
        outBinding.availableUvChannels = availableUvCount;
        return true;
    }

    Ogre::MeshPtr modelConverter::getMesh(size_t index) const
    {
        if(index < mMeshes.size())
            return mMeshes[index];
        return Ogre::MeshPtr();
    }

    const std::vector<SubMeshMaterialBinding>* modelConverter::getSubMeshBindings(const Ogre::Mesh* mesh) const
    {
        auto it = mSubMeshBindings.find(mesh);
        if(it != mSubMeshBindings.end())
            return &it->second;
        return nullptr;
    }

    void modelConverter::releaseCreatedMeshesSince(size_t keepCount)
    {
        if(keepCount == 0)
        {
            mStaticMeshCache.clear();
            mSubMeshBindings.clear();
        }

        if(keepCount < mMeshes.size())
        {
            for(size_t i = keepCount; i < mMeshes.size(); ++i)
            {
                const Ogre::Mesh* doomed = mMeshes[i].get();
                mSubMeshBindings.erase(doomed);
                for(auto cacheIt = mStaticMeshCache.begin(); cacheIt != mStaticMeshCache.end();)
                {
                    if(cacheIt->second.get() == doomed)
                        cacheIt = mStaticMeshCache.erase(cacheIt);
                    else
                        ++cacheIt;
                }
                mMeshes[i].reset();
            }
            mMeshes.resize(keepCount);
        }

        if(keepCount >= mCreatedMeshNames.size())
            return;

        auto* meshMgr = Ogre::MeshManager::getSingletonPtr();
        for(size_t i = mCreatedMeshNames.size(); i > keepCount; --i)
        {
            const std::string& name = mCreatedMeshNames[i - 1];
            if(meshMgr && meshMgr->resourceExists(name))
            {
                meshMgr->remove(name);
            }
        }
        mCreatedMeshNames.resize(keepCount);
    }

    void modelConverter::releaseAllMeshes()
    {
        releaseCreatedMeshesSince(0);
    }
} // namespace Ogre_Assimp
