#pragma once

#include <OgreHlmsPbs.h>
#include <OgreTextureGpuManager.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace Ogre_Assimp
{
    /// Shares identical uploaded textures between managed Assimp assets using one Ogre TextureGpuManager.
    class texturePool
    {
    public:
        struct Descriptor
        {
            Ogre::uint32 width = 0;
            Ogre::uint32 height = 0;
            Ogre::PixelFormatGpu pixelFormat = Ogre::PFG_UNKNOWN;
            Ogre::PbsTextureTypes textureType = Ogre::PBSM_DIFFUSE;
            Ogre::uint32 filters = 0;
            Ogre::uint32 flags = 0;
            std::vector<std::uint8_t> pixels;

            bool operator==(const Descriptor& other) const;
        };

        struct Entry
        {
            Ogre::TextureGpuManager* manager = nullptr;
            Ogre::TextureGpu* texture = nullptr;
            Descriptor descriptor;

            Entry(Ogre::TextureGpuManager* owner, Descriptor value)
                : manager(owner), descriptor(std::move(value))
            {
            }
            ~Entry();
        };

        static std::shared_ptr<texturePool> forManager(Ogre::TextureGpuManager* manager);

        std::shared_ptr<Entry> acquire(
            Descriptor descriptor,
            const std::function<Ogre::TextureGpu*(const Ogre::String&)>& create);

    private:
        explicit texturePool(Ogre::TextureGpuManager* owner) : manager(owner) {}
        static std::uint64_t hash(const Descriptor& descriptor);

        Ogre::TextureGpuManager* manager;
        std::mutex threadMutex;
        std::thread::id ownerThread;
        std::size_t acquisitions = 0;
        std::unordered_map<std::uint64_t, std::vector<std::weak_ptr<Entry>>> entries;
    };
} // namespace Ogre_Assimp
