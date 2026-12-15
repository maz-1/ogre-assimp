#include "Ogre_Assimp_skeletonImporter.hpp"
#include "Ogre_Assimp_common.hpp"
#include "Ogre_Assimp_scopeExit.hpp"

#include <Animation/OgreSkeletonManager.h>
#include <OgreAnimation.h>
#include <OgreAnimationTrack.h>
#include <OgreException.h>
#include <OgreKeyFrame.h>
#include <OgreOldBone.h>
#include <OgreOldSkeletonManager.h>
#include <OgreResourceGroupManager.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <sstream>

namespace Ogre_Assimp
{
    std::atomic<size_t> skeletonImporter::mNextId{ 1 };

    namespace
    {
        Ogre::Vector3 interpolateVectorKey(const aiVectorKey* keys,
                                           unsigned int numKeys,
                                           double time,
                                           const Ogre::Vector3& fallback)
        {
            if(!keys || numKeys == 0)
                return fallback;
            if(numKeys == 1 || time <= keys[0].mTime)
                return Ogre::Vector3(keys[0].mValue.x, keys[0].mValue.y, keys[0].mValue.z);
            if(time >= keys[numKeys - 1].mTime)
            {
                const auto& v = keys[numKeys - 1].mValue;
                return Ogre::Vector3(v.x, v.y, v.z);
            }

            // Binary search for the first keyframe with mTime > time
            const aiVectorKey* upper = std::upper_bound(
                keys, keys + numKeys, time,
                [](double t, const aiVectorKey& k) { return t < k.mTime; });
            const size_t idx1 = static_cast<size_t>(upper - keys);
            const size_t idx0 = (idx1 > 0) ? (idx1 - 1) : 0;

            const double dt = keys[idx1].mTime - keys[idx0].mTime;
            if(dt <= 1e-12)
            {
                const auto& v = keys[idx0].mValue;
                return Ogre::Vector3(v.x, v.y, v.z);
            }

            const float alpha = static_cast<float>((time - keys[idx0].mTime) / dt);
            const Ogre::Vector3 v0(keys[idx0].mValue.x, keys[idx0].mValue.y, keys[idx0].mValue.z);
            const Ogre::Vector3 v1(keys[idx1].mValue.x, keys[idx1].mValue.y, keys[idx1].mValue.z);
            return v0 + (v1 - v0) * alpha;
        }

        Ogre::Quaternion interpolateQuatKey(const aiQuatKey* keys,
                                            unsigned int numKeys,
                                            double time,
                                            const Ogre::Quaternion& fallback)
        {
            if(!keys || numKeys == 0)
                return fallback;

            auto toOgreQuat = [](const aiQuaternion& q) {
                Ogre::Quaternion out(q.w, q.x, q.y, q.z);
                if(out.Norm() > 1e-12f)
                    out.normalise();
                else
                    out = Ogre::Quaternion::IDENTITY;
                return out;
            };

            if(numKeys == 1 || time <= keys[0].mTime)
                return toOgreQuat(keys[0].mValue);
            if(time >= keys[numKeys - 1].mTime)
                return toOgreQuat(keys[numKeys - 1].mValue);

            const aiQuatKey* upper = std::upper_bound(
                keys, keys + numKeys, time,
                [](double t, const aiQuatKey& k) { return t < k.mTime; });
            const size_t idx1 = static_cast<size_t>(upper - keys);
            const size_t idx0 = (idx1 > 0) ? (idx1 - 1) : 0;

            const double dt = keys[idx1].mTime - keys[idx0].mTime;
            if(dt <= 1e-12)
                return toOgreQuat(keys[idx0].mValue);

            const float alpha = static_cast<float>((time - keys[idx0].mTime) / dt);
            const Ogre::Quaternion q0 = toOgreQuat(keys[idx0].mValue);
            const Ogre::Quaternion q1 = toOgreQuat(keys[idx1].mValue);
            return Ogre::Quaternion::nlerp(alpha, q0, q1, true);
        }

        bool vecApproxEqual(const Ogre::Vector3& a, const Ogre::Vector3& b, float eps = 1e-5f)
        {
            return std::abs(a.x - b.x) <= eps &&
                   std::abs(a.y - b.y) <= eps &&
                   std::abs(a.z - b.z) <= eps;
        }

        bool quatApproxEqual(const Ogre::Quaternion& a, const Ogre::Quaternion& b, float eps = 1e-5f)
        {
            const float d = std::abs(a.Dot(b));
            return (1.0f - d) <= eps;
        }

