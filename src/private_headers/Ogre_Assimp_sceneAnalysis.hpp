#pragma once

#include <OgreMatrix4.h>
#include <assimp/scene.h>

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Ogre_Assimp
{
    struct SkinnedMeshEntry
    {
        const aiNode* node = nullptr;
        unsigned int meshIndex = 0;
    };

    struct TagPointAttachment
    {
        const aiNode* parentBoneNode = nullptr;
        const aiNode* childNode = nullptr;
    };

    /// Analyzes an Assimp aiScene to separate static meshes, skinned meshes,
    /// skeleton bone nodes (keyed by pointer to avoid duplicate-name collisions),
    /// bind-pose world matrices, and bone-attached TagPoint subtrees.
    class SceneAnalysis
    {
    public:
        void analyze(const aiScene* scene, bool quietMode);

        bool hasSkeleton() const { return !skinnedMeshes.empty() && !neededBoneNodes.empty(); }

        const aiNode* findSkeletonParent(const aiNode* node) const;
        Ogre::Matrix4 getBoneBindWorld(const aiNode* node) const;
        Ogre::Matrix4 getNodeWorldTransform(const aiNode* node) const;
        const aiNode* findNodeByName(const std::string& name) const;

        bool isBoneNode(const aiNode* node) const;
        bool isAnimatedNode(const aiNode* node) const;
        bool hasUnskinnedMeshes(const aiNode* node) const;
        std::vector<unsigned int> getUnskinnedMeshIndices(const aiNode* node) const;

        const aiScene* scene = nullptr;
        std::vector<const aiNode*> allNodes;
        std::unordered_map<const aiNode*, Ogre::Matrix4> nodeWorldTransform;
        std::unordered_map<std::string, const aiNode*> nodesByName;

        std::unordered_set<const aiNode*> weightedBoneNodes;
        std::unordered_set<const aiNode*> animatedNodes;
        std::unordered_set<const aiNode*> neededBoneNodes;
        std::unordered_map<const aiNode*, Ogre::Matrix4> boneBindWorld;

        std::vector<SkinnedMeshEntry> skinnedMeshes;
        std::vector<TagPointAttachment> tagPointAttachments;

    private:
        void collectNodesAndTransforms(const aiNode* node, const Ogre::Matrix4& parentTransform);
        void collectAnimations();
        void collectMeshAndBoneData(bool quietMode);
        void flagBoneHierarchy(const aiNode* node, const aiNode* meshNode);
        bool subtreeNeedsSkeleton(const aiNode* node) const;
        void markChildBoneNodes(const aiNode* boneNode);
        void collectTagPointAttachments(const aiNode* node);
    };
} // namespace Ogre_Assimp
