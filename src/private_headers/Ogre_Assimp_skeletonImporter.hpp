#pragma once

#include "Ogre_Assimp.hpp"
#include "Ogre_Assimp_sceneAnalysis.hpp"

#include <OgreMesh2.h>
#include <OgreSkeleton.h>

#include <assimp/scene.h>

#include <atomic>
#include <cstddef>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Ogre_Assimp
{
    class skeletonImporter
    {
    public:
        skeletonImporter();

        void setOptions(const AssimpLoaderOptions& options) { mOptions = options; }
        void setSourceName(const std::string& sourceName) { mSourceName = sourceName; }

        size_t getImportId() const { return mId; }

        void loadSkeleton(const SceneAnalysis& analysis);

        bool hasSkeleton() const { return !mSkeleton.isNull(); }
        Ogre::v1::SkeletonPtr getSkeleton() const { return mSkeleton; }

        /// Attach this skeleton to a v2::Mesh and return true if valid.
        bool notifyMeshSkeleton(Ogre::MeshPtr& mesh) const;

        /// Look up the Ogre v1 bone handle for a specific Assimp scene node or bone name.
        bool findBoneHandle(const aiNode* node, unsigned short& outHandle) const;
        bool findBoneHandleByName(const std::string& boneName, unsigned short& outHandle) const;
        Ogre::v1::OldBone* findOgreBone(const aiNode* node) const;

        size_t getCreatedSkeletonCount() const { return mCreatedSkeletonNames.size(); }
        void releaseCreatedSkeletonsSince(size_t keepCount);
        void releaseSkeletons();

    private:
        struct KeyframeState
        {
            Ogre::Vector3 position = Ogre::Vector3::ZERO;
            Ogre::Quaternion orientation = Ogre::Quaternion::IDENTITY;
            Ogre::Vector3 scale = Ogre::Vector3::UNIT_SCALE;
        };

        std::string makeUniqueSkeletonName(const std::string& baseName) const;
        std::string makeUniqueBoneName(const aiNode* node,
                                       std::unordered_set<std::string>& usedNames) const;
        void createBones(const SceneAnalysis& analysis);
        void parseAnimations(const SceneAnalysis& analysis);
        void parseAnimation(const SceneAnalysis& analysis,
                            const aiAnimation* anim,
                            unsigned int animIndex,
                            std::unordered_set<std::string>& usedAnimNames);

        AssimpLoaderOptions mOptions;
        std::string mSourceName;
        size_t mId = 0;

        static std::atomic<size_t> mNextId;

        Ogre::v1::SkeletonPtr mSkeleton;
        std::unordered_map<const aiNode*, Ogre::v1::OldBone*> mBoneByNode;
        std::unordered_map<std::string, Ogre::v1::OldBone*> mBoneByOriginalName;
        std::vector<std::string> mCreatedSkeletonNames;
    };
} // namespace Ogre_Assimp
