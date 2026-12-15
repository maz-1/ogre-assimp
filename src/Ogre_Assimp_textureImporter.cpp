#include "Ogre_Assimp_textureImporter.hpp"
#include "Ogre_Assimp_common.hpp"
#include "Ogre_Assimp_scopeExit.hpp"

#include <OgreDataStream.h>
#include <OgreImage2.h>
#include <OgrePixelFormatGpuUtils.h>
#include <OgreResourceGroupManager.h>
#include <OgreRoot.h>
#include <OgreString.h>
#include <OgreTextureBox.h>
#include <OgreTextureFilters.h>

#include <assimp/GltfMaterial.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <limits>

namespace Ogre_Assimp
{
    std::atomic<size_t> textureImporter::mNextId{ 0 };

    namespace
    {
        constexpr std::size_t kMaxDecodedImageBytes = std::size_t(512) * 1024 * 1024;

        int hexDigit(unsigned char c)
        {
            if(c >= '0' && c <= '9') return c - '0';
            if(c >= 'a' && c <= 'f') return c - 'a' + 10;
            if(c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        }

        std::string percentDecodePath(const std::string& input)
        {
            std::string out;
            out.reserve(input.size());
            for(std::size_t i = 0; i < input.size(); ++i)
            {
                if(input[i] == '%' && i + 2 < input.size())
                {
                    const int hi = hexDigit(static_cast<unsigned char>(input[i + 1]));
                    const int lo = hexDigit(static_cast<unsigned char>(input[i + 2]));
                    if(hi >= 0 && lo >= 0)
                    {
                        out.push_back(static_cast<char>((hi << 4) | lo));
                        i += 2;
                        continue;
                    }
                }
                out.push_back(input[i]);
            }
            return out;
        }

        std::string stripDotSlash(std::string p)
        {
            std::replace(p.begin(), p.end(), '\\', '/');
            while(p.size() >= 2 && p[0] == '.' && p[1] == '/')
                p.erase(0, 2);
            return p;
        }

        std::string joinDirAndFile(const std::string& dir, const std::string& file)
        {
            if(dir.empty())
                return file;
            if(dir.back() == '/' || dir.back() == '\\')
                return dir + file;
            return dir + "/" + file;
        }

        bool readFileToBytes(const std::string& path, std::vector<std::uint8_t>& outBytes)
        {
            std::ifstream input(path, std::ios::binary | std::ios::ate);
            if(!input)
                return false;
            const std::streamoff size = input.tellg();
            if(size <= 0 || size > static_cast<std::streamoff>(std::numeric_limits<int>::max()))
                return false;
            outBytes.resize(static_cast<std::size_t>(size));
            input.seekg(0, std::ios::beg);
            input.read(reinterpret_cast<char*>(outBytes.data()), size);
            return static_cast<bool>(input);
        }

        Ogre::TextureAddressingMode translateWrapMode(aiTextureMapMode mode)
        {
            switch(mode)
            {
            case aiTextureMapMode_Clamp:
                return Ogre::TAM_CLAMP;
            case aiTextureMapMode_Mirror:
                return Ogre::TAM_MIRROR;
            case aiTextureMapMode_Decal:
                return Ogre::TAM_BORDER;
            case aiTextureMapMode_Wrap:
            default:
                return Ogre::TAM_WRAP;
            }
        }

        bool startsWithCaseInsensitive(const std::string& s, const char* prefix)
        {
            const std::size_t len = std::strlen(prefix);
            if(s.size() < len)
                return false;
            for(std::size_t i = 0; i < len; ++i)
            {
                if(std::tolower(static_cast<unsigned char>(s[i])) !=
                   std::tolower(static_cast<unsigned char>(prefix[i])))
                    return false;
            }
            return true;
        }
    } // namespace

    textureImporter::textureImporter()
        : mId(mNextId.fetch_add(1, std::memory_order_relaxed))
    {
        auto* renderSystem = Ogre::Root::getSingleton().getRenderSystem();
        mTextureManager = renderSystem ? renderSystem->getTextureGpuManager() : nullptr;
    }

