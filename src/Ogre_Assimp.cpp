#include "Ogre_Assimp.hpp"
#include "Ogre_Assimp_common.hpp"
#include "Ogre_Assimp_materialLoader.hpp"
#include "Ogre_Assimp_modelConverter.hpp"
#include "Ogre_Assimp_sceneAnalysis.hpp"
#include "Ogre_Assimp_skeletonImporter.hpp"
#include "Ogre_Assimp_textureImporter.hpp"

#include <Animation/OgreBone.h>
#include <Animation/OgreSkeletonInstance.h>
#include <Animation/OgreTagPoint2.h>
#include <OgreDataStream.h>
#include <OgreItem.h>
#include <OgreOldBone.h>
#include <OgreResourceGroupManager.h>
#include <OgreRoot.h>
#include <OgreSceneManager.h>
#include <OgreSceneNode.h>
#include <OgreSubItem.h>

#include <assimp/DefaultLogger.hpp>
#include <assimp/IOStream.hpp>
#include <assimp/IOSystem.hpp>
#include <assimp/Importer.hpp>
#include <assimp/LogStream.hpp>
#include <assimp/config.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <assimp/version.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include "Ogre_Assimp_scopeExit.hpp"
#include <atomic>
#include <mutex>
#include <sstream>
#include <unordered_set>
#include <vector>

namespace Ogre_Assimp
{
    namespace
    {
        std::mutex gLoggerMutex;
        size_t gLoaderInstanceCount = 0;
        std::atomic<bool> gQuietAssimpInfo{ false };

        class AssimpOgreLogStream final : public Assimp::LogStream
        {
        public:
            enum class Level
            {
                Info,
                Warn,
                Error
            };

            explicit AssimpOgreLogStream(Level lvl)
                : mLevel(lvl)
            {
            }

            void write(const char* message) override
            {
                if(!message)
                    return;
                std::string msg(message);
                while(!msg.empty() && (msg.back() == '\n' || msg.back() == '\r'))
                    msg.pop_back();
                if(msg.empty())
                    return;

                switch(mLevel)
                {
                case Level::Info:
                    OgreLogInfo("[Assimp] " + msg, gQuietAssimpInfo.load(std::memory_order_relaxed));
                    break;
                case Level::Warn:
                    OgreLogWarn("[Assimp] " + msg);
                    break;
                case Level::Error:
                    OgreLogError("[Assimp] " + msg);
                    break;
                }
            }

        private:
            Level mLevel;
        };

        AssimpOgreLogStream* gInfoStream = nullptr;
        AssimpOgreLogStream* gWarnStream = nullptr;
        AssimpOgreLogStream* gErrStream = nullptr;

        void acquireAssimpLogger()
        {
            std::lock_guard<std::mutex> lock(gLoggerMutex);
            if(gLoaderInstanceCount == 0)
            {
                if(Assimp::DefaultLogger::isNullLogger())
                {
                    Assimp::DefaultLogger::create("", Assimp::Logger::NORMAL);
                }
                if(!gInfoStream)
                {
                    gInfoStream = new AssimpOgreLogStream(AssimpOgreLogStream::Level::Info);
                    Assimp::DefaultLogger::get()->attachStream(gInfoStream, Assimp::Logger::Info);
                }
                if(!gWarnStream)
                {
                    gWarnStream = new AssimpOgreLogStream(AssimpOgreLogStream::Level::Warn);
                    Assimp::DefaultLogger::get()->attachStream(gWarnStream, Assimp::Logger::Warn);
                }
                if(!gErrStream)
                {
                    gErrStream = new AssimpOgreLogStream(AssimpOgreLogStream::Level::Error);
                    Assimp::DefaultLogger::get()->attachStream(gErrStream, Assimp::Logger::Err);
                }
            }
            ++gLoaderInstanceCount;
        }

        void releaseAssimpLogger()
        {
            std::lock_guard<std::mutex> lock(gLoggerMutex);
            if(gLoaderInstanceCount == 0)
                return;
            --gLoaderInstanceCount;
            if(gLoaderInstanceCount == 0)
            {
                auto* logger = Assimp::DefaultLogger::get();
                if(logger && !Assimp::DefaultLogger::isNullLogger())
                {
                    if(gInfoStream)
                        logger->detachStream(gInfoStream, Assimp::Logger::Info);
                    if(gWarnStream)
                        logger->detachStream(gWarnStream, Assimp::Logger::Warn);
                    if(gErrStream)
                        logger->detachStream(gErrStream, Assimp::Logger::Err);
                }
                delete gInfoStream;
                delete gWarnStream;
                delete gErrStream;
                gInfoStream = nullptr;
                gWarnStream = nullptr;
                gErrStream = nullptr;
                Assimp::DefaultLogger::kill();
            }
        }

        std::string normalizePath(const std::string& p)
        {
            std::string out = p;
            std::replace(out.begin(), out.end(), '\\', '/');
            while(out.size() >= 2 && out[0] == '.' && out[1] == '/')
                out.erase(0, 2);
            return out;
        }

        std::string extractDirectory(const std::string& path)
        {
            const std::string norm = normalizePath(path);
            const size_t pos = norm.find_last_of('/');
            if(pos == std::string::npos)
                return std::string();
            return norm.substr(0, pos);
        }

        std::string extractBasename(const std::string& path)
        {
            const std::string norm = normalizePath(path);
            const size_t pos = norm.find_last_of('/');
            if(pos == std::string::npos)
                return norm;
            return norm.substr(pos + 1);
        }

        std::string joinSubDir(const std::string& subDir, const std::string& rel)
        {
            if(subDir.empty())
                return rel;
            if(subDir.back() == '/')
                return subDir + rel;
            return subDir + "/" + rel;
        }

