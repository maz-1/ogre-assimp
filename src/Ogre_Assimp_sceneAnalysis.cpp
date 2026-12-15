#include "Ogre_Assimp_sceneAnalysis.hpp"
#include "Ogre_Assimp_common.hpp"

#include <cmath>
#include <sstream>

namespace Ogre_Assimp
{
    void SceneAnalysis::analyze(const aiScene* inputScene, bool quietMode)
    {
        scene = inputScene;
        allNodes.clear();
        nodeWorldTransform.clear();
        nodesByName.clear();
        weightedBoneNodes.clear();
        animatedNodes.clear();
        neededBoneNodes.clear();
        boneBindWorld.clear();
        skinnedMeshes.clear();
        tagPointAttachments.clear();

        if(!scene || !scene->mRootNode)
            return;

        collectNodesAndTransforms(scene->mRootNode, Ogre::Matrix4::IDENTITY);
        collectAnimations();
        collectMeshAndBoneData(quietMode);

        // If an animation channel targets an ancestor of a needed bone, include that
        // ancestor chain in the skeleton so root-motion / armature transforms animate.
        if(!neededBoneNodes.empty() && !animatedNodes.empty())
        {
            std::vector<const aiNode*> initialBones(neededBoneNodes.begin(), neededBoneNodes.end());
            for(const aiNode* boneNode : initialBones)
            {
                const aiNode* cur = boneNode->mParent;
                std::vector<const aiNode*> chain;
                while(cur)
                {
                    chain.push_back(cur);
                    if(animatedNodes.count(cur))
                    {
                        for(const aiNode* n : chain)
                            neededBoneNodes.insert(n);
                        chain.clear();
                    }
                    cur = cur->mParent;
                }
            }
        }

        // Collect non-bone child subtrees directly attached to skeleton bones as TagPoints.
        if(hasSkeleton())
        {
            collectTagPointAttachments(scene->mRootNode);
        }
    }

    void SceneAnalysis::collectNodesAndTransforms(const aiNode* node, const Ogre::Matrix4& parentTransform)
    {
        if(!node)
            return;

        allNodes.push_back(node);
        const Ogre::Matrix4 world = parentTransform * toOgreMatrix4(node->mTransformation);
        nodeWorldTransform.emplace(node, world);

        const std::string nodeName = node->mName.C_Str();
        if(!nodeName.empty() && nodesByName.find(nodeName) == nodesByName.end())
            nodesByName.emplace(nodeName, node);

        for(unsigned int i = 0; i < node->mNumChildren; ++i)
        {
            collectNodesAndTransforms(node->mChildren[i], world);
        }
    }

    void SceneAnalysis::collectAnimations()
    {
        for(unsigned int animIdx = 0; animIdx < scene->mNumAnimations; ++animIdx)
        {
            const aiAnimation* anim = scene->mAnimations[animIdx];
            if(!anim)
                continue;
            for(unsigned int chIdx = 0; chIdx < anim->mNumChannels; ++chIdx)
            {
                const aiNodeAnim* channel = anim->mChannels[chIdx];
                if(!channel)
                    continue;
                if(const aiNode* target = findNodeByName(channel->mNodeName.C_Str()))
                    animatedNodes.insert(target);
            }
        }
    }

    void SceneAnalysis::collectMeshAndBoneData(bool quietMode)
    {
        std::vector<const aiNode*> boneNodesToMarkChildren;

        for(const aiNode* pNode : allNodes)
        {
            for(unsigned int idx = 0; idx < pNode->mNumMeshes; ++idx)
            {
                const unsigned int meshIdx = pNode->mMeshes[idx];
                if(meshIdx >= scene->mNumMeshes)
                    continue;
                const aiMesh* pAIMesh = scene->mMeshes[meshIdx];
                if(!pAIMesh || !pAIMesh->HasBones())
                    continue;

                skinnedMeshes.push_back({ pNode, meshIdx });

                bool hasBindPose = false;
                for(unsigned int b = 0; b < pAIMesh->mNumBones && !hasBindPose; ++b)
                {
                    hasBindPose = pAIMesh->mBones[b] && !pAIMesh->mBones[b]->mOffsetMatrix.IsIdentity();
                }

                const Ogre::Matrix4 meshWorld = getNodeWorldTransform(pNode);

                for(unsigned int b = 0; b < pAIMesh->mNumBones; ++b)
                {
                    const aiBone* pAIBone = pAIMesh->mBones[b];
                    if(!pAIBone)
                        continue;

                    const aiNode* boneNode = findNodeByName(pAIBone->mName.C_Str());
                    if(!boneNode)
                    {
                        OgreLogWarn(std::string("Bone '") + pAIBone->mName.C_Str() +
                                    "' has no matching node in the Assimp scene hierarchy");
                        continue;
                    }

                    weightedBoneNodes.insert(boneNode);

                    if(hasBindPose && boneBindWorld.find(boneNode) == boneBindWorld.end())
                    {
                        const Ogre::Matrix4 offset = toOgreMatrix4(pAIBone->mOffsetMatrix);
                        Ogre::Matrix3 offsetLinear;
                        offset.extract3x3Matrix(offsetLinear);
                        if(std::abs(offsetLinear.Determinant()) > 1e-12f)
                        {
                            boneBindWorld.emplace(boneNode, meshWorld * offset.inverse());
                        }
                    }

                    if(!quietMode)
                    {
                        OgreLogInfo(std::to_string(b) + ") Bone: " + pAIBone->mName.C_Str(), false);
                    }

                    flagBoneHierarchy(boneNode, pNode);
                    boneNodesToMarkChildren.push_back(boneNode);
                }
            }
        }

        for(const aiNode* boneNode : boneNodesToMarkChildren)
        {
            markChildBoneNodes(boneNode);
        }
    }