    void textureImporter::setSourceContext(const aiScene* scene,
                                           const std::string& baseDir,
                                           const std::string& resourceGroup,
                                           const std::string& modelSubDir)
    {
        mScene = scene;
        mBaseDir = baseDir;
        mResourceGroup = resourceGroup.empty()
            ? Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME
            : resourceGroup;
        mModelSubDir = modelSubDir;
        mDecodedCache.clear();
        mLocalUploaded.clear();
    }

    void textureImporter::enableTextureSharing()
    {
        if(mTextureManager)
            mTexturePool = texturePool::forManager(mTextureManager);
    }

    void textureImporter::releaseTextures()
    {
        releaseTexturesSince(0, 0);
        mTexturePool.reset();
        mLocalUploaded.clear();
        mDecodedCache.clear();
    }

    void textureImporter::releaseTexturesSince(size_t keepLeases, size_t keepCreated)
    {
        if(keepLeases < mTextureLeases.size())
            mTextureLeases.resize(keepLeases);
        while(mCreatedTextures.size() > keepCreated)
        {
            if(mTextureManager && mCreatedTextures.back())
                mTextureManager->destroyTexture(mCreatedTextures.back());
            mCreatedTextures.pop_back();
        }
    }

    bool textureImporter::hasMaterialTexture(const aiMaterial* mat,
                                             aiTextureType aiType,
                                             unsigned int texIndex)
    {
        if(!mat)
            return false;
        aiString path;
        return mat->GetTexture(aiType, texIndex, &path) == AI_SUCCESS && path.length > 0;
    }

    TextureBinding textureImporter::loadMaterialTexture(const aiMaterial* mat,
                                                        aiTextureType aiType,
                                                        unsigned int texIndex,
                                                        Ogre::PbsTextureTypes pbsType,
                                                        int channelOffset,
                                                        bool invertChannel)
    {
        TextureBinding binding;
        if(!mat || !mTextureManager)
            return binding;

        aiString aiPath;
        unsigned int uvIndex = 0;
        aiTextureMapMode mapModes[3] = {
            aiTextureMapMode_Wrap, aiTextureMapMode_Wrap, aiTextureMapMode_Wrap
        };

        if(mat->GetTexture(aiType, texIndex, &aiPath, nullptr, &uvIndex, nullptr, nullptr, mapModes) != AI_SUCCESS ||
           aiPath.length == 0)
        {
            return binding;
        }

        binding.uvIndex = static_cast<Ogre::uint8>(std::min<unsigned int>(uvIndex, 7u));
        binding.sampler = buildSampler(mat, aiType, texIndex, mapModes);

        const std::string rawPath(aiPath.C_Str());
        const DecodedImage* decoded = getOrDecodeImage(rawPath);
        if(!decoded || !decoded->valid)
            return binding;

        const std::string cacheKey = rawPath + "#" +
            std::to_string(static_cast<int>(pbsType)) + "#" +
            std::to_string(channelOffset) + "#" +
            (invertChannel ? "1" : "0");

        binding.texture = uploadDecodedTexture(*decoded, cacheKey, pbsType, channelOffset, invertChannel);
        return binding;
    }