        class OgreIOStream final : public Assimp::IOStream
        {
        public:
            explicit OgreIOStream(std::vector<std::uint8_t>&& bytes)
                : mData(std::move(bytes))
            {
            }

            size_t Read(void* pvBuffer, size_t pSize, size_t pCount) override
            {
                if(!pvBuffer || pSize == 0 || pCount == 0 || mPos >= mData.size())
                    return 0;

                const size_t remainingBytes = mData.size() - mPos;
                const size_t maxItems = remainingBytes / pSize;
                const size_t itemsToRead = std::min(pCount, maxItems);
                if(itemsToRead == 0)
                    return 0;

                const size_t bytesToRead = itemsToRead * pSize;
                std::memcpy(pvBuffer, mData.data() + mPos, bytesToRead);
                mPos += bytesToRead;
                return itemsToRead;
            }

            size_t Write(const void* /*pvBuffer*/, size_t /*pSize*/, size_t /*pCount*/) override
            {
                return 0;
            }

            aiReturn Seek(size_t pOffset, aiOrigin pOrigin) override
            {
                const std::ptrdiff_t signedOffset = static_cast<std::ptrdiff_t>(pOffset);
                std::ptrdiff_t newPos = 0;

                switch(pOrigin)
                {
                case aiOrigin_SET:
                    newPos = static_cast<std::ptrdiff_t>(pOffset);
                    break;
                case aiOrigin_CUR:
                    newPos = static_cast<std::ptrdiff_t>(mPos) + signedOffset;
                    break;
                case aiOrigin_END:
                    newPos = static_cast<std::ptrdiff_t>(mData.size()) + signedOffset;
                    break;
                default:
                    return aiReturn_FAILURE;
                }

                if(newPos < 0 || static_cast<size_t>(newPos) > mData.size())
                    return aiReturn_FAILURE;

                mPos = static_cast<size_t>(newPos);
                return aiReturn_SUCCESS;
            }

            size_t Tell() const override { return mPos; }
            size_t FileSize() const override { return mData.size(); }
            void Flush() override {}

        private:
            std::vector<std::uint8_t> mData;
            size_t mPos = 0;
        };

        class OgreIOSystem final : public Assimp::IOSystem
        {
        public:
            OgreIOSystem(const std::string& resourceGroup, const std::string& modelSubDir)
                : mResourceGroup(resourceGroup.empty()
                                     ? Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME
                                     : resourceGroup)
                , mModelSubDir(normalizePath(modelSubDir))
            {
            }

            bool Exists(const char* pFile) const override
            {
                if(!pFile || !*pFile)
                    return false;
                auto* rgm = Ogre::ResourceGroupManager::getSingletonPtr();
                if(!rgm)
                    return false;

                for(const auto& candidate : buildCandidates(pFile))
                {
                    if(rgm->resourceExistsInAnyGroup(candidate))
                        return true;
                }
                return false;
            }

            char getOsSeparator() const override { return '/'; }

            Assimp::IOStream* Open(const char* pFile, const char* pMode) override
            {
                if(!pFile || !*pFile)
                    return nullptr;
                if(pMode && std::strchr(pMode, 'w') != nullptr)
                    return nullptr;

                auto* rgm = Ogre::ResourceGroupManager::getSingletonPtr();
                if(!rgm)
                    return nullptr;

                for(const auto& candidate : buildCandidates(pFile))
                {
                    Ogre::DataStreamPtr stream;
                    try
                    {
                        if(mResourceGroup == Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME)
                        {
                            if(!rgm->resourceExistsInAnyGroup(candidate))
                                continue;
                            stream = rgm->openResource(candidate, mResourceGroup);
                        }
                        else
                        {
                            if(rgm->resourceExists(mResourceGroup, candidate))
                            {
                                stream = rgm->openResource(candidate, mResourceGroup, false);
                            }
                            else if(rgm->resourceExistsInAnyGroup(candidate))
                            {
                                stream = rgm->openResource(
                                    candidate, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
                            }
                            else
                            {
                                continue;
                            }
                        }
                    }
                    catch(const Ogre::Exception&)
                    {
                        stream.reset();
                    }

                    if(!stream.isNull())
                    {
                        const size_t streamSize = stream->size();
                        std::vector<std::uint8_t> bytes(streamSize);
                        if(streamSize > 0)
                        {
                            const size_t readBytes = stream->read(bytes.data(), streamSize);
                            bytes.resize(readBytes);
                        }
                        stream->close();
                        return new OgreIOStream(std::move(bytes));
                    }
                }
                return nullptr;
            }

            void Close(Assimp::IOStream* pFile) override { delete pFile; }

        private:
            std::vector<std::string> buildCandidates(const char* raw) const
            {
                std::vector<std::string> out;
                const std::string clean = normalizePath(raw);
                if(!mModelSubDir.empty())
                {
                    if(clean.rfind(mModelSubDir + "/", 0) != 0)
                        out.push_back(joinSubDir(mModelSubDir, clean));
                }
                out.push_back(clean);
                const std::string base = extractBasename(clean);
                if(!base.empty() && base != clean)
                    out.push_back(base);
                return out;
            }

            std::string mResourceGroup;
            std::string mModelSubDir;
        };

        unsigned int buildPostProcessFlags(const AssimpLoaderOptions& options)
        {
            if(options.overridePostProcessSteps)
                return options.postProcessSteps;

            return static_cast<unsigned int>(
                       aiProcessPreset_TargetRealtime_Quality |
                       aiProcess_TransformUVCoords |
                       aiProcess_FlipUVs) |
                   options.postProcessSteps;
        }

