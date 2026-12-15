#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include <Ogre.h>
#include <OgreItem.h>
#include <OgreSkeleton.h>

#include "Ogre_Assimp_DLL.hpp"

namespace Ogre_Assimp
{
    class AssimpLoader;
    class ManagedAsset;
    class SceneInstance;

    /// Configuration options controlling Assimp import and animation processing.
    struct AssimpLoaderOptions
    {
        enum LoaderParams
        {
            /// Trim animation length at the last keyframe that actually changes bone transforms
            /// (useful for DCC tools such as 3ds Max that export trailing idle frames).
            LP_CUT_ANIMATION_WHERE_NO_FURTHER_CHANGE = 1 << 0,

            /// Suppress verbose informational logging during import.
            LP_QUIET_MODE = 1 << 1
        };

        float animationSpeedModifier = 1.0f;
        int params = 0;

        /// Additional Assimp aiPostProcessSteps flags OR'd onto the defaults
        /// (or exact flags if overridePostProcessSteps is true).
        unsigned int postProcessSteps = 0;

        /// When true, postProcessSteps replaces the default Assimp post-process flags
        /// instead of being OR'd onto them.
        bool overridePostProcessSteps = false;

        std::string customAnimationName;
        float maxEdgeAngle = 30.0f;
    };

    /// Holds the imported Assimp scene and creates Ogre-Next meshes, skeletons,
    /// PBS datablocks, scene nodes, and TagPoints from it.
    class Ogre_Assimp_EXPORT loaderAdapter
    {
        friend class AssimpLoader;
        friend class ManagedAsset;

        struct impl;
        std::unique_ptr<impl> pimpl;
        std::string adapterName;

    public:
        loaderAdapter();
        ~loaderAdapter();

        loaderAdapter(const loaderAdapter&) = delete;
        loaderAdapter& operator=(const loaderAdapter&) = delete;

        loaderAdapter(loaderAdapter&& other) noexcept;
        loaderAdapter& operator=(loaderAdapter&& other) noexcept;

        /// Return one of the Hlms datablocks created from the imported materials.
        Ogre::HlmsDatablock* getDatablock(size_t index = 0) const;

        /// Return the number of materials in the imported asset.
        size_t getDatablockCount() const;

        /// Return the Ogre v2 Mesh for a specific Assimp mesh index (or the merged
        /// skinned mesh if the asset has a skeleton and index == 0).
        Ogre::MeshPtr getMesh(size_t index = 0) const;

        /// Return the number of meshes in the imported scene.
        size_t getMeshCount() const;

        /// Return the imported v1 skeleton if the asset is skinned, or a null pointer.
        Ogre::v1::SkeletonPtr getSkeleton() const;

        /// Instantiate the entire imported scene hierarchy under parentNode.
        void loadMainScene(Ogre::SceneNode* parentNode, Ogre::SceneManager* smgr) const;

        /// Instantiate the first top-level scene node under smgr's root SceneNode.
        Ogre::SceneNode* getFirstSceneNode(Ogre::SceneManager* smgr) const;

        /// Instantiate a specific top-level child node of the Assimp root node under parentSceneNode.
        Ogre::SceneNode* getSceneNode(size_t index, Ogre::SceneNode* parentSceneNode, Ogre::SceneManager* smgr) const;

        /// Return whether the asset imported without fatal errors.
        bool isOk() const;

        /// Return the last error message produced by Assimp or the importer.
        std::string getLastError() const;

        /// Release Ogre resources (datablocks, textures, meshes, skeletons) created by this adapter.
        /// Call only after destroying every Ogre SceneNode/Item created from this adapter.
        void releaseResources();
    };

    /// A scene instance that owns the Ogre SceneNodes, TagPoints, and Items it creates
    /// and keeps the underlying ManagedAsset resources alive until reset or destroyed.
    /// Destroy or reset before destroying its SceneManager or shutting down Ogre::Root.
    class Ogre_Assimp_EXPORT SceneInstance
    {
        friend class loaderAdapter;
        friend class ManagedAsset;

        std::shared_ptr<loaderAdapter> adapter;
        Ogre::SceneManager* sceneManager = nullptr;
        std::vector<Ogre::SceneNode*> roots;
        std::vector<Ogre::SceneNode*> nodes;
        std::vector<Ogre::Item*> items;

    public:
        SceneInstance() = default;
        ~SceneInstance();

        SceneInstance(const SceneInstance&) = delete;
        SceneInstance& operator=(const SceneInstance&) = delete;

        SceneInstance(SceneInstance&& other) noexcept;
        SceneInstance& operator=(SceneInstance&& other);

        void reset();

        Ogre::SceneNode* getRootNode() const { return roots.empty() ? nullptr : roots.front(); }
        const std::vector<Ogre::SceneNode*>& getRootNodes() const { return roots; }
        const std::vector<Ogre::Item*>& getItems() const { return items; }
    };

    /// A managed Assimp asset. Its Ogre resources remain alive while this handle
    /// or any SceneInstance created from it remains alive.
    class Ogre_Assimp_EXPORT ManagedAsset
    {
        friend class AssimpLoader;

        std::shared_ptr<loaderAdapter> adapter;
        explicit ManagedAsset(std::shared_ptr<loaderAdapter> input);