    Ogre::HlmsSamplerblock textureImporter::buildSampler(const aiMaterial* mat,
                                                         aiTextureType aiType,
                                                         unsigned int texIndex,
                                                         const aiTextureMapMode* mapModes) const
    {
        Ogre::HlmsSamplerblock params;

        aiTextureMapMode modeU = mapModes ? mapModes[0] : aiTextureMapMode_Wrap;
        aiTextureMapMode modeV = mapModes ? mapModes[1] : aiTextureMapMode_Wrap;
        int uInt = 0;
        if(mat->Get(AI_MATKEY_MAPPINGMODE_U(aiType, texIndex), uInt) == AI_SUCCESS)
            modeU = static_cast<aiTextureMapMode>(uInt);
        int vInt = 0;
        if(mat->Get(AI_MATKEY_MAPPINGMODE_V(aiType, texIndex), vInt) == AI_SUCCESS)
            modeV = static_cast<aiTextureMapMode>(vInt);

        params.mU = translateWrapMode(modeU);
        params.mV = translateWrapMode(modeV);
        params.mW = params.mV;

        int magFilter = -1;
        mat->Get(AI_MATKEY_GLTF_MAPPINGFILTER_MAG(aiType, texIndex), magFilter);
        params.mMagFilter = (magFilter == 9728) ? Ogre::FO_POINT : Ogre::FO_LINEAR;

        int minFilter = -1;
        mat->Get(AI_MATKEY_GLTF_MAPPINGFILTER_MIN(aiType, texIndex), minFilter);
        switch(minFilter)
        {
        case 9728: // NEAREST
            params.mMinFilter = Ogre::FO_POINT;
            params.mMipFilter = Ogre::FO_NONE;
            break;
        case 9729: // LINEAR
            params.mMinFilter = Ogre::FO_LINEAR;
            params.mMipFilter = Ogre::FO_NONE;
            break;
        case 9984: // NEAREST_MIPMAP_NEAREST
            params.mMinFilter = Ogre::FO_POINT;
            params.mMipFilter = Ogre::FO_POINT;
            break;
        case 9985: // LINEAR_MIPMAP_NEAREST
            params.mMinFilter = Ogre::FO_LINEAR;
            params.mMipFilter = Ogre::FO_POINT;
            break;
        case 9986: // NEAREST_MIPMAP_LINEAR
            params.mMinFilter = Ogre::FO_POINT;
            params.mMipFilter = Ogre::FO_LINEAR;
            break;
        case 9987: // LINEAR_MIPMAP_LINEAR
        default:
            params.mMinFilter = Ogre::FO_LINEAR;
            params.mMipFilter = Ogre::FO_LINEAR;
            break;
        }

        return params;
    }

    const textureImporter::DecodedImage* textureImporter::getOrDecodeImage(const std::string& rawPath)
    {
        auto it = mDecodedCache.find(rawPath);
        if(it != mDecodedCache.end())
            return &it->second;

        DecodedImage decoded;
        if(mScene)
        {
            const auto embedded = mScene->GetEmbeddedTextureAndIndex(rawPath.c_str());
            if(embedded.first)
            {
                decoded = decodeFromEmbedded(embedded.first, rawPath);
            }
        }

        if(!decoded.valid)
        {
            decoded = decodeFromExternal(rawPath);
        }

        if(!decoded.valid)
        {
            OgreLogWarn("Could not load texture '" + rawPath + "'; skipping this texture slot");
        }

        auto inserted = mDecodedCache.emplace(rawPath, std::move(decoded));
        return &inserted.first->second;
    }

    textureImporter::DecodedImage textureImporter::decodeFromEmbedded(const aiTexture* tex,
                                                                      const std::string& rawPath) const
    {
        DecodedImage result;
        if(!tex || !tex->pcData || tex->mWidth == 0)
            return result;

        if(tex->mHeight > 0)
        {
            const std::size_t w = tex->mWidth;
            const std::size_t h = tex->mHeight;
            if(w > kMaxDecodedImageBytes / 4 / h)
                return result;

            result.width = static_cast<Ogre::uint32>(w);
            result.height = static_cast<Ogre::uint32>(h);
            result.rgba.resize(w * h * 4);

            const bool isRgbaHint = startsWithCaseInsensitive(tex->achFormatHint, "rgba");
            const std::size_t count = w * h;
            for(std::size_t i = 0; i < count; ++i)
            {
                const aiTexel& px = tex->pcData[i];
                if(isRgbaHint)
                {
                    result.rgba[i * 4 + 0] = px.b;
                    result.rgba[i * 4 + 1] = px.g;
                    result.rgba[i * 4 + 2] = px.r;
                    result.rgba[i * 4 + 3] = px.a;
                }
                else
                {
                    result.rgba[i * 4 + 0] = px.r;
                    result.rgba[i * 4 + 1] = px.g;
                    result.rgba[i * 4 + 2] = px.b;
                    result.rgba[i * 4 + 3] = px.a;
                }
            }
            result.debugName = tex->mFilename.length > 0 ? std::string(tex->mFilename.C_Str()) : rawPath;
            result.valid = true;
            return result;
        }

        // Compressed embedded texture: mWidth is the byte length
        std::string format(tex->achFormatHint);
        if(format == "web")
            format = "webp";

        Ogre::DataStreamPtr stream(OGRE_NEW Ogre::MemoryDataStream(
            const_cast<aiTexel*>(tex->pcData), tex->mWidth, false, true));

        const std::string hintName = tex->mFilename.length > 0
            ? std::string(tex->mFilename.C_Str())
            : (format.empty() ? rawPath : ("embedded." + format));

        return decodeImageStream(stream, format, hintName);
    }