        std::shared_ptr<loaderAdapter> manageAdapter(loaderAdapter&& adapter)
        {
            return std::shared_ptr<loaderAdapter>(
                new loaderAdapter(std::move(adapter)),
                [](loaderAdapter* value) noexcept {
                    try
                    {
                        value->releaseResources();
                    }
                    catch(const std::exception& error)
                    {
                        std::fprintf(stderr, "Ogre_Assimp resource release failed: %s\n", error.what());
                    }
                    catch(...)
                    {
                        std::fputs("Ogre_Assimp resource release failed\n", stderr);
                    }
                    delete value;
                });
        }
    } // namespace

    struct loaderAdapter::impl
    {
        struct Checkpoint
        {
            size_t meshes = 0;
            size_t skeletons = 0;
            size_t datablocks = 0;
            size_t leases = 0;
            size_t createdTextures = 0;
        };

        impl()
            : matLoader(textureImp, false)
            , modelConv(matLoader, false)
        {
        }

        void configureContext(const std::string& sourceName,
                              const std::string& baseDir,
                              const std::string& resourceGroup,
                              const std::string& modelSubDir,
                              const AssimpLoaderOptions& opts)
        {
            options = opts;
            const bool quiet = (opts.params & AssimpLoaderOptions::LP_QUIET_MODE) != 0;

            textureImp.setSourceContext(scene, baseDir, resourceGroup, modelSubDir);
            matLoader.setQuietMode(quiet);
            matLoader.setSourceName(sourceName);
            skelImp.setOptions(opts);
            skelImp.setSourceName(sourceName);
            modelConv.setQuietMode(quiet);
            modelConv.setSourceName(sourceName);
        }

        void ensureMaterialsLoaded() const
        {
            if(resourcesReleased)
                throw InitError("Assimp adapter resources have been released", "ensureMaterialsLoaded");
            if(!valid || !scene || materialsLoaded)
                return;

            matLoader.loadMaterials(scene);
            materialsLoaded = true;
        }

        void ensureSkeletonLoaded() const
        {
            if(resourcesReleased)
                throw InitError("Assimp adapter resources have been released", "ensureSkeletonLoaded");
            if(!valid || !scene || skeletonLoaded)
                return;

            if(analysis.hasSkeleton())
                skelImp.loadSkeleton(analysis);
            skeletonLoaded = true;
        }

        void ensureMeshesLoaded() const
        {
            if(resourcesReleased)
                throw InitError("Assimp adapter resources have been released", "ensureMeshesLoaded");
            if(!valid || !scene || meshesLoaded)
                return;

            ensureMaterialsLoaded();
            ensureSkeletonLoaded();

            if(analysis.hasSkeleton() && !analysis.skinnedMeshes.empty())
            {
                skinnedMesh = modelConv.getSkinnedOgreMesh(
                    scene, analysis.skinnedMeshes, analysis, skelImp);
            }

            for(const aiNode* node : analysis.allNodes)
            {
                if(analysis.hasUnskinnedMeshes(node))
                {
                    const auto meshIndices = analysis.getUnskinnedMeshIndices(node);
                    modelConv.getStaticOgreMesh(scene, meshIndices);
                }
            }

            meshesLoaded = true;
        }

        Checkpoint checkpoint() const
        {
            Checkpoint cp;
            cp.meshes = modelConv.getCreatedMeshCount();
            cp.skeletons = skelImp.getCreatedSkeletonCount();
            cp.datablocks = matLoader.getCreatedDatablockCount();
            cp.leases = textureImp.getLeaseCount();
            cp.createdTextures = textureImp.getCreatedTextureCount();
            return cp;
        }

        void rollbackSince(const Checkpoint& cp)
        {
            modelConv.releaseCreatedMeshesSince(cp.meshes);
            if(modelConv.getCreatedMeshCount() == 0)
            {
                meshesLoaded = false;
                skinnedMesh.reset();
            }

            skelImp.releaseCreatedSkeletonsSince(cp.skeletons);
            if(skelImp.getCreatedSkeletonCount() == 0)
                skeletonLoaded = false;

            matLoader.releaseCreatedDatablocksSince(cp.datablocks);
            if(matLoader.getCreatedDatablockCount() == 0)
                materialsLoaded = false;

            textureImp.releaseTexturesSince(cp.leases, cp.createdTextures);
        }

        void applySubMeshDatablocks(Ogre::Item* item, const Ogre::Mesh* mesh) const
        {
            if(!item || !mesh)
                return;
            const auto* bindings = modelConv.getSubMeshBindings(mesh);
            if(!bindings)
                return;

            const size_t count = std::min(bindings->size(), item->getNumSubItems());
            for(size_t i = 0; i < count; ++i)
            {
                const SubMeshMaterialBinding& binding = (*bindings)[i];
                Ogre::HlmsDatablock* db = const_cast<materialLoader&>(matLoader).getDatablockForMesh(
                    binding.materialIndex, binding.supportsNormalMap, binding.availableUvChannels);
                if(db && item->getSubItem(i)->getDatablock() != db)
                    item->getSubItem(i)->setDatablock(db);
            }
        }

        Ogre::Item* attachStaticMeshIndices(Ogre::SceneNode* targetNode,
                                            Ogre::SceneManager* smgr,
                                            const std::vector<unsigned int>& meshIndices) const
        {
            if(!targetNode || !smgr || meshIndices.empty())
                return nullptr;

            Ogre::MeshPtr mesh = const_cast<modelConverter&>(modelConv).getStaticOgreMesh(scene, meshIndices);
            if(mesh.isNull())
                return nullptr;

            Ogre::Item* item = smgr->createItem(mesh);
            if(activeScene)
                activeScene->items.push_back(item);
            applySubMeshDatablocks(item, mesh.get());
            targetNode->attachObject(item);
            return item;
        }