    public:
        ManagedAsset() = default;

        SceneInstance instantiate(Ogre::SceneNode* parentNode, Ogre::SceneManager* smgr) const;
        bool isOk() const { return adapter && adapter->isOk(); }
        std::string getLastError() const { return adapter ? adapter->getLastError() : std::string(); }
    };

    /// Plugin-accessible interface that consumers can use without directly linking Ogre_Assimp.
    struct AssimpLoaderInterface
    {
        virtual ~AssimpLoaderInterface() = default;

        enum class LoadFrom
        {
            FileSystem,
            ResourceManager,
            Memory
        };

        virtual loaderAdapter loadFromFileSystem(
            const std::string& path,
            const AssimpLoaderOptions& options = AssimpLoaderOptions()) const = 0;

        virtual ManagedAsset loadManagedFromFileSystem(
            const std::string& path,
            const AssimpLoaderOptions& options = AssimpLoaderOptions()) const = 0;

        virtual loaderAdapter loadFromResource(
            const std::string& name,
            const std::string& resourceGroup = Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME,
            const AssimpLoaderOptions& options = AssimpLoaderOptions()) const = 0;

        virtual ManagedAsset loadManagedFromResource(
            const std::string& name,
            const std::string& resourceGroup = Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME,
            const AssimpLoaderOptions& options = AssimpLoaderOptions()) const = 0;

        virtual loaderAdapter loadFromMemory(
            const void* data,
            size_t sizeInBytes,
            const std::string& hintExtension = "",
            const std::string& assetName = "memory_asset",
            const AssimpLoaderOptions& options = AssimpLoaderOptions()) const = 0;

        virtual ManagedAsset loadManagedFromMemory(
            const void* data,
            size_t sizeInBytes,
            const std::string& hintExtension = "",
            const std::string& assetName = "memory_asset",
            const AssimpLoaderOptions& options = AssimpLoaderOptions()) const = 0;
    };

    /// Main entry point for loading 3D assets via Assimp into Ogre-Next.
    class Ogre_Assimp_EXPORT AssimpLoader final : public AssimpLoaderInterface
    {
        struct AssimpLoaderImpl;
        std::unique_ptr<AssimpLoaderImpl> loaderImpl;

    public:
        AssimpLoader();
        AssimpLoader(AssimpLoader&& other) noexcept;
        AssimpLoader& operator=(AssimpLoader&& other) noexcept;
        ~AssimpLoader() override;

        AssimpLoader(const AssimpLoader&) = delete;
        AssimpLoader& operator=(const AssimpLoader&) = delete;

        loaderAdapter loadFromFileSystem(
            const std::string& path,
            const AssimpLoaderOptions& options = AssimpLoaderOptions()) const override;

        ManagedAsset loadManagedFromFileSystem(
            const std::string& path,
            const AssimpLoaderOptions& options = AssimpLoaderOptions()) const override;

        loaderAdapter loadFromResource(
            const std::string& name,
            const std::string& resourceGroup = Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME,
            const AssimpLoaderOptions& options = AssimpLoaderOptions()) const override;

        ManagedAsset loadManagedFromResource(
            const std::string& name,
            const std::string& resourceGroup = Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME,
            const AssimpLoaderOptions& options = AssimpLoaderOptions()) const override;

        loaderAdapter loadFromMemory(
            const void* data,
            size_t sizeInBytes,
            const std::string& hintExtension = "",
            const std::string& assetName = "memory_asset",
            const AssimpLoaderOptions& options = AssimpLoaderOptions()) const override;

        ManagedAsset loadManagedFromMemory(
            const void* data,
            size_t sizeInBytes,
            const std::string& hintExtension = "",
            const std::string& assetName = "memory_asset",
            const AssimpLoaderOptions& options = AssimpLoaderOptions()) const override;

        /// Return file extensions supported by the linked Assimp build (e.g. "obj", "fbx", "gltf", "glb").
        static std::vector<std::string> getSupportedExtensions();

        /// Return the version string of the linked Assimp library.
        static std::string getAssimpVersion();
    };

    class Exception : public Ogre::Exception
    {
    public:
        Exception(int number, const std::string& desc, const std::string& src)
            : Ogre::Exception(number, "assimp exception: " + desc, "assimp: " + src)
        {
        }
    };

    class FileIOError : public Exception
    {
    public:
        explicit FileIOError(const std::string& message = "", const std::string& src = "")
            : Exception(ERR_FILE_NOT_FOUND, "couldn't open file: " + message, src)
        {
        }
    };

    class RootNotInitializedYet : public Exception
    {
    public:
        explicit RootNotInitializedYet(const std::string& message = "", const std::string& src = "")
            : Exception(ERR_INVALID_CALL, message, src)
        {
        }
    };

    class LoadingError : public Exception
    {
    public:
        explicit LoadingError(const std::string& message, const std::string& src = "")
            : Exception(ERR_INTERNAL_ERROR, "while loading: " + message, src)
        {
        }
    };

    class InitError : public Exception
    {
    public:
        explicit InitError(const std::string& message, const std::string& src = "")
            : Exception(ERR_INVALID_STATE, message, src)
        {
        }
    };
} // namespace Ogre_Assimp

#include "Ogre_Assimp_OgrePlugin.hpp"