    textureImporter::DecodedImage textureImporter::decodeFromExternal(const std::string& rawPath) const
    {
        const std::string decodedUri = percentDecodePath(rawPath);
        const std::string cleanPath = stripDotSlash(decodedUri);

        std::string basename, ext, dummyPath;
        Ogre::StringUtil::splitFullFilename(cleanPath, basename, ext, dummyPath);
        const std::string fileOnly = ext.empty() ? basename : (basename + "." + ext);

        std::vector<std::string> fsCandidates;
        if(!mBaseDir.empty())
        {
            fsCandidates.push_back(joinDirAndFile(mBaseDir, cleanPath));
            if(fileOnly != cleanPath)
                fsCandidates.push_back(joinDirAndFile(mBaseDir, fileOnly));
        }
        fsCandidates.push_back(decodedUri);
        if(cleanPath != decodedUri)
            fsCandidates.push_back(cleanPath);

        for(const auto& candidate : fsCandidates)
        {
            std::vector<std::uint8_t> bytes;
            if(readFileToBytes(candidate, bytes))
            {
                Ogre::DataStreamPtr stream(OGRE_NEW Ogre::MemoryDataStream(bytes.data(), bytes.size(), false, true));
                DecodedImage img = decodeImageStream(stream, ext, candidate);
                if(img.valid)
                    return img;
            }
        }

        auto* rgm = Ogre::ResourceGroupManager::getSingletonPtr();
        if(rgm)
        {
            std::vector<std::string> rgmCandidates;
            if(!mModelSubDir.empty())
                rgmCandidates.push_back(mModelSubDir + cleanPath);
            rgmCandidates.push_back(cleanPath);
            if(fileOnly != cleanPath)
                rgmCandidates.push_back(fileOnly);

            for(const auto& candidate : rgmCandidates)
            {
                Ogre::DataStreamPtr stream;
                try
                {
                    if(rgm->resourceExists(mResourceGroup, candidate))
                        stream = rgm->openResource(candidate, mResourceGroup, true);
                    else if(mResourceGroup != Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME &&
                            rgm->resourceExistsInAnyGroup(candidate))
                        stream = rgm->openResource(candidate, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME, true);
                }
                catch(const Ogre::Exception&)
                {
                    stream.reset();
                }

                if(stream)
                {
                    DecodedImage img = decodeImageStream(stream, ext, candidate);
                    if(img.valid)
                        return img;
                }
            }
        }

        return {};
    }

    textureImporter::DecodedImage textureImporter::decodeImageStream(Ogre::DataStreamPtr& stream,
                                                                     const std::string& formatHint,
                                                                     const std::string& filenameHint) const
    {
        if(!stream)
            return {};

        Ogre::Image2 ogreImg;
        bool loaded = false;

        if(!filenameHint.empty())
        {
            try
            {
                stream->seek(0);
                ogreImg.load2(stream, filenameHint);
                loaded = true;
            }
            catch(const Ogre::Exception&)
            {
                loaded = false;
            }
        }

        if(!loaded && !formatHint.empty())
        {
            try
            {
                stream->seek(0);
                ogreImg.load(stream, formatHint);
                loaded = true;
            }
            catch(const Ogre::Exception&)
            {
                loaded = false;
            }
        }

        if(!loaded)
        {
            try
            {
                stream->seek(0);
                ogreImg.load(stream);
                loaded = true;
            }
            catch(const Ogre::Exception& e)
            {
                OgreLogWarn("Image2 failed to decode '" + filenameHint + "': " + e.getDescription());
                return {};
            }
        }

        return convertOgreImageToDecoded(ogreImg, filenameHint);
    }