        void setNodeLocalTransform(Ogre::SceneNode* ogreNode, const aiNode* srcNode) const
        {
            if(!ogreNode || !srcNode)
                return;

            Ogre::Vector3 pos, scale;
            Ogre::Quaternion orient;
            safeDecompose(toOgreMatrix4(srcNode->mTransformation), pos, scale, orient);
            ogreNode->setPosition(pos);
            ogreNode->setOrientation(orient);
            ogreNode->setScale(scale);
        }

        void instantiateTagPointSubtree(const aiNode* srcNode,
                                        Ogre::Bone* parentBone,
                                        Ogre::TagPoint* parentTagPoint,
                                        Ogre::SceneManager* smgr) const
        {
            if(!srcNode || !smgr)
                return;

            Ogre::TagPoint* tp = nullptr;
            if(parentBone)
            {
                tp = smgr->createTagPoint();
                setNodeLocalTransform(tp, srcNode);
                parentBone->addTagPoint(tp);
            }
            else if(parentTagPoint)
            {
                Ogre::Vector3 pos, scale;
                Ogre::Quaternion orient;
                safeDecompose(toOgreMatrix4(srcNode->mTransformation), pos, scale, orient);
                tp = parentTagPoint->createChildTagPoint(pos, orient);
                tp->setScale(scale);
            }

            if(!tp)
                return;

            if(srcNode->mName.length > 0)
                tp->setName(srcNode->mName.C_Str());
            if(activeScene)
                activeScene->nodes.push_back(tp);

            const auto meshIndices = analysis.getUnskinnedMeshIndices(srcNode);
            attachStaticMeshIndices(tp, smgr, meshIndices);

            for(unsigned int i = 0; i < srcNode->mNumChildren; ++i)
            {
                const aiNode* child = srcNode->mChildren[i];
                if(child && !analysis.isBoneNode(child))
                    instantiateTagPointSubtree(child, nullptr, tp, smgr);
            }
        }

        Ogre::SceneNode* instantiateStaticSubtree(const aiNode* srcNode,
                                                  Ogre::SceneNode* parentOgreNode,
                                                  Ogre::SceneManager* smgr,
                                                  bool skipIfBone) const
        {
            if(!srcNode || !parentOgreNode || !smgr)
                return nullptr;

            if(skipIfBone && analysis.hasSkeleton() && analysis.isBoneNode(srcNode))
                return nullptr;

            const bool isRoot = (srcNode == scene->mRootNode);
            const auto meshIndices = analysis.getUnskinnedMeshIndices(srcNode);
            const Ogre::Matrix4 localMat = toOgreMatrix4(srcNode->mTransformation);

            Ogre::SceneNode* targetNode = parentOgreNode;
            Ogre::SceneNode* createdNode = nullptr;

            if(!isRoot || localMat != Ogre::Matrix4::IDENTITY || !meshIndices.empty())
            {
                createdNode = parentOgreNode->createChildSceneNode();
                if(activeScene)
                    activeScene->nodes.push_back(createdNode);
                if(srcNode->mName.length > 0)
                    createdNode->setName(srcNode->mName.C_Str());
                setNodeLocalTransform(createdNode, srcNode);
                attachStaticMeshIndices(createdNode, smgr, meshIndices);
                targetNode = createdNode;
            }

            for(unsigned int i = 0; i < srcNode->mNumChildren; ++i)
            {
                instantiateStaticSubtree(srcNode->mChildren[i], targetNode, smgr, true);
            }

            return createdNode ? createdNode : targetNode;
        }

        void attachSkeletonAndTagPoints(Ogre::SceneNode* modelRoot, Ogre::SceneManager* smgr) const
        {
            if(!analysis.hasSkeleton() || skinnedMesh.isNull())
                return;

            Ogre::Item* skinnedItem = smgr->createItem(skinnedMesh);
            if(activeScene)
                activeScene->items.push_back(skinnedItem);
            applySubMeshDatablocks(skinnedItem, skinnedMesh.get());
            modelRoot->attachObject(skinnedItem);

            Ogre::SkeletonInstance* skelInst = skinnedItem->getSkeletonInstance();
            if(!skelInst)
                return;

            // Attach unskinned meshes living directly on bone nodes via identity TagPoints
            for(const aiNode* boneNode : analysis.allNodes)
            {
                if(!analysis.isBoneNode(boneNode) || !analysis.hasUnskinnedMeshes(boneNode))
                    continue;

                Ogre::v1::OldBone* oldBone = skelImp.findOgreBone(boneNode);
                if(!oldBone)
                    continue;

                Ogre::Bone* v2Bone = skelInst->getBone(Ogre::IdString(oldBone->getName()));
                if(!v2Bone)
                    continue;

                Ogre::TagPoint* tp = smgr->createTagPoint();
                if(activeScene)
                    activeScene->nodes.push_back(tp);
                if(boneNode->mName.length > 0)
                    tp->setName(boneNode->mName.C_Str());

                attachStaticMeshIndices(tp, smgr, analysis.getUnskinnedMeshIndices(boneNode));
                v2Bone->addTagPoint(tp);
            }

            // Attach child subtrees rooted at skeleton bones as nested TagPoints
            for(const TagPointAttachment& att : analysis.tagPointAttachments)
            {
                Ogre::v1::OldBone* oldBone = skelImp.findOgreBone(att.parentBoneNode);
                if(!oldBone)
                    continue;

                Ogre::Bone* v2Bone = skelInst->getBone(Ogre::IdString(oldBone->getName()));
                if(!v2Bone)
                    continue;

                instantiateTagPointSubtree(att.childNode, v2Bone, nullptr, smgr);
            }
        }