        bool matrixHasInverse(const Ogre::Matrix4& mat)
        {
            Ogre::Matrix3 m3;
            mat.extract3x3Matrix(m3);
            return std::abs(m3.Determinant()) > 1e-12f;
        }
    } // namespace

    skeletonImporter::skeletonImporter()
        : mId(mNextId.fetch_add(1))
    {
    }

    std::string skeletonImporter::makeUniqueSkeletonName(const std::string& baseName) const
    {
        auto& oldMgr = Ogre::v1::OldSkeletonManager::getSingleton();
        std::string candidate = baseName;
        unsigned int suffix = 1;
        while(oldMgr.resourceExists(candidate))
        {
            candidate = baseName + "_dup" + std::to_string(suffix++);
        }
        return candidate;
    }

    std::string skeletonImporter::makeUniqueBoneName(
        const aiNode* node,
        std::unordered_set<std::string>& usedNames) const
    {
        std::string base = (node && node->mName.length > 0) ? std::string(node->mName.C_Str()) : "Bone";
        std::string candidate = base;
        unsigned int suffix = 1;
        while(usedNames.find(candidate) != usedNames.end())
        {
            candidate = base + "_dup" + std::to_string(suffix++);
        }
        usedNames.insert(candidate);
        return candidate;
    }

    void skeletonImporter::loadSkeleton(const SceneAnalysis& analysis)
    {
        mSkeleton.reset();
        mBoneByNode.clear();
        mBoneByOriginalName.clear();

        if(!analysis.hasSkeleton())
            return;

        if(analysis.neededBoneNodes.size() > OGRE_MAX_NUM_BONES)
        {
            OgreLogWarn("Scene requires " + std::to_string(analysis.neededBoneNodes.size()) +
                        " bones which exceeds OGRE_MAX_NUM_BONES (" +
                        std::to_string(OGRE_MAX_NUM_BONES) +
                        "); extra bones will be ignored.");
        }

        const std::string prefix = mSourceName.empty() ? "AssimpModel" : sanitizeName(mSourceName);
        const std::string skelName = makeUniqueSkeletonName(
            "Assimp_skel_" + std::to_string(mId) + "_" + prefix);

        mSkeleton = Ogre::v1::OldSkeletonManager::getSingleton().create(
            skelName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, true);
        if(mSkeleton.isNull())
        {
            OgreLogError("Failed to create v1::Skeleton '" + skelName + "'");
            return;
        }
        mCreatedSkeletonNames.push_back(skelName);

        createBones(analysis);
        mSkeleton->setBindingPose();
        parseAnimations(analysis);
    }

    void skeletonImporter::createBones(const SceneAnalysis& analysis)
    {
        std::unordered_set<std::string> usedBoneNames;
        const bool quiet = (mOptions.params & AssimpLoaderOptions::LP_QUIET_MODE) != 0;

        // Create bones in pre-order (allNodes) for deterministic handle assignment
        for(const aiNode* node : analysis.allNodes)
        {
            if(!analysis.isBoneNode(node))
                continue;
            if(mSkeleton->getNumBones() >= OGRE_MAX_NUM_BONES)
                break;

            const std::string boneName = makeUniqueBoneName(node, usedBoneNames);
            Ogre::v1::OldBone* bone = mSkeleton->createBone(boneName);

            const aiNode* parentNode = analysis.findSkeletonParent(node);
            Ogre::Matrix4 ancestorBindWorld = Ogre::Matrix4::IDENTITY;
            if(parentNode)
                ancestorBindWorld = analysis.getBoneBindWorld(parentNode);

            const Ogre::Matrix4 bindWorld = analysis.getBoneBindWorld(node);
            Ogre::Matrix4 localBind;
            if(matrixHasInverse(ancestorBindWorld))
                localBind = ancestorBindWorld.inverse() * bindWorld;
            else
                localBind = toOgreMatrix4(node->mTransformation);

            Ogre::Vector3 pos, scale;
            Ogre::Quaternion orient;
            safeDecompose(localBind, pos, scale, orient);

            bone->setPosition(pos);
            bone->setOrientation(orient);
            bone->setScale(scale);

            mBoneByNode.emplace(node, bone);
            if(node->mName.length > 0)
                mBoneByOriginalName.emplace(node->mName.C_Str(), bone);

            if(!quiet)
            {
                std::ostringstream ss;
                ss << "Created Bone #" << bone->getHandle() << " '" << boneName << "'";
                OgreLogInfo(ss.str(), false);
            }
        }

        // Link bone hierarchy
        for(const aiNode* node : analysis.allNodes)
        {
            auto it = mBoneByNode.find(node);
            if(it == mBoneByNode.end())
                continue;

            const aiNode* parentNode = analysis.findSkeletonParent(node);
            if(!parentNode)
                continue;

            auto parentIt = mBoneByNode.find(parentNode);
            if(parentIt != mBoneByNode.end() && parentIt->second != it->second)
            {
                parentIt->second->addChild(it->second);
            }
        }
    }