    textureImporter::DecodedImage textureImporter::convertOgreImageToDecoded(const Ogre::Image2& img,
                                                                             const std::string& debugName) const
    {
        DecodedImage result;
        const Ogre::uint32 width = img.getWidth();
        const Ogre::uint32 height = img.getHeight();
        if(width == 0 || height == 0)
            return result;

        const Ogre::PixelFormatGpu srcFmt = img.getPixelFormat();
        if(Ogre::PixelFormatGpuUtils::isCompressed(srcFmt))
        {
            const std::size_t totalBytes = img.getSizeBytes();
            if(totalBytes == 0 || totalBytes > kMaxDecodedImageBytes)
                return result;
            const void* raw = const_cast<Ogre::Image2&>(img).getRawBuffer();
            if(!raw)
                return result;
            result.isCompressed = true;
            result.width = width;
            result.height = height;
            result.compressedFormat = srcFmt;
            result.compressedMipmaps = std::max<Ogre::uint8>(1u, img.getNumMipmaps());
            const auto* bytes = static_cast<const std::uint8_t*>(raw);
            result.compressedBytes.assign(bytes, bytes + totalBytes);
            result.debugName = debugName;
            result.valid = true;
            return result;
        }

        if(static_cast<std::size_t>(width) > kMaxDecodedImageBytes / 4 / static_cast<std::size_t>(height))
            return result;

        const std::size_t rowBytes = static_cast<std::size_t>(width) * 4u;
        const std::size_t sizeInBytes = rowBytes * static_cast<std::size_t>(height);
        result.rgba.resize(sizeInBytes);

        const Ogre::TextureBox srcBox = img.getData(0);
        if(!srcBox.data)
            return {};

        if(srcFmt == Ogre::PFG_RGBA8_UNORM || srcFmt == Ogre::PFG_RGBA8_UNORM_SRGB)
        {
            const auto* srcPtr = static_cast<const std::uint8_t*>(srcBox.data);
            for(Ogre::uint32 y = 0; y < height; ++y)
            {
                std::memcpy(result.rgba.data() + y * rowBytes,
                            srcPtr + y * srcBox.bytesPerRow,
                            rowBytes);
            }
        }
        else
        {
            Ogre::TextureBox dstBox(width, height, 1u, 1u, 4u,
                                    static_cast<Ogre::uint32>(rowBytes), sizeInBytes);
            dstBox.data = result.rgba.data();
            try
            {
                Ogre::PixelFormatGpuUtils::bulkPixelConversion(
                    srcBox, srcFmt, dstBox, Ogre::PFG_RGBA8_UNORM);
            }
            catch(const Ogre::Exception& e)
            {
                OgreLogWarn("Pixel format conversion failed for '" + debugName + "': " + e.getDescription());
                return {};
            }
        }

        result.width = width;
        result.height = height;
        result.debugName = debugName;
        result.valid = true;
        return result;
    }