        bool subtreeContainsNode(const aiNode* root, const aiNode* target) const
        {
            if(!root || !target)
                return false;
            if(root == target)
                return true;
            for(unsigned int i = 0; i < root->mNumChildren; ++i)
            {
                if(subtreeContainsNode(root->mChildren[i], target))
                    return true;
            }
            return false;
        }

        void loadMainSceneImpl(Ogre::SceneNode* modelRoot, Ogre::SceneManager* smgr) const
        {
            ensureMeshesLoaded();

            if(analysis.hasSkeleton())
            {
                attachSkeletonAndTagPoints(modelRoot, smgr);
            }

            instantiateStaticSubtree(scene->mRootNode, modelRoot, smgr, true);
        }

        Assimp::Importer importer;
        const aiScene* scene = nullptr;
        AssimpLoaderOptions options;
        SceneAnalysis analysis;
        mutable textureImporter textureImp;
        mutable materialLoader matLoader;
        mutable skeletonImporter skelImp;
        mutable modelConverter modelConv;
        mutable Ogre::MeshPtr skinnedMesh;

        std::string error;
        bool valid = false;
        bool resourcesReleased = false;
        mutable bool materialsLoaded = false;
        mutable bool skeletonLoaded = false;
        mutable bool meshesLoaded = false;
        SceneInstance* activeScene = nullptr;
    };

    // -------------------------------------------------------------------------
    // loaderAdapter
    // -------------------------------------------------------------------------

    loaderAdapter::loaderAdapter()
        : pimpl(std::make_unique<impl>())
    {
    }

    loaderAdapter::~loaderAdapter() = default;

    loaderAdapter::loaderAdapter(loaderAdapter&& other) noexcept = default;
    loaderAdapter& loaderAdapter::operator=(loaderAdapter&& other) noexcept = default;

    Ogre::HlmsDatablock* loaderAdapter::getDatablock(size_t index) const
    {
        if(!pimpl || pimpl->resourcesReleased)
            throw InitError("Assimp adapter resources have been released", "getDatablock");
        if(!pimpl->valid)
            return nullptr;
        pimpl->ensureMaterialsLoaded();
        return pimpl->matLoader.getDatablockByIndex(index);
    }

    size_t loaderAdapter::getDatablockCount() const
    {
        if(!pimpl || pimpl->resourcesReleased)
            throw InitError("Assimp adapter resources have been released", "getDatablockCount");
        if(!pimpl->valid)
            return 0;
        pimpl->ensureMaterialsLoaded();
        return pimpl->matLoader.getDatablockCount();
    }

    Ogre::MeshPtr loaderAdapter::getMesh(size_t index) const
    {
        if(!pimpl || pimpl->resourcesReleased)
            throw InitError("Assimp adapter resources have been released", "getMesh");
        if(!pimpl->valid)
            return Ogre::MeshPtr();
        pimpl->ensureMeshesLoaded();
        return pimpl->modelConv.getMesh(index);
    }

    size_t loaderAdapter::getMeshCount() const
    {
        if(!pimpl || pimpl->resourcesReleased)
            throw InitError("Assimp adapter resources have been released", "getMeshCount");
        if(!pimpl->valid)
            return 0;
        pimpl->ensureMeshesLoaded();
        return pimpl->modelConv.getMeshCount();
    }

    Ogre::v1::SkeletonPtr loaderAdapter::getSkeleton() const
    {
        if(!pimpl || pimpl->resourcesReleased)
            throw InitError("Assimp adapter resources have been released", "getSkeleton");
        if(!pimpl->valid)
            return Ogre::v1::SkeletonPtr();
        pimpl->ensureSkeletonLoaded();
        return pimpl->skelImp.getSkeleton();
    }

    void loaderAdapter::loadMainScene(Ogre::SceneNode* parentNode, Ogre::SceneManager* smgr) const
    {
        if(!pimpl || pimpl->resourcesReleased)
            throw InitError("Assimp adapter resources have been released", "loadMainScene");
        if(!pimpl->valid || !pimpl->scene || !pimpl->scene->mRootNode)
            throw LoadingError("Cannot instantiate an invalid Assimp asset: " + getLastError(), "loadMainScene");
        if(!parentNode || !smgr)
            throw LoadingError("loadMainScene requires valid parentNode and SceneManager", "loadMainScene");

        Ogre::SceneNode* modelRoot = parentNode->createChildSceneNode();
        if(!adapterName.empty())
            modelRoot->setName(sanitizeName(adapterName));

        if(pimpl->activeScene)
        {
            pimpl->activeScene->roots.push_back(modelRoot);
            pimpl->activeScene->nodes.push_back(modelRoot);
        }

        pimpl->loadMainSceneImpl(modelRoot, smgr);
    }

    Ogre::SceneNode* loaderAdapter::getFirstSceneNode(Ogre::SceneManager* smgr) const
    {
        if(!pimpl || pimpl->resourcesReleased)
            throw InitError("Assimp adapter resources have been released", "getFirstSceneNode");
        if(!pimpl->valid || !pimpl->scene || !pimpl->scene->mRootNode || !smgr)
            return nullptr;

        Ogre::SceneNode* modelRoot = smgr->getRootSceneNode()->createChildSceneNode();
        if(!adapterName.empty())
            modelRoot->setName(sanitizeName(adapterName));

        if(pimpl->activeScene)
        {
            pimpl->activeScene->roots.push_back(modelRoot);
            pimpl->activeScene->nodes.push_back(modelRoot);
        }

        pimpl->loadMainSceneImpl(modelRoot, smgr);
        return modelRoot;
    }