    void SceneAnalysis::flagBoneHierarchy(const aiNode* boneNode, const aiNode* meshNode)
    {
        const aiNode* cur = boneNode;
        while(cur)
        {
            neededBoneNodes.insert(cur);
            if(meshNode && cur == meshNode)
                break;
            if(meshNode && meshNode->mParent && cur == meshNode->mParent)
                break;
            cur = cur->mParent;
        }
    }

    bool SceneAnalysis::subtreeNeedsSkeleton(const aiNode* node) const
    {
        if(!node)
            return false;
        if(weightedBoneNodes.count(node) || neededBoneNodes.count(node) || animatedNodes.count(node))
            return true;
        for(unsigned int i = 0; i < node->mNumChildren; ++i)
        {
            if(subtreeNeedsSkeleton(node->mChildren[i]))
                return true;
        }
        return false;
    }

    void SceneAnalysis::markChildBoneNodes(const aiNode* boneNode)
    {
        if(!boneNode)
            return;

        for(unsigned int i = 0; i < boneNode->mNumChildren; ++i)
        {
            const aiNode* child = boneNode->mChildren[i];
            if(!child)
                continue;

            // If this child holds unskinned geometry and has no bone/animated descendants,
            // keep it outside the skeleton so it is attached as an Ogre::TagPoint.
            if(hasUnskinnedMeshes(child) && !subtreeNeedsSkeleton(child))
                continue;

            neededBoneNodes.insert(child);
            markChildBoneNodes(child);
        }
    }

    void SceneAnalysis::collectTagPointAttachments(const aiNode* node)
    {
        if(!node)
            return;

        if(isBoneNode(node))
        {
            for(unsigned int i = 0; i < node->mNumChildren; ++i)
            {
                const aiNode* child = node->mChildren[i];
                if(child && !isBoneNode(child))
                {
                    tagPointAttachments.push_back({ node, child });
                }
            }
        }

        for(unsigned int i = 0; i < node->mNumChildren; ++i)
        {
            collectTagPointAttachments(node->mChildren[i]);
        }
    }

    const aiNode* SceneAnalysis::findSkeletonParent(const aiNode* node) const
    {
        if(!node)
            return nullptr;
        const aiNode* parent = node->mParent;
        while(parent)
        {
            if(isBoneNode(parent))
                return parent;
            parent = parent->mParent;
        }
        return nullptr;
    }

    Ogre::Matrix4 SceneAnalysis::getBoneBindWorld(const aiNode* node) const
    {
        auto bindIt = boneBindWorld.find(node);
        if(bindIt != boneBindWorld.end())
            return bindIt->second;
        return getNodeWorldTransform(node);
    }

    Ogre::Matrix4 SceneAnalysis::getNodeWorldTransform(const aiNode* node) const
    {
        auto it = nodeWorldTransform.find(node);
        if(it != nodeWorldTransform.end())
            return it->second;
        return Ogre::Matrix4::IDENTITY;
    }

    const aiNode* SceneAnalysis::findNodeByName(const std::string& name) const
    {
        if(name.empty() || !scene || !scene->mRootNode)
            return nullptr;
        auto it = nodesByName.find(name);
        if(it != nodesByName.end())
            return it->second;
        return scene->mRootNode->FindNode(name.c_str());
    }

    bool SceneAnalysis::isBoneNode(const aiNode* node) const
    {
        return neededBoneNodes.count(node) > 0;
    }

    bool SceneAnalysis::isAnimatedNode(const aiNode* node) const
    {
        return animatedNodes.count(node) > 0;
    }

    bool SceneAnalysis::hasUnskinnedMeshes(const aiNode* node) const
    {
        if(!node || !scene)
            return false;
        for(unsigned int i = 0; i < node->mNumMeshes; ++i)
        {
            const unsigned int meshIdx = node->mMeshes[i];
            if(meshIdx < scene->mNumMeshes && scene->mMeshes[meshIdx] && !scene->mMeshes[meshIdx]->HasBones())
                return true;
        }
        return false;
    }

    std::vector<unsigned int> SceneAnalysis::getUnskinnedMeshIndices(const aiNode* node) const
    {
        std::vector<unsigned int> indices;
        if(!node || !scene)
            return indices;
        for(unsigned int i = 0; i < node->mNumMeshes; ++i)
        {
            const unsigned int meshIdx = node->mMeshes[i];
            if(meshIdx < scene->mNumMeshes && scene->mMeshes[meshIdx] && !scene->mMeshes[meshIdx]->HasBones())
                indices.push_back(meshIdx);
        }
        return indices;
    }
} // namespace Ogre_Assimp