    void skeletonImporter::parseAnimations(const SceneAnalysis& analysis)
    {
        if(!analysis.scene || analysis.scene->mNumAnimations == 0)
            return;

        std::unordered_set<std::string> usedAnimNames;
        for(unsigned int i = 0; i < analysis.scene->mNumAnimations; ++i)
        {
            const aiAnimation* anim = analysis.scene->mAnimations[i];
            if(anim)
                parseAnimation(analysis, anim, i, usedAnimNames);
        }

        mSkeleton->optimiseAllAnimations();
    }

    void skeletonImporter::parseAnimation(
        const SceneAnalysis& analysis,
        const aiAnimation* anim,
        unsigned int animIndex,
        std::unordered_set<std::string>& usedAnimNames)
    {
        std::string animName;
        if(!mOptions.customAnimationName.empty())
        {
            animName = (animIndex == 0)
                           ? mOptions.customAnimationName
                           : (mOptions.customAnimationName + "_" + std::to_string(animIndex));
        }
        else if(anim->mName.length > 0)
        {
            animName = anim->mName.C_Str();
        }
        else
        {
            animName = "Animation_" + std::to_string(animIndex);
        }

        std::string uniqueAnimName = animName;
        unsigned int dupSuffix = 1;
        while(usedAnimNames.find(uniqueAnimName) != usedAnimNames.end())
        {
            uniqueAnimName = animName + "_" + std::to_string(dupSuffix++);
        }
        usedAnimNames.insert(uniqueAnimName);

        const double baseTps = (anim->mTicksPerSecond > 0.0) ? anim->mTicksPerSecond : 25.0;
        const double speedMod = (mOptions.animationSpeedModifier > 0.0f)
                                    ? static_cast<double>(mOptions.animationSpeedModifier)
                                    : 1.0;
        const double effectiveTps = baseTps * speedMod;

        double maxTick = (anim->mDuration > 0.0) ? anim->mDuration : 0.0;
        for(unsigned int c = 0; c < anim->mNumChannels; ++c)
        {
            const aiNodeAnim* ch = anim->mChannels[c];
            if(!ch)
                continue;
            if(ch->mNumPositionKeys > 0)
                maxTick = std::max(maxTick, ch->mPositionKeys[ch->mNumPositionKeys - 1].mTime);
            if(ch->mNumRotationKeys > 0)
                maxTick = std::max(maxTick, ch->mRotationKeys[ch->mNumRotationKeys - 1].mTime);
            if(ch->mNumScalingKeys > 0)
                maxTick = std::max(maxTick, ch->mScalingKeys[ch->mNumScalingKeys - 1].mTime);
        }

        const Ogre::Real initialDurationSec = static_cast<Ogre::Real>(maxTick / effectiveTps);
        Ogre::v1::Animation* ogreAnim = mSkeleton->createAnimation(uniqueAnimName, initialDurationSec);
        ogreAnim->setInterpolationMode(Ogre::v1::Animation::IM_LINEAR);

        const bool cutTrailingStatic =
            (mOptions.params & AssimpLoaderOptions::LP_CUT_ANIMATION_WHERE_NO_FURTHER_CHANGE) != 0;
        Ogre::Real maxActiveTimeSec = 0.0f;
        bool hasAnyTrack = false;

        for(unsigned int c = 0; c < anim->mNumChannels; ++c)
        {
            const aiNodeAnim* ch = anim->mChannels[c];
            if(!ch)
                continue;

            const aiNode* targetNode = analysis.findNodeByName(ch->mNodeName.C_Str());
            Ogre::v1::OldBone* bone = targetNode ? findOgreBone(targetNode) : nullptr;
            if(!bone)
            {
                auto itByName = mBoneByOriginalName.find(ch->mNodeName.C_Str());
                if(itByName != mBoneByOriginalName.end())
                    bone = itByName->second;
            }
            if(!bone)
                continue;

            // Gather merged sorted keyframe timestamps (avoiding near-duplicate sub-nanosecond entries)
            std::vector<double> rawTimes;
            rawTimes.reserve(ch->mNumPositionKeys + ch->mNumRotationKeys + ch->mNumScalingKeys);
            for(unsigned int k = 0; k < ch->mNumPositionKeys; ++k)
                rawTimes.push_back(ch->mPositionKeys[k].mTime);
            for(unsigned int k = 0; k < ch->mNumRotationKeys; ++k)
                rawTimes.push_back(ch->mRotationKeys[k].mTime);
            for(unsigned int k = 0; k < ch->mNumScalingKeys; ++k)
                rawTimes.push_back(ch->mScalingKeys[k].mTime);

            if(rawTimes.empty())
                continue;

            std::sort(rawTimes.begin(), rawTimes.end());
            std::vector<double> mergedTicks;
            mergedTicks.reserve(rawTimes.size());
            for(double t : rawTimes)
            {
                if(mergedTicks.empty() || std::abs(t - mergedTicks.back()) > 1e-6)
                    mergedTicks.push_back(t);
            }

            // Fallback rest TRS in Assimp parent space for missing key arrays
            Ogre::Vector3 restPos = Ogre::Vector3::ZERO;
            Ogre::Vector3 restScale = Ogre::Vector3::UNIT_SCALE;
            Ogre::Quaternion restRot = Ogre::Quaternion::IDENTITY;
            if(targetNode)
                safeDecompose(toOgreMatrix4(targetNode->mTransformation), restPos, restScale, restRot);

            // Account for static intermediate transforms if skeletonParent != targetNode->mParent
            const aiNode* skParent = targetNode ? analysis.findSkeletonParent(targetNode) : nullptr;
            const aiNode* assimpParent = targetNode ? targetNode->mParent : nullptr;
            const bool needIntermediateTransform = (targetNode != nullptr) && (skParent != assimpParent);
            Ogre::Matrix4 intermediateTransform = Ogre::Matrix4::IDENTITY;
            if(needIntermediateTransform)
            {
                const Ogre::Matrix4 skParentWorld =
                    skParent ? analysis.getNodeWorldTransform(skParent) : Ogre::Matrix4::IDENTITY;
                const Ogre::Matrix4 assimpParentWorld =
                    assimpParent ? analysis.getNodeWorldTransform(assimpParent) : Ogre::Matrix4::IDENTITY;
                if(matrixHasInverse(skParentWorld))
                    intermediateTransform = skParentWorld.inverse() * assimpParentWorld;
                else
                    intermediateTransform = assimpParentWorld;
            }

            struct DeltaKey
            {
                Ogre::Real timeSec = 0.0f;
                Ogre::Vector3 trans = Ogre::Vector3::ZERO;
                Ogre::Quaternion rot = Ogre::Quaternion::IDENTITY;
                Ogre::Vector3 scale = Ogre::Vector3::UNIT_SCALE;
            };

            std::vector<DeltaKey> deltaKeys;
            deltaKeys.reserve(mergedTicks.size());

            const Ogre::Vector3 boneInitPos = bone->getPosition();
            const Ogre::Quaternion boneInitOrientInv = bone->getOrientation().Inverse();
            const Ogre::Vector3 boneInitScale = bone->getScale();
            Ogre::Quaternion prevDeltaRot = Ogre::Quaternion::IDENTITY;
            bool hasPrevRot = false;

            for(double tick : mergedTicks)
            {
                const double clampedTick = std::max(0.0, tick);
                Ogre::Vector3 targetPos = interpolateVectorKey(
                    ch->mPositionKeys, ch->mNumPositionKeys, clampedTick, restPos);
                Ogre::Quaternion targetRot = interpolateQuatKey(
                    ch->mRotationKeys, ch->mNumRotationKeys, clampedTick, restRot);
                Ogre::Vector3 targetScale = interpolateVectorKey(
                    ch->mScalingKeys, ch->mNumScalingKeys, clampedTick, restScale);

                if(needIntermediateTransform)
                {
                    Ogre::Matrix4 localMat;
                    localMat.makeTransform(targetPos, targetScale, targetRot);
                    safeDecompose(intermediateTransform * localMat, targetPos, targetScale, targetRot);
                }

                DeltaKey dk;
                dk.timeSec = static_cast<Ogre::Real>(clampedTick / effectiveTps);
                dk.trans = targetPos - boneInitPos;
                dk.rot = boneInitOrientInv * targetRot;
                dk.rot.normalise();
                if(hasPrevRot && prevDeltaRot.Dot(dk.rot) < 0.0f)
                    dk.rot = -dk.rot;
                prevDeltaRot = dk.rot;
                hasPrevRot = true;
                dk.scale = componentwiseDivide(targetScale, boneInitScale);

                deltaKeys.push_back(dk);
            }

            if(cutTrailingStatic && deltaKeys.size() > 1)
            {
                size_t keepCount = deltaKeys.size();
                const DeltaKey& tail = deltaKeys.back();
                while(keepCount > 1)
                {
                    const DeltaKey& prev = deltaKeys[keepCount - 2];
                    if(vecApproxEqual(prev.trans, tail.trans) &&
                       quatApproxEqual(prev.rot, tail.rot) &&
                       vecApproxEqual(prev.scale, tail.scale))
                    {
                        --keepCount;
                    }
                    else
                    {
                        break;
                    }
                }
                deltaKeys.resize(keepCount);
            }

            Ogre::v1::OldNodeAnimationTrack* track = ogreAnim->createOldNodeTrack(bone->getHandle(), bone);
            for(const DeltaKey& dk : deltaKeys)
            {
                Ogre::v1::TransformKeyFrame* kf = track->createNodeKeyFrame(dk.timeSec);
                kf->setTranslate(dk.trans);
                kf->setRotation(dk.rot);
                kf->setScale(dk.scale);
                maxActiveTimeSec = std::max(maxActiveTimeSec, dk.timeSec);
            }
            hasAnyTrack = true;
        }

        if(cutTrailingStatic && hasAnyTrack)
        {
            ogreAnim->setLength(maxActiveTimeSec);
        }

        OgreLogInfo("Loaded animation '" + uniqueAnimName + "' (length=" +
                        std::to_string(ogreAnim->getLength()) + "s)",
                    (mOptions.params & AssimpLoaderOptions::LP_QUIET_MODE) != 0);
    }