    Ogre::SceneNode* loaderAdapter::getSceneNode(size_t index,
                                                 Ogre::SceneNode* parentSceneNode,
                                                 Ogre::SceneManager* smgr) const
    {
        if(!pimpl || pimpl->resourcesReleased)
            throw InitError("Assimp adapter resources have been released", "getSceneNode");
        if(!pimpl->valid || !pimpl->scene || !pimpl->scene->mRootNode || !parentSceneNode || !smgr)
            return nullptr;

        pimpl->ensureMeshesLoaded();

        const aiNode* root = pimpl->scene->mRootNode;
        const aiNode* target = nullptr;
        if(index < root->mNumChildren)
        {
            target = root->mChildren[index];
        }
        else if(index == 0 && root->mNumChildren == 0 && root->mNumMeshes > 0)
        {
            target = root;
        }
        else
        {
            return nullptr;
        }

        Ogre::SceneNode* subRoot = parentSceneNode->createChildSceneNode();
        if(target->mName.length > 0)
            subRoot->setName(target->mName.C_Str());
        if(pimpl->activeScene)
            pimpl->activeScene->nodes.push_back(subRoot);

        bool targetContainsSkinned = false;
        if(pimpl->analysis.hasSkeleton())
        {
            for(const auto& sk : pimpl->analysis.skinnedMeshes)
            {
                if(pimpl->subtreeContainsNode(target, sk.node))
                {
                    targetContainsSkinned = true;
                    break;
                }
            }
        }

        if(targetContainsSkinned)
        {
            pimpl->attachSkeletonAndTagPoints(subRoot, smgr);
            for(unsigned int i = 0; i < target->mNumChildren; ++i)
                pimpl->instantiateStaticSubtree(target->mChildren[i], subRoot, smgr, true);
        }
        else
        {
            pimpl->setNodeLocalTransform(subRoot, target);
            pimpl->attachStaticMeshIndices(subRoot, smgr, pimpl->analysis.getUnskinnedMeshIndices(target));
            for(unsigned int i = 0; i < target->mNumChildren; ++i)
                pimpl->instantiateStaticSubtree(target->mChildren[i], subRoot, smgr, true);
        }

        return subRoot;
    }

    bool loaderAdapter::isOk() const
    {
        return pimpl && pimpl->valid && !pimpl->resourcesReleased;
    }

    std::string loaderAdapter::getLastError() const
    {
        return pimpl ? pimpl->error : std::string("Uninitialized loaderAdapter");
    }

    void loaderAdapter::releaseResources()
    {
        if(!pimpl || pimpl->resourcesReleased)
            return;

        // Release in strict reverse Ogre dependency order:
        // meshes -> skeletons -> datablocks -> textures -> Assimp scene
        pimpl->skinnedMesh.reset();
        pimpl->modelConv.releaseAllMeshes();
        pimpl->skelImp.releaseSkeletons();
        pimpl->matLoader.releaseAllDatablocks();
        pimpl->textureImp.releaseTextures();
        pimpl->importer.FreeScene();
        pimpl->scene = nullptr;
        pimpl->valid = false;
        pimpl->materialsLoaded = false;
        pimpl->skeletonLoaded = false;
        pimpl->meshesLoaded = false;
        pimpl->resourcesReleased = true;
    }

    // -------------------------------------------------------------------------
    // SceneInstance
    // -------------------------------------------------------------------------

    SceneInstance::~SceneInstance()
    {
        reset();
    }

    SceneInstance::SceneInstance(SceneInstance&& other) noexcept
        : adapter(std::move(other.adapter))
        , sceneManager(other.sceneManager)
        , roots(std::move(other.roots))
        , nodes(std::move(other.nodes))
        , items(std::move(other.items))
    {
        other.sceneManager = nullptr;
    }

    SceneInstance& SceneInstance::operator=(SceneInstance&& other)
    {
        if(this != &other)
        {
            reset();
            adapter = std::move(other.adapter);
            sceneManager = other.sceneManager;
            roots = std::move(other.roots);
            nodes = std::move(other.nodes);
            items = std::move(other.items);
            other.sceneManager = nullptr;
        }
        return *this;
    }

    void SceneInstance::reset()
    {
        if(sceneManager)
        {
            // Destroy Items first so SkeletonInstances detach TagPoints cleanly
            while(!items.empty())
            {
                sceneManager->destroyItem(items.back());
                items.pop_back();
            }
            // Destroy SceneNodes & TagPoints in reverse creation order (children before parents)
            while(!nodes.empty())
            {
                sceneManager->destroySceneNode(nodes.back());
                nodes.pop_back();
            }
        }
        items.clear();
        nodes.clear();
        roots.clear();
        sceneManager = nullptr;
        adapter.reset();
    }

    // -------------------------------------------------------------------------
    // ManagedAsset
    // -------------------------------------------------------------------------

    ManagedAsset::ManagedAsset(std::shared_ptr<loaderAdapter> input)
        : adapter(std::move(input))
    {
    }

    SceneInstance ManagedAsset::instantiate(Ogre::SceneNode* parentNode, Ogre::SceneManager* smgr) const
    {
        if(!adapter || !adapter->isOk())
            throw LoadingError("Cannot instantiate an invalid managed Assimp asset", "ManagedAsset::instantiate");
        if(!parentNode || !smgr)
            throw LoadingError("Managed Assimp scene needs a valid parentNode and SceneManager",
                               "ManagedAsset::instantiate");
        if(adapter->pimpl->activeScene)
            throw InitError("Concurrent scene creation from one Assimp asset is unsupported",
                            "ManagedAsset::instantiate");

        SceneInstance sceneInstance;
        sceneInstance.adapter = adapter;
        sceneInstance.sceneManager = smgr;

        const auto cp = adapter->pimpl->checkpoint();
        adapter->pimpl->activeScene = &sceneInstance;
        try
        {
            adapter->loadMainScene(parentNode, smgr);
        }
        catch(...)
        {
            adapter->pimpl->activeScene = nullptr;
            sceneInstance.reset();
            adapter->pimpl->rollbackSince(cp);
            throw;
        }
        adapter->pimpl->activeScene = nullptr;
        return sceneInstance;
    }