    Ogre::TextureGpu* textureImporter::uploadDecodedTexture(const DecodedImage& image,
                                                            const std::string& cacheKey,
                                                            Ogre::PbsTextureTypes pbsType,
                                                            int channelOffset,
                                                            bool invertChannel)
    {
        auto localIt = mLocalUploaded.find(cacheKey);
        if(localIt != mLocalUploaded.end())
            return localIt->second;

        if(image.isCompressed)
        {
            const bool wantSrgb = (pbsType == Ogre::PBSM_DIFFUSE ||
                                   pbsType == Ogre::PBSM_EMISSIVE ||
                                   pbsType == Ogre::PBSM_SPECULAR);
            Ogre::PixelFormatGpu targetFmt = image.compressedFormat;
            if(wantSrgb && Ogre::PixelFormatGpuUtils::hasSRGBEquivalent(targetFmt))
                targetFmt = Ogre::PixelFormatGpuUtils::getEquivalentSRGB(targetFmt);
            else if(!wantSrgb && Ogre::PixelFormatGpuUtils::isSRgb(targetFmt))
                targetFmt = Ogre::PixelFormatGpuUtils::getEquivalentLinear(targetFmt);

            Ogre::uint32 filters = (image.compressedMipmaps <= 1)
                ? Ogre::TextureFilter::TypeGenerateDefaultMipmaps
                : 0u;
            if(pbsType == Ogre::PBSM_NORMAL)
                filters |= Ogre::TextureFilter::TypePrepareForNormalMapping;

            const Ogre::uint32 flags = Ogre::TextureFlags::ManualTexture | Ogre::TextureFlags::AutomaticBatching;
            const auto uploadCompressed = [&](const Ogre::String& name) -> Ogre::TextureGpu* {
                Ogre::Image2 ogreImage;
                ogreImage.createEmptyImage(image.width, image.height, 1u,
                                           Ogre::TextureTypes::Type2D, targetFmt,
                                           image.compressedMipmaps);
                const std::size_t copyBytes = std::min(ogreImage.getSizeBytes(), image.compressedBytes.size());
                std::memcpy(ogreImage.getRawBuffer(), image.compressedBytes.data(), copyBytes);

                Ogre::TextureGpu* ogreTexture = nullptr;
                bool uploaded = false;
                auto guard = makeScopeExit([&] {
                    if(ogreTexture && !uploaded)
                        mTextureManager->destroyTexture(ogreTexture);
                });

                ogreTexture = mTextureManager->createOrRetrieveTexture(
                    name,
                    Ogre::GpuPageOutStrategy::Discard,
                    flags,
                    Ogre::TextureTypes::Type2D,
                    Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME,
                    filters);
                ogreTexture->setResolution(ogreImage.getWidth(), ogreImage.getHeight());
                ogreTexture->setPixelFormat(ogreImage.getPixelFormat());
                ogreTexture->setNumMipmaps(ogreImage.getNumMipmaps());
                ogreTexture->scheduleTransitionTo(Ogre::GpuResidency::Resident);
                ogreImage.uploadTo(ogreTexture, 0u, ogreImage.getNumMipmaps() - 1u);
                uploaded = true;
                return ogreTexture;
            };

            if(mTexturePool)
            {
                texturePool::Descriptor desc;
                desc.width = image.width;
                desc.height = image.height;
                desc.pixelFormat = targetFmt;
                desc.textureType = pbsType;
                desc.filters = filters;
                desc.flags = flags;
                desc.pixels = image.compressedBytes;
                auto lease = mTexturePool->acquire(std::move(desc), uploadCompressed);
                mTextureLeases.push_back(lease);
                mLocalUploaded[cacheKey] = lease->texture;
                return lease->texture;
            }

            const Ogre::String texName = "Assimp_texture_" + std::to_string(mId) + "_" +
                std::to_string(mCreatedTextures.size()) + "_" + sanitizeName(image.debugName);
            Ogre::TextureGpu* existing = mTextureManager->findTextureNoThrow(texName);
            if(existing)
            {
                mLocalUploaded[cacheKey] = existing;
                return existing;
            }
            Ogre::TextureGpu* tex = uploadCompressed(texName);
            try
            {
                mCreatedTextures.push_back(tex);
            }
            catch(...)
            {
                mTextureManager->destroyTexture(tex);
                throw;
            }
            mLocalUploaded[cacheKey] = tex;
            return tex;
        }

        const bool wantSrgb = (pbsType == Ogre::PBSM_DIFFUSE ||
                               pbsType == Ogre::PBSM_EMISSIVE ||
                               (pbsType == Ogre::PBSM_SPECULAR && channelOffset < 0));
        const Ogre::PixelFormatGpu pixelFormat = wantSrgb
            ? Ogre::PixelFormatGpu::PFG_RGBA8_UNORM_SRGB
            : Ogre::PixelFormatGpu::PFG_RGBA8_UNORM;

        Ogre::uint32 filters = Ogre::TextureFilter::TypeGenerateDefaultMipmaps;
        if(pbsType == Ogre::PBSM_NORMAL)
            filters |= Ogre::TextureFilter::TypePrepareForNormalMapping;
        if(pbsType == Ogre::PBSM_ROUGHNESS || (pbsType == Ogre::PBSM_METALLIC && channelOffset >= 0))
            filters |= Ogre::TextureFilter::TypeLeaveChannelR;

        std::vector<std::uint8_t> extractedPixels;
        const std::uint8_t* sourcePixels = image.rgba.data();
        if(channelOffset >= 0 || invertChannel)
        {
            const int offset = (channelOffset >= 0 && channelOffset < 4) ? channelOffset : 0;
            extractedPixels.assign(image.rgba.size(), 0u);
            for(std::size_t i = 0; i < image.rgba.size(); i += 4)
            {
                std::uint8_t val = image.rgba[i + static_cast<std::size_t>(offset)];
                if(invertChannel)
                    val = static_cast<std::uint8_t>(255u - val);
                extractedPixels[i] = val;
            }
            sourcePixels = extractedPixels.data();
        }

        const std::size_t sizeInBytes = Ogre::PixelFormatGpuUtils::calculateSizeBytes(
            image.width, image.height, 1u, 1u, pixelFormat, 1u, 4u);
        if(image.rgba.size() != sizeInBytes)
            return nullptr;

        const Ogre::uint32 flags = Ogre::TextureFlags::ManualTexture | Ogre::TextureFlags::AutomaticBatching;
        const auto upload = [&](const Ogre::String& name) -> Ogre::TextureGpu* {
            Ogre::Image2 ogreImage;
            ogreImage.createEmptyImage(image.width, image.height, 1u,
                                       Ogre::TextureTypes::Type2D, pixelFormat);
            std::memcpy(ogreImage.getRawBuffer(), sourcePixels, sizeInBytes);
            if(!ogreImage.generateMipmaps(false, Ogre::Image2::FILTER_GAUSSIAN_HIGH) &&
               (image.width > 1u || image.height > 1u))
            {
                OgreLog("Could not generate mipmaps for texture '" + name + "'; uploading base level only");
            }

            Ogre::TextureGpu* ogreTexture = nullptr;
            bool uploaded = false;
            auto releaseOnFailure = makeScopeExit([&] {
                if(ogreTexture && !uploaded)
                    mTextureManager->destroyTexture(ogreTexture);
            });

            ogreTexture = mTextureManager->createOrRetrieveTexture(
                name,
                Ogre::GpuPageOutStrategy::Discard,
                flags,
                Ogre::TextureTypes::Type2D,
                Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME,
                filters);
            ogreTexture->setResolution(ogreImage.getWidth(), ogreImage.getHeight());
            ogreTexture->setPixelFormat(ogreImage.getPixelFormat());
            ogreTexture->setNumMipmaps(ogreImage.getNumMipmaps());
            ogreTexture->scheduleTransitionTo(Ogre::GpuResidency::Resident);
            ogreImage.uploadTo(ogreTexture, 0u, ogreImage.getNumMipmaps() - 1u);
            uploaded = true;
            return ogreTexture;
        };

        if(mTexturePool)
        {
            texturePool::Descriptor descriptor;
            descriptor.width = image.width;
            descriptor.height = image.height;
            descriptor.pixelFormat = pixelFormat;
            descriptor.textureType = pbsType;
            descriptor.filters = filters;
            descriptor.flags = flags;
            descriptor.pixels.assign(sourcePixels, sourcePixels + sizeInBytes);
            auto lease = mTexturePool->acquire(std::move(descriptor), upload);
            mTextureLeases.push_back(lease);
            mLocalUploaded[cacheKey] = lease->texture;
            return lease->texture;
        }

        const Ogre::String name = "Assimp_texture_" + std::to_string(mId) + "_" +
            std::to_string(mCreatedTextures.size()) + "_" +
            sanitizeName(image.debugName) + "_" +
            std::to_string(static_cast<int>(pbsType)) + "_" +
            std::to_string(static_cast<int>(pixelFormat));
        Ogre::TextureGpu* existing = mTextureManager->findTextureNoThrow(name);
        if(existing)
        {
            mLocalUploaded[cacheKey] = existing;
            return existing;
        }

        Ogre::TextureGpu* texture = upload(name);
        try
        {
            mCreatedTextures.push_back(texture);
        }
        catch(...)
        {
            mTextureManager->destroyTexture(texture);
            throw;
        }
        mLocalUploaded[cacheKey] = texture;
        return texture;
    }
} // namespace Ogre_Assimp
