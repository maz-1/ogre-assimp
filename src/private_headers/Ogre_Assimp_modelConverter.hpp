#pragma once

#include "Ogre_Assimp_materialLoader.hpp"
#include "Ogre_Assimp_sceneAnalysis.hpp"
#include "Ogre_Assimp_skeletonImporter.hpp"

#include <OgreMatrix4.h>
#include <OgreMesh2.h>

#include <assimp/scene.h>

#include <atomic>
#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

namespace Ogre_Assimp
{
    struct SubMeshMaterialBinding
    {
        unsigned int materialIndex = 0;
        bool supportsNormalMap = true;
        unsigned int availableUvChannels = 0;
    };

    class modelConverter
    {
    public:
        modelConverter(materialLoader& matLoader, bool quietMode = false);

        void setQuietMode(bool quietMode) { mQuietMode = quietMode; }
        void setSourceName(const std::string& sourceName) { mSourceName = sourceName; }

        size_t getImportId() const { return mId; }

        Ogre::MeshPtr getStaticOgreMesh(const aiScene* scene,
                                        const std::vector<unsigned int>& meshIndices,
                                        const Ogre::Matrix4& bakedTransform = Ogre::Matrix4::IDENTITY);

        Ogre::MeshPtr getSkinnedOgreMesh(const aiScene* scene,
                                         const std::vector<SkinnedMeshEntry>& skinnedEntries,
                                         const SceneAnalysis& analysis,
                                         const skeletonImporter& skelImporter);

        size_t getMeshCount() const { return mMeshes.size(); }
        Ogre::MeshPtr getMesh(size_t index) const;

        const std::vector<SubMeshMaterialBinding>* getSubMeshBindings(const Ogre::Mesh* mesh) const;

        size_t getCreatedMeshCount() const { return mCreatedMeshNames.size(); }
        void releaseCreatedMeshesSince(size_t keepCount);
        void releaseAllMeshes();

    private:
        struct SubMeshBuildDesc
        {
            unsigned int meshIndex = 0;
            Ogre::Matrix4 transform = Ogre::Matrix4::IDENTITY;
            bool isSkinned = false;
        };

        Ogre::MeshPtr buildMeshFromDescriptors(const aiScene* scene,
                                               const std::vector<SubMeshBuildDesc>& descs,
                                               const std::string& suffixTag,
                                               const SceneAnalysis* analysis,
                                               const skeletonImporter* skelImporter);

        bool convertSubMesh(Ogre::MeshPtr& ogreMesh,
                            const aiScene* scene,
                            const SubMeshBuildDesc& desc,
                            const SceneAnalysis* analysis,
                            const skeletonImporter* skelImporter,
                            SubMeshMaterialBinding& outBinding,
                            Ogre::Vector3& inOutMin,
                            Ogre::Vector3& inOutMax,
                            bool& inOutHasBounds);

        std::string makeUniqueMeshName(const std::string& baseName) const;

        materialLoader& mMaterialLoader;
        bool mQuietMode = false;
        std::string mSourceName;
        size_t mId = 0;

        static std::atomic<size_t> mNextId;

        std::vector<Ogre::MeshPtr> mMeshes;
        std::vector<std::string> mCreatedMeshNames;
        std::unordered_map<std::string, Ogre::MeshPtr> mStaticMeshCache;
        std::unordered_map<const Ogre::Mesh*, std::vector<SubMeshMaterialBinding>> mSubMeshBindings;
    };
} // namespace Ogre_Assimp