    // -------------------------------------------------------------------------
    // AssimpLoader
    // -------------------------------------------------------------------------

    struct AssimpLoader::AssimpLoaderImpl
    {
        bool loadFileSystemInto(loaderAdapter& adapter,
                                const std::string& path,
                                const AssimpLoaderOptions& options) const
        {
            auto& p = *adapter.pimpl;
            const bool quiet = (options.params & AssimpLoaderOptions::LP_QUIET_MODE) != 0;
            const unsigned int flags = buildPostProcessFlags(options);
            p.importer.SetPropertyFloat(AI_CONFIG_PP_GSN_MAX_SMOOTHING_ANGLE, options.maxEdgeAngle);

            const bool prevQuiet = gQuietAssimpInfo.exchange(quiet, std::memory_order_relaxed);
            auto quietGuard = makeScopeExit([prevQuiet]() {
                gQuietAssimpInfo.store(prevQuiet, std::memory_order_relaxed);
            });
            const aiScene* scene = p.importer.ReadFile(path, flags);
            if(!scene || !scene->mRootNode || (scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE) != 0)
            {
                p.error = p.importer.GetErrorString();
                if(p.error.empty())
                    p.error = "Failed to load file: " + path;
                OgreLogError("Assimp loadFromFileSystem failed: " + p.error);
                return false;
            }

            p.scene = scene;
            p.valid = true;
            p.analysis.analyze(scene, quiet);
            p.configureContext(
                extractBasename(path),
                extractDirectory(path),
                Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME,
                "",
                options);
            return true;
        }

        bool loadResourceInto(loaderAdapter& adapter,
                              const std::string& name,
                              const std::string& resourceGroup,
                              const AssimpLoaderOptions& options) const
        {
            auto& p = *adapter.pimpl;
            const bool quiet = (options.params & AssimpLoaderOptions::LP_QUIET_MODE) != 0;

            auto* rgm = Ogre::ResourceGroupManager::getSingletonPtr();
            if(!rgm)
            {
                p.error = "Ogre::ResourceGroupManager is not initialized";
                return false;
            }

            std::string resolvedGroup = resourceGroup;
            if(resolvedGroup == Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME)
            {
                try
                {
                    if(rgm->resourceExistsInAnyGroup(name))
                        resolvedGroup = rgm->findGroupContainingResource(name);
                }
                catch(const Ogre::Exception&)
                {
                }
            }

            const std::string subDir = extractDirectory(name);
            p.importer.SetIOHandler(new OgreIOSystem(resolvedGroup, subDir));

            const unsigned int flags = buildPostProcessFlags(options);
            p.importer.SetPropertyFloat(AI_CONFIG_PP_GSN_MAX_SMOOTHING_ANGLE, options.maxEdgeAngle);

            const bool prevQuiet = gQuietAssimpInfo.exchange(quiet, std::memory_order_relaxed);
            auto quietGuard = makeScopeExit([prevQuiet]() {
                gQuietAssimpInfo.store(prevQuiet, std::memory_order_relaxed);
            });
            const aiScene* scene = p.importer.ReadFile(name, flags);
            if(!scene || !scene->mRootNode || (scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE) != 0)
            {
                p.error = p.importer.GetErrorString();
                if(p.error.empty())
                    p.error = "Failed to load resource: " + name;
                OgreLogError("Assimp loadFromResource failed: " + p.error);
                return false;
            }

            p.scene = scene;
            p.valid = true;
            p.analysis.analyze(scene, quiet);
            p.configureContext(
                extractBasename(name),
                "",
                resolvedGroup,
                subDir,
                options);
            return true;
        }

        bool loadMemoryInto(loaderAdapter& adapter,
                            const void* data,
                            size_t sizeInBytes,
                            const std::string& hintExtension,
                            const std::string& assetName,
                            const AssimpLoaderOptions& options) const
        {
            auto& p = *adapter.pimpl;
            const bool quiet = (options.params & AssimpLoaderOptions::LP_QUIET_MODE) != 0;

            if(!data || sizeInBytes == 0)
            {
                p.error = "Empty or null memory buffer provided to loadFromMemory";
                OgreLogError(p.error);
                return false;
            }

            std::string cleanHint = hintExtension;
            if(!cleanHint.empty() && cleanHint[0] == '.')
                cleanHint.erase(0, 1);

            const unsigned int flags = buildPostProcessFlags(options);
            p.importer.SetPropertyFloat(AI_CONFIG_PP_GSN_MAX_SMOOTHING_ANGLE, options.maxEdgeAngle);

            const bool prevQuiet = gQuietAssimpInfo.exchange(quiet, std::memory_order_relaxed);
            auto quietGuard = makeScopeExit([prevQuiet]() {
                gQuietAssimpInfo.store(prevQuiet, std::memory_order_relaxed);
            });
            const aiScene* scene = p.importer.ReadFileFromMemory(
                data, sizeInBytes, flags, cleanHint.empty() ? nullptr : cleanHint.c_str());
            if(!scene || !scene->mRootNode || (scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE) != 0)
            {
                p.error = p.importer.GetErrorString();
                if(p.error.empty())
                    p.error = "Failed to load asset from memory (" + assetName + ")";
                OgreLogError("Assimp loadFromMemory failed: " + p.error);
                return false;
            }

            p.scene = scene;
            p.valid = true;
            p.analysis.analyze(scene, quiet);
            p.configureContext(
                assetName.empty() ? "memory_asset" : assetName,
                "",
                Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME,
                "",
                options);
            return true;
        }
    };