    bool skeletonImporter::notifyMeshSkeleton(Ogre::MeshPtr& mesh) const
    {
        if(mesh.isNull() || mSkeleton.isNull())
            return false;

        Ogre::v1::SkeletonPtr skelCopy = mSkeleton;
        mesh->_notifySkeleton(skelCopy);
        return true;
    }

    bool skeletonImporter::findBoneHandle(const aiNode* node, unsigned short& outHandle) const
    {
        auto it = mBoneByNode.find(node);
        if(it == mBoneByNode.end() || !it->second)
            return false;
        outHandle = it->second->getHandle();
        return true;
    }

    bool skeletonImporter::findBoneHandleByName(const std::string& boneName, unsigned short& outHandle) const
    {
        auto it = mBoneByOriginalName.find(boneName);
        if(it != mBoneByOriginalName.end() && it->second)
        {
            outHandle = it->second->getHandle();
            return true;
        }
        if(!mSkeleton.isNull() && mSkeleton->hasBone(boneName))
        {
            outHandle = mSkeleton->getBone(boneName)->getHandle();
            return true;
        }
        return false;
    }

    Ogre::v1::OldBone* skeletonImporter::findOgreBone(const aiNode* node) const
    {
        auto it = mBoneByNode.find(node);
        if(it != mBoneByNode.end())
            return it->second;
        return nullptr;
    }

    void skeletonImporter::releaseCreatedSkeletonsSince(size_t keepCount)
    {
        if(keepCount == 0)
        {
            mSkeleton.reset();
            mBoneByNode.clear();
            mBoneByOriginalName.clear();
        }

        if(keepCount >= mCreatedSkeletonNames.size())
            return;

        auto* v2SkelMgr = Ogre::SkeletonManager::getSingletonPtr();
        auto* v1SkelMgr = Ogre::v1::OldSkeletonManager::getSingletonPtr();

        for(size_t i = mCreatedSkeletonNames.size(); i > keepCount; --i)
        {
            const std::string& name = mCreatedSkeletonNames[i - 1];
            if(v2SkelMgr)
            {
                try
                {
                    v2SkelMgr->remove(Ogre::IdString(name));
                }
                catch(const Ogre::Exception&)
                {
                }
            }
            if(v1SkelMgr && v1SkelMgr->resourceExists(name))
            {
                v1SkelMgr->remove(name);
            }
        }

        mCreatedSkeletonNames.resize(keepCount);
    }

    void skeletonImporter::releaseSkeletons()
    {
        releaseCreatedSkeletonsSince(0);
    }
} // namespace Ogre_Assimp
