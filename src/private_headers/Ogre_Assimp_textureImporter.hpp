#pragma once

#include "Ogre_Assimp_texturePool.hpp"

#include <OgreHlmsPbs.h>
#include <OgreHlmsSamplerblock.h>
#include <OgreImage2.h>
#include <OgrePixelFormatGpu.h>
#include <OgreTextureGpu.h>
#include <OgreTextureGpuManager.h>

#include <assimp/material.h>
#include <assimp/scene.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace Ogre_Assimp
{
    struct TextureBinding
    {
        Ogre::TextureGpu* texture = nullptr;
        Ogre::HlmsSamplerblock sampler;
        Ogre::uint8 uvIndex = 0;
    };

    class textureImporter
    {
    public:
        textureImporter();

        void setSourceContext(const aiScene* scene,
                              const std::string& baseDir,
                              const std::string& resourceGroup,
                              const std::string& modelSubDir);

        size_t getImportId() const { return mId; }

        void enableTextureSharing();
        void releaseTextures();
        void releaseTexturesSince(size_t keepLeases, size_t keepCreated);

        size_t getLeaseCount() const { return mTextureLeases.size(); }
        size_t getCreatedTextureCount() const { return mCreatedTextures.size(); }

        /// Resolve, decode, and upload a texture referenced by an aiMaterial slot.
        /// For packed metallic-roughness maps, channelOffset selects which RGBA byte
        /// (0=R, 1=G, 2=B, 3=A) is copied into channel R when TypeLeaveChannelR is used.
        TextureBinding loadMaterialTexture(const aiMaterial* mat,
                                           aiTextureType aiType,
                                           unsigned int texIndex,
                                           Ogre::PbsTextureTypes pbsType,
                                           int channelOffset = -1,
                                           bool invertChannel = false);

        /// Check whether the material references a texture slot (even if its image
        /// is unavailable on disk).
        static bool hasMaterialTexture(const aiMaterial* mat,
                                       aiTextureType aiType,
                                       unsigned int texIndex = 0);

    private:
        struct DecodedImage
        {
            bool valid = false;
            bool isCompressed = false;
            Ogre::uint32 width = 0;
            Ogre::uint32 height = 0;
            std::vector<std::uint8_t> rgba;
            // For compressed formats (e.g. DDS) kept in native GPU layout
            Ogre::PixelFormatGpu compressedFormat = Ogre::PFG_UNKNOWN;
            Ogre::uint8 compressedMipmaps = 1;
            std::vector<std::uint8_t> compressedBytes;
            std::string debugName;
        };

        const DecodedImage* getOrDecodeImage(const std::string& rawPath);
        DecodedImage decodeFromEmbedded(const aiTexture* tex, const std::string& rawPath) const;
        DecodedImage decodeFromExternal(const std::string& rawPath) const;
        DecodedImage decodeImageStream(Ogre::DataStreamPtr& stream,
                                       const std::string& formatHint,
                                       const std::string& filenameHint) const;
        DecodedImage convertOgreImageToDecoded(const Ogre::Image2& img, const std::string& debugName) const;

        Ogre::HlmsSamplerblock buildSampler(const aiMaterial* mat,
                                            aiTextureType aiType,
                                            unsigned int texIndex,
                                            const aiTextureMapMode* mapModes) const;

        Ogre::TextureGpu* uploadDecodedTexture(const DecodedImage& image,
                                               const std::string& cacheKey,
                                               Ogre::PbsTextureTypes pbsType,
                                               int channelOffset,
                                               bool invertChannel);

        static std::atomic<size_t> mNextId;
        const size_t mId;

        const aiScene* mScene = nullptr;
        std::string mBaseDir;
        std::string mResourceGroup;
        std::string mModelSubDir;

        Ogre::TextureGpuManager* mTextureManager = nullptr;

        std::unordered_map<std::string, DecodedImage> mDecodedCache;
        std::unordered_map<std::string, Ogre::TextureGpu*> mLocalUploaded;

        std::shared_ptr<texturePool> mTexturePool;
        std::vector<std::shared_ptr<texturePool::Entry>> mTextureLeases;
        std::vector<Ogre::TextureGpu*> mCreatedTextures;
    };
} // namespace Ogre_Assimp