    AssimpLoader::AssimpLoader()
        : loaderImpl(std::make_unique<AssimpLoaderImpl>())
    {
        if(Ogre::Root::getSingletonPtr() == nullptr)
        {
            throw RootNotInitializedYet(
                "Please create an Ogre::Root instance before initializing the Assimp library!",
                "AssimpLoader::AssimpLoader");
        }
        acquireAssimpLogger();
        OgreLog("AssimpLoader created (Assimp " + getAssimpVersion() + ")");
    }

    AssimpLoader::AssimpLoader(AssimpLoader&& other) noexcept
        : loaderImpl(std::move(other.loaderImpl))
    {
        if(loaderImpl)
            acquireAssimpLogger();
    }

    AssimpLoader& AssimpLoader::operator=(AssimpLoader&& other) noexcept
    {
        if(this != &other)
        {
            const bool hadImpl = static_cast<bool>(loaderImpl);
            const bool hasNewImpl = static_cast<bool>(other.loaderImpl);
            loaderImpl = std::move(other.loaderImpl);
            if(!hadImpl && hasNewImpl)
                acquireAssimpLogger();
            else if(hadImpl && !hasNewImpl)
                releaseAssimpLogger();
        }
        return *this;
    }

    AssimpLoader::~AssimpLoader()
    {
        if(loaderImpl)
            releaseAssimpLogger();
    }

    loaderAdapter AssimpLoader::loadFromFileSystem(const std::string& path,
                                                   const AssimpLoaderOptions& options) const
    {
        OgreLogInfo("Loading asset from filesystem: " + path,
                    (options.params & AssimpLoaderOptions::LP_QUIET_MODE) != 0);
        loaderAdapter adapter;
        adapter.adapterName = path;
        loaderImpl->loadFileSystemInto(adapter, path, options);
        return adapter;
    }

    ManagedAsset AssimpLoader::loadManagedFromFileSystem(const std::string& path,
                                                         const AssimpLoaderOptions& options) const
    {
        loaderAdapter adapter = loadFromFileSystem(path, options);
        if(!adapter.isOk())
        {
            throw LoadingError("Could not load Assimp file '" + path + "': " + adapter.getLastError(),
                               "loadManagedFromFileSystem");
        }
        adapter.pimpl->textureImp.enableTextureSharing();
        return ManagedAsset(manageAdapter(std::move(adapter)));
    }

    loaderAdapter AssimpLoader::loadFromResource(const std::string& name,
                                                 const std::string& resourceGroup,
                                                 const AssimpLoaderOptions& options) const
    {
        OgreLogInfo("Loading asset from ResourceGroupManager: " + name,
                    (options.params & AssimpLoaderOptions::LP_QUIET_MODE) != 0);
        loaderAdapter adapter;
        adapter.adapterName = name;
        loaderImpl->loadResourceInto(adapter, name, resourceGroup, options);
        return adapter;
    }

    ManagedAsset AssimpLoader::loadManagedFromResource(const std::string& name,
                                                       const std::string& resourceGroup,
                                                       const AssimpLoaderOptions& options) const
    {
        loaderAdapter adapter = loadFromResource(name, resourceGroup, options);
        if(!adapter.isOk())
        {
            throw LoadingError("Could not load Assimp resource '" + name + "': " + adapter.getLastError(),
                               "loadManagedFromResource");
        }
        adapter.pimpl->textureImp.enableTextureSharing();
        return ManagedAsset(manageAdapter(std::move(adapter)));
    }

    loaderAdapter AssimpLoader::loadFromMemory(const void* data,
                                               size_t sizeInBytes,
                                               const std::string& hintExtension,
                                               const std::string& assetName,
                                               const AssimpLoaderOptions& options) const
    {
        OgreLogInfo("Loading asset from memory (" + assetName + ", " + std::to_string(sizeInBytes) + " bytes)",
                    (options.params & AssimpLoaderOptions::LP_QUIET_MODE) != 0);
        loaderAdapter adapter;
        adapter.adapterName = assetName;
        loaderImpl->loadMemoryInto(adapter, data, sizeInBytes, hintExtension, assetName, options);
        return adapter;
    }

    ManagedAsset AssimpLoader::loadManagedFromMemory(const void* data,
                                                     size_t sizeInBytes,
                                                     const std::string& hintExtension,
                                                     const std::string& assetName,
                                                     const AssimpLoaderOptions& options) const
    {
        loaderAdapter adapter = loadFromMemory(data, sizeInBytes, hintExtension, assetName, options);
        if(!adapter.isOk())
        {
            throw LoadingError("Could not load Assimp memory asset '" + assetName + "': " + adapter.getLastError(),
                               "loadManagedFromMemory");
        }
        adapter.pimpl->textureImp.enableTextureSharing();
        return ManagedAsset(manageAdapter(std::move(adapter)));
    }

    std::vector<std::string> AssimpLoader::getSupportedExtensions()
    {
        Assimp::Importer importer;
        aiString extList;
        importer.GetExtensionList(extList);

        std::vector<std::string> result;
        std::unordered_set<std::string> seen;

        std::stringstream ss(extList.C_Str());
        std::string token;
        while(std::getline(ss, token, ';'))
        {
            while(!token.empty() && (token.front() == '*' || token.front() == '.'))
                token.erase(0, 1);
            if(!token.empty() && seen.insert(token).second)
                result.push_back(token);
        }
        return result;
    }

    std::string AssimpLoader::getAssimpVersion()
    {
        return std::to_string(aiGetVersionMajor()) + "." +
               std::to_string(aiGetVersionMinor()) + "." +
               std::to_string(aiGetVersionPatch());
    }
} // namespace Ogre_Assimp
