#include "SamplesCommon.h"

#include <Ogre_Assimp.hpp>
#include <Ogre_Assimp_OgrePlugin.hpp>

#include <Animation/OgreBone.h>
#include <Animation/OgreSkeletonAnimation.h>
#include <Animation/OgreSkeletonInstance.h>
#include <Animation/OgreSkeletonManager.h>
#include <Animation/OgreTagPoint2.h>
#include <OgreHlmsManager.h>
#include <OgreHlmsPbs.h>
#include <OgreHlmsPbsDatablock.h>
#include <OgreItem.h>
#include <OgreMesh2.h>
#include <OgreMeshManager2.h>
#include <OgreOldSkeletonManager.h>
#include <OgreResourceGroupManager.h>
#include <OgreSubItem.h>
#include <OgreSubMesh2.h>
#include <OgreTextureGpuManager.h>
#include <Vao/OgreVertexArrayObject.h>
#include <Vao/OgreVertexBufferPacked.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace
{
#define ASSERT_TRUE(cond)                                                                      \
    do                                                                                         \
    {                                                                                          \
        if(!(cond))                                                                            \
        {                                                                                      \
            std::ostringstream _ss;                                                            \
            _ss << "Assertion failed: " << #cond << " at " << __FILE__ << ":" << __LINE__;     \
            throw std::runtime_error(_ss.str());                                               \
        }                                                                                      \
    } while(false)

    void writeTextFile(const fs::path& path, const std::string& content)
    {
        fs::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(out.is_open());
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        ASSERT_TRUE(out.good());
    }

    void writeBinaryFile(const fs::path& path, const std::vector<std::uint8_t>& bytes)
    {
        fs::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(out.is_open());
        if(!bytes.empty())
            out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        ASSERT_TRUE(out.good());
    }

    std::vector<std::uint8_t> readBinaryFile(const fs::path& path)
    {
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        ASSERT_TRUE(in.is_open());
        const auto size = static_cast<size_t>(in.tellg());
        std::vector<std::uint8_t> buf(size);
        in.seekg(0);
        if(size > 0)
            in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(size));
        return buf;
    }

    std::uint32_t crc32Update(std::uint32_t crc, const std::uint8_t* data, size_t len)
    {
        crc = ~crc;
        for(size_t i = 0; i < len; ++i)
        {
            crc ^= data[i];
            for(int bit = 0; bit < 8; ++bit)
                crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
        return ~crc;
    }

    void appendBE32(std::vector<std::uint8_t>& out, std::uint32_t v)
    {
        out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFF));
        out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFF));
        out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFF));
        out.push_back(static_cast<std::uint8_t>(v & 0xFF));
    }

    void appendLE32(std::vector<std::uint8_t>& out, std::uint32_t v)
    {
        out.push_back(static_cast<std::uint8_t>(v & 0xFF));
        out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFF));
        out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFF));
        out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFF));
    }

    void appendPngChunk(std::vector<std::uint8_t>& out,
                        const char tag[4],
                        const std::vector<std::uint8_t>& payload)
    {
        appendBE32(out, static_cast<std::uint32_t>(payload.size()));
        const size_t tagPos = out.size();
        out.insert(out.end(), tag, tag + 4);
        out.insert(out.end(), payload.begin(), payload.end());
        const std::uint32_t crc = crc32Update(0, out.data() + tagPos, 4 + payload.size());
        appendBE32(out, crc);
    }

    std::vector<std::uint8_t> buildMinimalPngBytes(std::uint32_t width,
                                                   std::uint32_t height,
                                                   const std::vector<std::uint8_t>& rgba)
    {
        std::vector<std::uint8_t> out = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };

        std::vector<std::uint8_t> ihdr;
        appendBE32(ihdr, width);
        appendBE32(ihdr, height);
        ihdr.push_back(8); // bit depth
        ihdr.push_back(6); // RGBA
        ihdr.push_back(0); // compression
        ihdr.push_back(0); // filter
        ihdr.push_back(0); // interlace
        appendPngChunk(out, "IHDR", ihdr);

        std::vector<std::uint8_t> raw;
        raw.reserve(height * (1 + width * 4));
        for(std::uint32_t y = 0; y < height; ++y)
        {
            raw.push_back(0); // filter type 0
            const size_t rowOffset = static_cast<size_t>(y) * width * 4;
            raw.insert(raw.end(), rgba.begin() + rowOffset, rgba.begin() + rowOffset + width * 4);
        }

        // Uncompressed zlib stream (supports raw <= 65535 bytes)
        std::vector<std::uint8_t> zlibData;
        zlibData.push_back(0x78);
        zlibData.push_back(0x01);
        zlibData.push_back(0x01); // BFINAL=1, BTYPE=00 (stored)
        const std::uint16_t len = static_cast<std::uint16_t>(raw.size());
        const std::uint16_t nlen = static_cast<std::uint16_t>(~len);
        zlibData.push_back(static_cast<std::uint8_t>(len & 0xFF));
        zlibData.push_back(static_cast<std::uint8_t>((len >> 8) & 0xFF));
        zlibData.push_back(static_cast<std::uint8_t>(nlen & 0xFF));
        zlibData.push_back(static_cast<std::uint8_t>((nlen >> 8) & 0xFF));
        zlibData.insert(zlibData.end(), raw.begin(), raw.end());

        // Adler32
        std::uint32_t s1 = 1, s2 = 0;
        for(std::uint8_t b : raw)
        {
            s1 = (s1 + b) % 65521u;
            s2 = (s2 + s1) % 65521u;
        }
        appendBE32(zlibData, (s2 << 16) | s1);

        appendPngChunk(out, "IDAT", zlibData);
        appendPngChunk(out, "IEND", {});
        return out;
    }

    void writeTga(const fs::path& path,
                  std::uint16_t width,
                  std::uint16_t height,
                  const std::vector<std::uint8_t>& rgba)
    {
        std::vector<std::uint8_t> bytes(18 + width * height * 4, 0);
        bytes[2] = 2; // uncompressed true-color
        bytes[12] = static_cast<std::uint8_t>(width & 0xFF);
        bytes[13] = static_cast<std::uint8_t>((width >> 8) & 0xFF);
        bytes[14] = static_cast<std::uint8_t>(height & 0xFF);
        bytes[15] = static_cast<std::uint8_t>((height >> 8) & 0xFF);
        bytes[16] = 32;   // 32 bpp
        bytes[17] = 0x28; // top-left origin + 8 alpha bits

        for(size_t i = 0; i < static_cast<size_t>(width) * height; ++i)
        {
            bytes[18 + i * 4 + 0] = rgba[i * 4 + 2]; // B
            bytes[18 + i * 4 + 1] = rgba[i * 4 + 1]; // G
            bytes[18 + i * 4 + 2] = rgba[i * 4 + 0]; // R
            bytes[18 + i * 4 + 3] = rgba[i * 4 + 3]; // A
        }
        writeBinaryFile(path, bytes);
    }

    template <typename T>
    size_t appendBinTyped(std::vector<std::uint8_t>& bin, const std::vector<T>& items)
    {
        while(bin.size() % 4 != 0)
            bin.push_back(0);
        const size_t offset = bin.size();
        const size_t byteLen = items.size() * sizeof(T);
        if(byteLen > 0)
        {
            const auto* raw = reinterpret_cast<const std::uint8_t*>(items.data());
            bin.insert(bin.end(), raw, raw + byteLen);
        }
        while(bin.size() % 4 != 0)
            bin.push_back(0);
        return offset;
    }

    std::vector<std::uint8_t> buildGlb(const std::string& jsonStr,
                                       const std::vector<std::uint8_t>& binData)
    {
        std::vector<std::uint8_t> jsonPadded(jsonStr.begin(), jsonStr.end());
        while(jsonPadded.size() % 4 != 0)
            jsonPadded.push_back(' ');

        std::vector<std::uint8_t> binPadded = binData;
        while(binPadded.size() % 4 != 0)
            binPadded.push_back(0);

        const std::uint32_t totalLen = static_cast<std::uint32_t>(
            12 + 8 + jsonPadded.size() + 8 + binPadded.size());

        std::vector<std::uint8_t> out;
        out.reserve(totalLen);
        appendLE32(out, 0x46546C67u); // "glTF"
        appendLE32(out, 2u);
        appendLE32(out, totalLen);

        appendLE32(out, static_cast<std::uint32_t>(jsonPadded.size()));
        appendLE32(out, 0x4E4F534Au); // "JSON"
        out.insert(out.end(), jsonPadded.begin(), jsonPadded.end());

        appendLE32(out, static_cast<std::uint32_t>(binPadded.size()));
        appendLE32(out, 0x004E4942u); // "BIN\0"
        out.insert(out.end(), binPadded.begin(), binPadded.end());
        return out;
    }

    bool subMeshHasElement(const Ogre::SubMesh* sm, Ogre::VertexElementSemantic semantic)
    {
        if(!sm || sm->mVao[Ogre::VpNormal].empty())
            return false;
        const auto* vao = sm->mVao[Ogre::VpNormal].front();
        for(const auto* vbo : vao->getVertexBuffers())
        {
            for(const auto& el : vbo->getVertexElements())
            {
                if(el.mSemantic == semantic)
                    return true;
            }
        }
        return false;
    }

    Ogre::SceneNode* findChildNodeRecursive(Ogre::SceneNode* root, const std::string& targetName)
    {
        if(!root)
            return nullptr;
        if(root->getName() == targetName)
            return root;
        auto it = root->getChildIterator();
        while(it.hasMoreElements())
        {
            if(auto* childSn = dynamic_cast<Ogre::SceneNode*>(it.getNext()))
            {
                if(auto* found = findChildNodeRecursive(childSn, targetName))
                    return found;
            }
        }
        return nullptr;
    }

    Ogre::TagPoint* findTagPointInSubtree(Ogre::SceneNode* node, const std::string& targetName)
    {
        if(!node)
            return nullptr;
        if(auto* tp = dynamic_cast<Ogre::TagPoint*>(node))
        {
            if(tp->getName() == targetName)
                return tp;
        }
        auto it = node->getChildIterator();
        while(it.hasMoreElements())
        {
            if(auto* childSn = dynamic_cast<Ogre::SceneNode*>(it.getNext()))
            {
                if(auto* found = findTagPointInSubtree(childSn, targetName))
                    return found;
            }
        }
        return nullptr;
    }

    Ogre::TagPoint* findTagPointRecursive(Ogre::SkeletonInstance* skelInst, const std::string& targetName)
    {
        if(!skelInst)
            return nullptr;
        for(size_t i = 0; i < skelInst->getNumBones(); ++i)
        {
            Ogre::Bone* bone = skelInst->getBone(i);
            for(Ogre::TagPoint* tp : bone->getTagPoints())
            {
                if(auto* found = findTagPointInSubtree(tp, targetName))
                    return found;
            }
        }
        return nullptr;
    }

    Ogre::HlmsPbs* getPbs()
    {
        return dynamic_cast<Ogre::HlmsPbs*>(
            Ogre::Root::getSingleton().getHlmsManager()->getHlms(Ogre::HLMS_PBS));
    }

    // -------------------------------------------------------------------------
    // Test Cases
    // -------------------------------------------------------------------------

    void testPluginAndMetadata(OgreAssimpSamples::OgreSampleContext& ctx)
    {
        std::cout << "[Test 1] Plugin loading, ABI cookie, extensions, Assimp version...\n";

        ctx.root->loadPlugin(OGRE_ASSIMP_PLUGIN_PATH, false, nullptr);
        auto* accessor = Ogre_Assimp::assimpPluginAccessor::findPlugin();
        ASSERT_TRUE(accessor != nullptr);
        ASSERT_TRUE(accessor->getLoader() != nullptr);

        const auto exts = Ogre_Assimp::AssimpLoader::getSupportedExtensions();
        ASSERT_TRUE(!exts.empty());
        ASSERT_TRUE(std::find(exts.begin(), exts.end(), "obj") != exts.end());
        ASSERT_TRUE(std::find(exts.begin(), exts.end(), "gltf") != exts.end());
        ASSERT_TRUE(std::find(exts.begin(), exts.end(), "glb") != exts.end());
        ASSERT_TRUE(std::find(exts.begin(), exts.end(), "ply") != exts.end());

        const std::string ver = Ogre_Assimp::AssimpLoader::getAssimpVersion();
        ASSERT_TRUE(!ver.empty());
        std::cout << "  Assimp version: " << ver << " (" << exts.size() << " supported extensions)\n";
    }

    void testErrorHandling(OgreAssimpSamples::OgreSampleContext& /*ctx*/)
    {
        std::cout << "[Test 2] Error handling on missing/corrupt inputs...\n";
        Ogre_Assimp::AssimpLoader loader;
        Ogre_Assimp::AssimpLoaderOptions quiet;
        quiet.params = Ogre_Assimp::AssimpLoaderOptions::LP_QUIET_MODE;

        {
            auto adapter = loader.loadFromFileSystem("nonexistent_missing_model_xyz.obj", quiet);
            ASSERT_TRUE(!adapter.isOk());
            ASSERT_TRUE(!adapter.getLastError().empty());
        }

        bool threw = false;
        try
        {
            loader.loadManagedFromFileSystem("nonexistent_missing_model_xyz.obj", quiet);
        }
        catch(const Ogre_Assimp::LoadingError&)
        {
            threw = true;
        }
        ASSERT_TRUE(threw);

        {
            auto memEmpty = loader.loadFromMemory(nullptr, 0, "glb", "empty", quiet);
            ASSERT_TRUE(!memEmpty.isOk());
            ASSERT_TRUE(!memEmpty.getLastError().empty());

            const char* garbage = "NOT_A_VALID_GLTF_ASSET";
            auto memBad = loader.loadFromMemory(garbage, std::strlen(garbage), "gltf", "bad", quiet);
            ASSERT_TRUE(!memBad.isOk());
        }
    }

    void testMultiMaterialObjAndTextures(OgreAssimpSamples::OgreSampleContext& ctx, const fs::path& workDir)
    {
        std::cout << "[Test 3] Multi-material OBJ + MTL + texture + missing texture fallback...\n";
        const fs::path objDir = workDir / "obj_test";

        std::vector<std::uint8_t> rgba(4 * 4 * 4, 255);
        for(size_t i = 0; i < 16; ++i)
        {
            rgba[i * 4 + 0] = static_cast<std::uint8_t>(i * 15);
            rgba[i * 4 + 1] = 200;
            rgba[i * 4 + 2] = 60;
            rgba[i * 4 + 3] = 255;
        }
        writeTga(objDir / "checker.tga", 4, 4, rgba);

        writeTextFile(objDir / "multi.mtl",
            "newmtl mat_textured\n"
            "Kd 0.9 0.9 0.9\n"
            "Ks 0.4 0.4 0.4\n"
            "Ns 64.0\n"
            "map_Kd checker.tga\n\n"
            "newmtl mat_missing_tex\n"
            "Kd 0.2 0.6 0.9\n"
            "map_Kd nonexistent_missing_tex.png\n");

        writeTextFile(objDir / "multi.obj",
            "mtllib multi.mtl\n"
            "v 0 0 0\n"
            "v 1 0 0\n"
            "v 0 1 0\n"
            "v 2 0 0\n"
            "v 2 1 0\n"
            "vt 0 0\n"
            "vt 2 0\n"
            "vt 0 2\n"
            "vt 2 2\n"
            "vn 0 0 1\n"
            "usemtl mat_textured\n"
            "f 1/1/1 2/2/1 3/3/1\n"
            "usemtl mat_missing_tex\n"
            "f 2/2/1 4/4/1 5/3/1\n");

        Ogre_Assimp::AssimpLoader loader;
        auto asset = loader.loadManagedFromFileSystem((objDir / "multi.obj").string());
        ASSERT_TRUE(asset.isOk());

        auto instance = asset.instantiate(ctx.sceneMgr->getRootSceneNode(), ctx.sceneMgr);
        ASSERT_TRUE(!instance.getItems().empty());

        bool foundTextured = false;
        bool foundFallback = false;
        for(Ogre::Item* item : instance.getItems())
        {
            for(size_t i = 0; i < item->getNumSubItems(); ++i)
            {
                auto* db = dynamic_cast<Ogre::HlmsPbsDatablock*>(item->getSubItem(i)->getDatablock());
                ASSERT_TRUE(db != nullptr);
                if(db->getTexture(Ogre::PBSM_DIFFUSE) != nullptr)
                {
                    foundTextured = true;
                    const auto* sb = db->getSamplerblock(Ogre::PBSM_DIFFUSE);
                    ASSERT_TRUE(sb != nullptr);
                    ASSERT_TRUE(sb->mU == Ogre::TAM_WRAP);
                }
                else
                {
                    foundFallback = true;
                    ASSERT_TRUE(std::abs(db->getDiffuse().z - 0.9f) < 0.05f);
                }
            }
        }
        ASSERT_TRUE(foundTextured && foundFallback);
        ASSERT_TRUE(ctx.root->renderOneFrame());
    }

    void testPlyVertexColorsAndSmoothing(OgreAssimpSamples::OgreSampleContext& ctx, const fs::path& workDir)
    {
        std::cout << "[Test 4] PLY vertex colors (VES_DIFFUSE) + smooth normals (maxEdgeAngle)...\n";
        const fs::path plyPath = workDir / "ply_test" / "colored.ply";

        writeTextFile(plyPath,
            "ply\n"
            "format ascii 1.0\n"
            "element vertex 4\n"
            "property float x\n"
            "property float y\n"
            "property float z\n"
            "property uchar red\n"
            "property uchar green\n"
            "property uchar blue\n"
            "element face 2\n"
            "property list uchar int vertex_indices\n"
            "end_header\n"
            "0 0 0 255 0 0\n"
            "1 0 0 0 255 0\n"
            "0 1 0 0 0 255\n"
            "1 1 0.3 255 255 0\n"
            "3 0 1 2\n"
            "3 1 3 2\n");

        Ogre_Assimp::AssimpLoader loader;
        Ogre_Assimp::AssimpLoaderOptions opts;
        opts.maxEdgeAngle = 80.0f;

        auto asset = loader.loadManagedFromFileSystem(plyPath.string(), opts);
        ASSERT_TRUE(asset.isOk());

        auto instance = asset.instantiate(ctx.sceneMgr->getRootSceneNode(), ctx.sceneMgr);
        ASSERT_TRUE(!instance.getItems().empty());

        const auto* mesh = instance.getItems().front()->getMesh().get();
        ASSERT_TRUE(mesh != nullptr && mesh->getNumSubMeshes() == 1);
        ASSERT_TRUE(subMeshHasElement(mesh->getSubMesh(0), Ogre::VES_DIFFUSE));
        ASSERT_TRUE(subMeshHasElement(mesh->getSubMesh(0), Ogre::VES_NORMAL));
        ASSERT_TRUE(ctx.root->renderOneFrame());
    }

    void testPbrGltfFeatures(OgreAssimpSamples::OgreSampleContext& ctx, const fs::path& workDir)
    {
        std::cout << "[Test 5] PBR glTF (MR channels, tangent gen, _noNormalMap, MASK, BLEND, unlit)...\n";
        const fs::path pbrDir = workDir / "pbr_gltf";

        // Build valid PNG files
        std::vector<std::uint8_t> albedoPx(2 * 2 * 4);
        std::vector<std::uint8_t> mrPx(2 * 2 * 4);
        std::vector<std::uint8_t> normalPx(2 * 2 * 4);
        for(size_t i = 0; i < 4; ++i)
        {
            albedoPx[i * 4 + 0] = 220;
            albedoPx[i * 4 + 1] = 180;
            albedoPx[i * 4 + 2] = 140;
            albedoPx[i * 4 + 3] = (i % 2 == 0) ? 255 : 40;

            mrPx[i * 4 + 0] = 255; // R unused
            mrPx[i * 4 + 1] = 180; // G = roughness
            mrPx[i * 4 + 2] = 255; // B = metallic
            mrPx[i * 4 + 3] = 255;

            normalPx[i * 4 + 0] = 128;
            normalPx[i * 4 + 1] = 128;
            normalPx[i * 4 + 2] = 255;
            normalPx[i * 4 + 3] = 255;
        }
        writeBinaryFile(pbrDir / "albedo.png", buildMinimalPngBytes(2, 2, albedoPx));
        writeBinaryFile(pbrDir / "mr.png", buildMinimalPngBytes(2, 2, mrPx));
        writeBinaryFile(pbrDir / "normal.png", buildMinimalPngBytes(2, 2, normalPx));

        // Build geometry binary buffer
        std::vector<std::uint8_t> bin;
        const std::vector<std::uint16_t> indices = { 0, 1, 2 };
        const std::vector<float> pos = { 0, 0, 0, 1, 0, 0, 0, 1, 0 };
        const std::vector<float> norm = { 0, 0, 1, 0, 0, 1, 0, 0, 1 };
        const std::vector<float> uv = { 0, 0, 1, 0, 0, 1 };

        const size_t offIdx = appendBinTyped(bin, indices);
        const size_t offPos = appendBinTyped(bin, pos);
        const size_t offNorm = appendBinTyped(bin, norm);
        const size_t offUv = appendBinTyped(bin, uv);
        writeBinaryFile(pbrDir / "pbr.bin", bin);

        std::ostringstream js;
        js << "{\n"
           << "  \"asset\": { \"version\": \"2.0\" },\n"
           << "  \"extensionsUsed\": [\"KHR_materials_unlit\"],\n"
           << "  \"buffers\": [{ \"uri\": \"pbr.bin\", \"byteLength\": " << bin.size() << " }],\n"
           << "  \"bufferViews\": [\n"
           << "    { \"buffer\": 0, \"byteOffset\": " << offIdx << ", \"byteLength\": 6 },\n"
           << "    { \"buffer\": 0, \"byteOffset\": " << offPos << ", \"byteLength\": 36 },\n"
           << "    { \"buffer\": 0, \"byteOffset\": " << offNorm << ", \"byteLength\": 36 },\n"
           << "    { \"buffer\": 0, \"byteOffset\": " << offUv << ", \"byteLength\": 24 }\n"
           << "  ],\n"
           << "  \"accessors\": [\n"
           << "    { \"bufferView\": 0, \"componentType\": 5123, \"count\": 3, \"type\": \"SCALAR\" },\n"
           << "    { \"bufferView\": 1, \"componentType\": 5126, \"count\": 3, \"type\": \"VEC3\", \"min\": [0,0,0], \"max\": [1,1,0] },\n"
           << "    { \"bufferView\": 2, \"componentType\": 5126, \"count\": 3, \"type\": \"VEC3\" },\n"
           << "    { \"bufferView\": 3, \"componentType\": 5126, \"count\": 3, \"type\": \"VEC2\" }\n"
           << "  ],\n"
           << "  \"images\": [\n"
           << "    { \"uri\": \"albedo.png\" },\n"
           << "    { \"uri\": \"mr.png\" },\n"
           << "    { \"uri\": \"normal.png\" }\n"
           << "  ],\n"
           << "  \"textures\": [\n"
           << "    { \"source\": 0 },\n"
           << "    { \"source\": 1 },\n"
           << "    { \"source\": 2 }\n"
           << "  ],\n"
           << "  \"materials\": [\n"
           << "    {\n"
           << "      \"name\": \"pbr_full\",\n"
           << "      \"pbrMetallicRoughness\": {\n"
           << "        \"baseColorFactor\": [0.9, 0.8, 0.7, 1.0],\n"
           << "        \"baseColorTexture\": { \"index\": 0 },\n"
           << "        \"metallicFactor\": 0.85,\n"
           << "        \"roughnessFactor\": 0.45,\n"
           << "        \"metallicRoughnessTexture\": { \"index\": 1 }\n"
           << "      },\n"
           << "      \"normalTexture\": { \"index\": 2 },\n"
           << "      \"emissiveFactor\": [0.1, 0.2, 0.3],\n"
           << "      \"doubleSided\": true\n"
           << "    },\n"
           << "    {\n"
           << "      \"name\": \"mask_nomap_test\",\n"
           << "      \"pbrMetallicRoughness\": { \"baseColorTexture\": { \"index\": 0 } },\n"
           << "      \"normalTexture\": { \"index\": 2 },\n"
           << "      \"alphaMode\": \"MASK\",\n"
           << "      \"alphaCutoff\": 0.4\n"
           << "    },\n"
           << "    {\n"
           << "      \"name\": \"blend_mat\",\n"
           << "      \"pbrMetallicRoughness\": { \"baseColorFactor\": [0.3, 0.5, 0.9, 0.45] },\n"
           << "      \"alphaMode\": \"BLEND\"\n"
           << "    },\n"
           << "    {\n"
           << "      \"name\": \"unlit_mat\",\n"
           << "      \"pbrMetallicRoughness\": { \"baseColorFactor\": [0.2, 0.8, 0.4, 1.0] },\n"
           << "      \"extensions\": { \"KHR_materials_unlit\": {} }\n"
           << "    }\n"
           << "  ],\n"
           << "  \"meshes\": [\n"
           << "    { \"primitives\": [{ \"attributes\": { \"POSITION\": 1, \"NORMAL\": 2, \"TEXCOORD_0\": 3 }, \"indices\": 0, \"material\": 0 }] },\n"
           << "    { \"primitives\": [{ \"attributes\": { \"POSITION\": 1, \"NORMAL\": 2 }, \"indices\": 0, \"material\": 1 }] },\n"
           << "    { \"primitives\": [{ \"attributes\": { \"POSITION\": 1, \"NORMAL\": 2, \"TEXCOORD_0\": 3 }, \"indices\": 0, \"material\": 2 }] },\n"
           << "    { \"primitives\": [{ \"attributes\": { \"POSITION\": 1, \"NORMAL\": 2 }, \"indices\": 0, \"material\": 3 }] }\n"
           << "  ],\n"
           << "  \"nodes\": [\n"
           << "    { \"name\": \"n0\", \"mesh\": 0 },\n"
           << "    { \"name\": \"n1\", \"mesh\": 1, \"translation\": [2, 0, 0] },\n"
           << "    { \"name\": \"n2\", \"mesh\": 2, \"translation\": [4, 0, 0] },\n"
           << "    { \"name\": \"n3\", \"mesh\": 3, \"translation\": [6, 0, 0] }\n"
           << "  ],\n"
           << "  \"scenes\": [{ \"nodes\": [0, 1, 2, 3] }],\n"
           << "  \"scene\": 0\n"
           << "}\n";

        writeTextFile(pbrDir / "pbr.gltf", js.str());

        Ogre_Assimp::AssimpLoader loader;
        Ogre_Assimp::AssimpLoaderOptions opts;
        // Override WITHOUT aiProcess_CalcTangentSpace so modelConverter exercises Lengyel tangent generation
        // Flags match aiProcess_Triangulate (0x8) | aiProcess_SortByPType (0x8000) | aiProcess_FlipUVs (0x800000)
        opts.overridePostProcessSteps = true;
        opts.postProcessSteps = 0x8u | 0x8000u | 0x800000u;

        auto adapter = loader.loadFromFileSystem((pbrDir / "pbr.gltf").string(), opts);
        ASSERT_TRUE(adapter.isOk());
        ASSERT_TRUE(adapter.getDatablockCount() >= 4);

        auto* db0 = dynamic_cast<Ogre::HlmsPbsDatablock*>(adapter.getDatablock(0));
        auto* db1 = dynamic_cast<Ogre::HlmsPbsDatablock*>(adapter.getDatablock(1));
        auto* db2 = dynamic_cast<Ogre::HlmsPbsDatablock*>(adapter.getDatablock(2));
        auto* db3 = dynamic_cast<Ogre::HlmsPbsDatablock*>(adapter.getDatablock(3));
        ASSERT_TRUE(db0 && db1 && db2 && db3);

        ASSERT_TRUE(db0->getWorkflow() == Ogre::HlmsPbsDatablock::MetallicWorkflow);
        ASSERT_TRUE(db0->getTexture(Ogre::PBSM_ROUGHNESS) != nullptr);
        ASSERT_TRUE(db0->getTexture(Ogre::PBSM_METALLIC) != nullptr);
        ASSERT_TRUE(db0->getTexture(Ogre::PBSM_ROUGHNESS) != db0->getTexture(Ogre::PBSM_METALLIC));
        ASSERT_TRUE(db0->getTexture(Ogre::PBSM_NORMAL) != nullptr);
        ASSERT_TRUE(db0->getTwoSidedLighting());
        ASSERT_TRUE(db0->getEmissive().z > 0.25f);

        ASSERT_TRUE(db1->getAlphaTest() == Ogre::CMPF_GREATER_EQUAL);
        ASSERT_TRUE(std::abs(db1->getAlphaTestThreshold() - 0.4f) < 0.02f);

        ASSERT_TRUE(db2->getTransparencyMode() == Ogre::HlmsPbsDatablock::Transparent);
        ASSERT_TRUE(std::abs(db2->getTransparency() - 0.45f) < 0.05f);

        ASSERT_TRUE(db3->getDiffuse() == Ogre::Vector3::ZERO);
        ASSERT_TRUE(std::abs(db3->getEmissive().y - 0.8f) < 0.05f);

        // Instantiate under a temporary SceneNode and verify tangents + _noNormalMap clone
        Ogre::SceneNode* testRoot = ctx.sceneMgr->getRootSceneNode()->createChildSceneNode();
        adapter.loadMainScene(testRoot, ctx.sceneMgr);

        // Check n0 has generated VET_FLOAT4 tangents
        Ogre::SceneNode* n0 = findChildNodeRecursive(testRoot, "n0");
        ASSERT_TRUE(n0 != nullptr && n0->numAttachedObjects() == 1);
        auto* item0 = dynamic_cast<Ogre::Item*>(n0->getAttachedObject(0));
        ASSERT_TRUE(item0 != nullptr);
        ASSERT_TRUE(subMeshHasElement(item0->getMesh()->getSubMesh(0), Ogre::VES_TANGENT));

        // Check n1 (no UVs) received a _noNormalMap datablock clone without normal map
        Ogre::SceneNode* n1 = findChildNodeRecursive(testRoot, "n1");
        ASSERT_TRUE(n1 != nullptr && n1->numAttachedObjects() == 1);
        auto* item1 = dynamic_cast<Ogre::Item*>(n1->getAttachedObject(0));
        ASSERT_TRUE(item1 != nullptr);
        auto* sub1Db = dynamic_cast<Ogre::HlmsPbsDatablock*>(item1->getSubItem(0)->getDatablock());
        ASSERT_TRUE(sub1Db != nullptr);
        ASSERT_TRUE(sub1Db->getTexture(Ogre::PBSM_NORMAL) == nullptr);
        ASSERT_TRUE(sub1Db != db1);

        ASSERT_TRUE(ctx.root->renderOneFrame());
        // Verify HlmsPbs accepted the adapted datablock without falling back to default
        ASSERT_TRUE(item1->getSubItem(0)->getDatablock() == sub1Db);
        ASSERT_TRUE(sub1Db->getTexture(Ogre::PBSM_DIFFUSE) == nullptr);

        // Cleanup unmanaged adapter scene (destroy Items first, then descendant SceneNodes bottom-up)
        std::vector<Ogre::Item*> itemsToDestroy;
        std::vector<Ogre::SceneNode*> descendantNodes;
        auto collectSubtree = [&](auto&& self, Ogre::SceneNode* node, bool isRoot) -> void {
            if(!node)
                return;
            if(!isRoot)
                descendantNodes.push_back(node);

            auto objIt = node->getAttachedObjectIterator();
            while(objIt.hasMoreElements())
            {
                if(auto* item = dynamic_cast<Ogre::Item*>(objIt.getNext()))
                    itemsToDestroy.push_back(item);
            }

            auto childIt = node->getChildIterator();
            while(childIt.hasMoreElements())
            {
                if(auto* childSn = dynamic_cast<Ogre::SceneNode*>(childIt.getNext()))
                    self(self, childSn, false);
            }
        };
        collectSubtree(collectSubtree, testRoot, true);

        for(Ogre::Item* item : itemsToDestroy)
            ctx.sceneMgr->destroyItem(item);
        for(auto it = descendantNodes.rbegin(); it != descendantNodes.rend(); ++it)
            ctx.sceneMgr->destroySceneNode(*it);
        ctx.sceneMgr->destroySceneNode(testRoot);
        adapter.releaseResources();
    }

    void testSkinnedAnimatedAndTagPointGltf(OgreAssimpSamples::OgreSampleContext& ctx, const fs::path& workDir)
    {
        std::cout << "[Test 6] Skinned + animated glTF (non-bone ancestor, zero-scale key, TagPoint, speed/cut)...\n";
        const fs::path animDir = workDir / "skinned_gltf";

        std::vector<std::uint8_t> bin;
        const std::vector<std::uint16_t> idx = { 0, 1, 2 };
        const std::vector<float> pos = { 0, 0, 0, 1, 0, 0, 0, 1, 0 };
        const std::vector<float> norm = { 0, 0, 1, 0, 0, 1, 0, 0, 1 };
        const std::vector<std::uint8_t> joints = { 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 };
        const std::vector<float> weights = {
            1, 0, 0, 0,
            0.5f, 0.5f, 0, 0,
            0, 1, 0, 0
        };
        // Column-major 4x4 IBMs matching RootGroup(+2,0,0) -> Bone0(0,0,0) -> Bone1(0,1,0)
        const std::vector<float> ibms = {
            // IBM 0 = translate(-2, 0, 0)
            1, 0, 0, 0,
            0, 1, 0, 0,
            0, 0, 1, 0,
            -2, 0, 0, 1,
            // IBM 1 = translate(-2, -1, 0)
            1, 0, 0, 0,
            0, 1, 0, 0,
            0, 0, 1, 0,
            -2, -1, 0, 1
        };
        const std::vector<float> timesB1 = { 0.0f, 0.5f, 1.0f, 2.0f, 4.0f };
        const std::vector<float> transB1 = {
            0.0f, 1.0f, 0.0f,
            1.5f, 2.0f, 0.0f,
            3.0f, 1.0f, 0.0f,
            3.0f, 1.0f, 0.0f,
            3.0f, 1.0f, 0.0f
        };
        const std::vector<float> timesB0 = { 0.0f, 0.5f, 1.0f };
        const std::vector<float> scaleB0 = {
            1.0f, 1.0f, 1.0f,
            0.0f, 0.0f, 0.0f, // Zero-scale keyframe NaN-safety test
            1.0f, 1.0f, 1.0f
        };

        const size_t oIdx = appendBinTyped(bin, idx);
        const size_t oPos = appendBinTyped(bin, pos);
        const size_t oNorm = appendBinTyped(bin, norm);
        const size_t oJoints = appendBinTyped(bin, joints);
        const size_t oWeights = appendBinTyped(bin, weights);
        const size_t oIbm = appendBinTyped(bin, ibms);
        const size_t oTB1 = appendBinTyped(bin, timesB1);
        const size_t oTrB1 = appendBinTyped(bin, transB1);
        const size_t oTB0 = appendBinTyped(bin, timesB0);
        const size_t oScB0 = appendBinTyped(bin, scaleB0);
        writeBinaryFile(animDir / "skin.bin", bin);

        std::ostringstream js;
        js << "{\n"
           << "  \"asset\": { \"version\": \"2.0\" },\n"
           << "  \"buffers\": [{ \"uri\": \"skin.bin\", \"byteLength\": " << bin.size() << " }],\n"
           << "  \"bufferViews\": [\n"
           << "    { \"buffer\": 0, \"byteOffset\": " << oIdx << ", \"byteLength\": 6 },\n"
           << "    { \"buffer\": 0, \"byteOffset\": " << oPos << ", \"byteLength\": 36 },\n"
           << "    { \"buffer\": 0, \"byteOffset\": " << oNorm << ", \"byteLength\": 36 },\n"
           << "    { \"buffer\": 0, \"byteOffset\": " << oJoints << ", \"byteLength\": 12 },\n"
           << "    { \"buffer\": 0, \"byteOffset\": " << oWeights << ", \"byteLength\": 48 },\n"
           << "    { \"buffer\": 0, \"byteOffset\": " << oIbm << ", \"byteLength\": 128 },\n"
           << "    { \"buffer\": 0, \"byteOffset\": " << oTB1 << ", \"byteLength\": 20 },\n"
           << "    { \"buffer\": 0, \"byteOffset\": " << oTrB1 << ", \"byteLength\": 60 },\n"
           << "    { \"buffer\": 0, \"byteOffset\": " << oTB0 << ", \"byteLength\": 12 },\n"
           << "    { \"buffer\": 0, \"byteOffset\": " << oScB0 << ", \"byteLength\": 36 }\n"
           << "  ],\n"
           << "  \"accessors\": [\n"
           << "    { \"bufferView\": 0, \"componentType\": 5123, \"count\": 3, \"type\": \"SCALAR\" },\n"
           << "    { \"bufferView\": 1, \"componentType\": 5126, \"count\": 3, \"type\": \"VEC3\", \"min\": [0,0,0], \"max\": [1,1,0] },\n"
           << "    { \"bufferView\": 2, \"componentType\": 5126, \"count\": 3, \"type\": \"VEC3\" },\n"
           << "    { \"bufferView\": 3, \"componentType\": 5121, \"count\": 3, \"type\": \"VEC4\" },\n"
           << "    { \"bufferView\": 4, \"componentType\": 5126, \"count\": 3, \"type\": \"VEC4\" },\n"
           << "    { \"bufferView\": 5, \"componentType\": 5126, \"count\": 2, \"type\": \"MAT4\" },\n"
           << "    { \"bufferView\": 6, \"componentType\": 5126, \"count\": 5, \"type\": \"SCALAR\", \"min\": [0.0], \"max\": [4.0] },\n"
           << "    { \"bufferView\": 7, \"componentType\": 5126, \"count\": 5, \"type\": \"VEC3\" },\n"
           << "    { \"bufferView\": 8, \"componentType\": 5126, \"count\": 3, \"type\": \"SCALAR\", \"min\": [0.0], \"max\": [1.0] },\n"
           << "    { \"bufferView\": 9, \"componentType\": 5126, \"count\": 3, \"type\": \"VEC3\" }\n"
           << "  ],\n"
           << "  \"materials\": [{ \"name\": \"skin_mat\", \"pbrMetallicRoughness\": { \"baseColorFactor\": [0.8, 0.3, 0.3, 1.0] } }],\n"
           << "  \"meshes\": [\n"
           << "    { \"primitives\": [{ \"attributes\": { \"POSITION\": 1, \"NORMAL\": 2, \"JOINTS_0\": 3, \"WEIGHTS_0\": 4 }, \"indices\": 0, \"material\": 0 }] },\n"
           << "    { \"primitives\": [{ \"attributes\": { \"POSITION\": 1, \"NORMAL\": 2 }, \"indices\": 0, \"material\": 0 }] }\n"
           << "  ],\n"
           << "  \"skins\": [{ \"joints\": [1, 2], \"inverseBindMatrices\": 5 }],\n"
           << "  \"nodes\": [\n"
           << "    { \"name\": \"RootGroup\", \"children\": [1, 4], \"translation\": [2, 0, 0] },\n"
           << "    { \"name\": \"Bone0\", \"children\": [2] },\n"
           << "    { \"name\": \"Bone1\", \"children\": [3], \"translation\": [0, 1, 0] },\n"
           << "    { \"name\": \"RigidAttachment\", \"mesh\": 1, \"translation\": [0, 0.5, 0] },\n"
           << "    { \"name\": \"SkinnedBody\", \"mesh\": 0, \"skin\": 0 }\n"
           << "  ],\n"
           << "  \"animations\": [{\n"
           << "    \"name\": \"OrigAnim\",\n"
           << "    \"samplers\": [\n"
           << "      { \"input\": 6, \"output\": 7, \"interpolation\": \"LINEAR\" },\n"
           << "      { \"input\": 8, \"output\": 9, \"interpolation\": \"LINEAR\" }\n"
           << "    ],\n"
           << "    \"channels\": [\n"
           << "      { \"sampler\": 0, \"target\": { \"node\": 2, \"path\": \"translation\" } },\n"
           << "      { \"sampler\": 1, \"target\": { \"node\": 1, \"path\": \"scale\" } }\n"
           << "    ]\n"
           << "  }],\n"
           << "  \"scenes\": [{ \"nodes\": [0] }],\n"
           << "  \"scene\": 0\n"
           << "}\n";

        writeTextFile(animDir / "skin.gltf", js.str());

        Ogre_Assimp::AssimpLoader loader;

        // 1. Default options -> full 4s duration
        {
            auto adapterFull = loader.loadFromFileSystem((animDir / "skin.gltf").string());
            ASSERT_TRUE(adapterFull.isOk());
            auto skel = adapterFull.getSkeleton();
            ASSERT_TRUE(!skel.isNull());
            ASSERT_TRUE(skel->hasAnimation("OrigAnim"));
            ASSERT_TRUE(std::abs(skel->getAnimation("OrigAnim")->getLength() - 4.0f) < 0.05f);
            adapterFull.releaseResources();
        }

        // 2. LP_CUT_ANIMATION_WHERE_NO_FURTHER_CHANGE + speed 2.0 + customAnimationName
        Ogre_Assimp::AssimpLoaderOptions opts;
        opts.params = Ogre_Assimp::AssimpLoaderOptions::LP_CUT_ANIMATION_WHERE_NO_FURTHER_CHANGE;
        opts.animationSpeedModifier = 2.0f;
        opts.customAnimationName = "HeroRun";

        auto asset = loader.loadManagedFromFileSystem((animDir / "skin.gltf").string(), opts);
        ASSERT_TRUE(asset.isOk());
        auto instance = asset.instantiate(ctx.sceneMgr->getRootSceneNode(), ctx.sceneMgr);

        Ogre::Item* skinnedItem = nullptr;
        for(Ogre::Item* item : instance.getItems())
        {
            if(item && item->hasSkeleton())
            {
                skinnedItem = item;
                break;
            }
        }
        ASSERT_TRUE(skinnedItem != nullptr);

        Ogre::SkeletonInstance* skelInst = skinnedItem->getSkeletonInstance();
        ASSERT_TRUE(skelInst != nullptr);
        ASSERT_TRUE(skelInst->hasAnimation("HeroRun"));

        auto* anim = skelInst->getAnimation("HeroRun");
        ASSERT_TRUE(anim != nullptr);
        // Active keys end at t=1.0s; at 2x speed, trimmed duration == 0.5s
        ASSERT_TRUE(std::abs(anim->getDuration() - 0.5f) < 0.05f);

        anim->setEnabled(true);
        anim->setLoop(false);
        anim->setTime(0.0f);
        skelInst->update();
        ctx.sceneMgr->updateSceneGraph();
        ASSERT_TRUE(ctx.root->renderOneFrame());

        Ogre::TagPoint* tp = findTagPointRecursive(skelInst, "RigidAttachment");
        ASSERT_TRUE(tp != nullptr);
        const Ogre::Vector3 tpPosAtStart = tp->_getDerivedPosition();
        ASSERT_TRUE(std::isfinite(tpPosAtStart.x) && std::isfinite(tpPosAtStart.y) && std::isfinite(tpPosAtStart.z));

        // Advance past zero-scale point to mid/end of Bone1 motion
        anim->addTime(0.25f); // 0.5s original time -> Bone0 scale 0 (check no NaN!)
        skelInst->update();
        ctx.sceneMgr->updateSceneGraph();
        ASSERT_TRUE(ctx.root->renderOneFrame());
        const Ogre::Vector3 tpPosZeroScale = tp->_getDerivedPosition();
        ASSERT_TRUE(std::isfinite(tpPosZeroScale.x) && std::isfinite(tpPosZeroScale.y) && std::isfinite(tpPosZeroScale.z));

        anim->addTime(0.25f); // end -> Bone0 back to (1,1,1), Bone1 moved +3 along X!
        skelInst->update();
        ctx.sceneMgr->updateSceneGraph();
        ASSERT_TRUE(ctx.root->renderOneFrame());
        const Ogre::Vector3 tpPosEnd = tp->_getDerivedPosition();
        ASSERT_TRUE(std::isfinite(tpPosEnd.x) && std::isfinite(tpPosEnd.y) && std::isfinite(tpPosEnd.z));
        ASSERT_TRUE(tpPosEnd.distance(tpPosAtStart) > 2.0f);
    }

    void testResourceGroupAndMemoryAssets(OgreAssimpSamples::OgreSampleContext& ctx)
    {
        std::cout << "[Test 7] ResourceGroupManager (gltfFiles.zip: CesiumMan.glb, BrainStem.glb) & loadFromMemory...\n";
        const fs::path mediaDir = fs::path(OGRE_ASSIMP_SOURCE_ROOT) / "_scratch" / "Ogre_glTF" / "Media";
        const fs::path gltfZip = mediaDir / "gltfFiles.zip";
        if(!fs::exists(gltfZip))
        {
            std::cout << "  Skipped gltfFiles.zip subtests (reference archive not present)\n";
            return;
        }

        auto& rgm = Ogre::ResourceGroupManager::getSingleton();
        rgm.addResourceLocation(gltfZip.string(), "Zip", "TestAssets");
        rgm.initialiseResourceGroup("TestAssets", true);

        Ogre_Assimp::AssimpLoader loader;
        Ogre_Assimp::AssimpLoaderOptions quiet;
        quiet.params = Ogre_Assimp::AssimpLoaderOptions::LP_QUIET_MODE;

        {
            auto cesium = loader.loadManagedFromResource("CesiumMan.glb", "TestAssets", quiet);
            ASSERT_TRUE(cesium.isOk());
            auto inst = cesium.instantiate(ctx.sceneMgr->getRootSceneNode(), ctx.sceneMgr);
            bool foundSkel = false;
            for(Ogre::Item* item : inst.getItems())
            {
                if(auto* sk = item->getSkeletonInstance())
                {
                    foundSkel = true;
                    auto& anims = sk->getAnimationsNonConst();
                    if(!anims.empty())
                    {
                        anims.front().setEnabled(true);
                        anims.front().addTime(0.25f);
                    }
                }
            }
            ASSERT_TRUE(foundSkel);
            ASSERT_TRUE(ctx.root->renderOneFrame());
        }

        {
            auto brainStem = loader.loadManagedFromResource("BrainStem.glb", "TestAssets", quiet);
            ASSERT_TRUE(brainStem.isOk());
            auto inst = brainStem.instantiate(ctx.sceneMgr->getRootSceneNode(), ctx.sceneMgr);
            ASSERT_TRUE(!inst.getItems().empty());
            ASSERT_TRUE(ctx.root->renderOneFrame());
        }

        // Test loading .glb bytes directly from memory
        Ogre::DataStreamPtr zipStream = rgm.openResource("CesiumMan.glb", "TestAssets");
        ASSERT_TRUE(!zipStream.isNull());
        std::vector<std::uint8_t> glbBytes(zipStream->size());
        if(!glbBytes.empty())
            zipStream->read(glbBytes.data(), glbBytes.size());
        zipStream->close();

        {
            auto memCesium = loader.loadManagedFromMemory(
                glbBytes.data(), glbBytes.size(), "glb", "CesiumManFromMem", quiet);
            ASSERT_TRUE(memCesium.isOk());
            auto inst = memCesium.instantiate(ctx.sceneMgr->getRootSceneNode(), ctx.sceneMgr);
            ASSERT_TRUE(!inst.getItems().empty());
            ASSERT_TRUE(ctx.root->renderOneFrame());
        }

        rgm.destroyResourceGroup("TestAssets");
    }

    void testReferenceDamagedHelmet(OgreAssimpSamples::OgreSampleContext& ctx)
    {
        std::cout << "[Test 8] Reference asset damagedHelmet.gltf + live renderOneFrame()...\n";
        const fs::path helmetPath =
            fs::path(OGRE_ASSIMP_SOURCE_ROOT) / "_scratch" / "Ogre_glTF" / "Media" / "damagedHelmet" / "damagedHelmet.gltf";
        if(!fs::exists(helmetPath))
        {
            std::cout << "  Skipped damagedHelmet.gltf (reference asset not present)\n";
            return;
        }

        Ogre_Assimp::AssimpLoader loader;
        Ogre_Assimp::AssimpLoaderOptions quiet;
        quiet.params = Ogre_Assimp::AssimpLoaderOptions::LP_QUIET_MODE;

        auto helmet = loader.loadManagedFromFileSystem(helmetPath.string(), quiet);
        ASSERT_TRUE(helmet.isOk());
        auto inst = helmet.instantiate(ctx.sceneMgr->getRootSceneNode(), ctx.sceneMgr);
        ASSERT_TRUE(!inst.getItems().empty());
        ASSERT_TRUE(ctx.root->renderOneFrame());
    }

    void testManagedLifetimeAndTexturePooling(OgreAssimpSamples::OgreSampleContext& ctx, const fs::path& workDir)
    {
        std::cout << "[Test 9] ManagedAsset/SceneInstance lifetime + texturePool sharing + clean release...\n";
        const fs::path poolDir = workDir / "pool_test";

        std::vector<std::uint8_t> pngPx(2 * 2 * 4, 200);
        writeBinaryFile(poolDir / "shared_albedo.png", buildMinimalPngBytes(2, 2, pngPx));

        writeTextFile(poolDir / "mat_a.mtl", "newmtl mA\nKd 1 1 1\nmap_Kd shared_albedo.png\n");
        writeTextFile(poolDir / "mat_b.mtl", "newmtl mB\nKd 0.5 0.8 1\nmap_Kd shared_albedo.png\n");

        const char* triBody = "v 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nvt 1 0\nvt 0 1\nvn 0 0 1\nf 1/1/1 2/2/1 3/3/1\n";
        writeTextFile(poolDir / "model_a.obj", std::string("mtllib mat_a.mtl\nusemtl mA\n") + triBody);
        writeTextFile(poolDir / "model_b.obj", std::string("mtllib mat_b.mtl\nusemtl mB\n") + triBody);

        auto* pbs = getPbs();
        ASSERT_TRUE(pbs != nullptr);
        const size_t baselineDatablocks = pbs->getDatablockMap().size();

        Ogre_Assimp::AssimpLoader loader;
        Ogre_Assimp::AssimpLoaderOptions quiet;
        quiet.params = Ogre_Assimp::AssimpLoaderOptions::LP_QUIET_MODE;

        {
            Ogre_Assimp::ManagedAsset assetA = loader.loadManagedFromFileSystem((poolDir / "model_a.obj").string(), quiet);
            Ogre::TextureGpu* texA = nullptr;
            {
                auto instA = assetA.instantiate(ctx.sceneMgr->getRootSceneNode(), ctx.sceneMgr);
                auto* dbA = dynamic_cast<Ogre::HlmsPbsDatablock*>(instA.getItems().front()->getSubItem(0)->getDatablock());
                ASSERT_TRUE(dbA != nullptr);
                texA = dbA->getTexture(Ogre::PBSM_DIFFUSE);
                ASSERT_TRUE(texA != nullptr);

                Ogre_Assimp::ManagedAsset assetB = loader.loadManagedFromFileSystem((poolDir / "model_b.obj").string(), quiet);
                auto instB = assetB.instantiate(ctx.sceneMgr->getRootSceneNode(), ctx.sceneMgr);
                auto* dbB = dynamic_cast<Ogre::HlmsPbsDatablock*>(instB.getItems().front()->getSubItem(0)->getDatablock());
                ASSERT_TRUE(dbB != nullptr);
                Ogre::TextureGpu* texB = dbB->getTexture(Ogre::PBSM_DIFFUSE);
                ASSERT_TRUE(texB == texA);

                ASSERT_TRUE(ctx.root->renderOneFrame());

                // Drop instA + assetA while instB keeps pooled texture alive!
                instA.reset();
                assetA = Ogre_Assimp::ManagedAsset();
                ASSERT_TRUE(ctx.root->renderOneFrame());
            }
        }

        // After both ManagedAssets and SceneInstances go out of scope, datablocks return to baseline
        ASSERT_TRUE(pbs->getDatablockMap().size() == baselineDatablocks);
    }
} // namespace

int main()
{
    try
    {
        const fs::path workDir = fs::path(OGRE_ASSIMP_TEST_BUILD_DIR) / "test_tmp";
        std::error_code ec;
        fs::remove_all(workDir, ec);
        fs::create_directories(workDir);

        OgreAssimpSamples::OgreSampleContext ctx;
        if(!ctx.init("Ogre_Assimp_Tests", true, 256, 256, (workDir / "test_ogre.log").string()))
        {
            std::cerr << "Failed to initialize OgreSampleContext for tests.\n";
            return 1;
        }

        testPluginAndMetadata(ctx);
        testErrorHandling(ctx);
        testMultiMaterialObjAndTextures(ctx, workDir);
        testPlyVertexColorsAndSmoothing(ctx, workDir);
        testPbrGltfFeatures(ctx, workDir);
        testSkinnedAnimatedAndTagPointGltf(ctx, workDir);
        testResourceGroupAndMemoryAssets(ctx);
        testReferenceDamagedHelmet(ctx);
        testManagedLifetimeAndTexturePooling(ctx, workDir);

        ctx.root->unloadPlugin(OGRE_ASSIMP_PLUGIN_PATH);
        ctx.shutdown();
        fs::remove_all(workDir, ec);

        std::cout << "ALL Ogre_Assimp TESTS PASSED!\n";
        return 0;
    }
    catch(const Ogre::Exception& e)
    {
        std::cerr << "Ogre::Exception during tests: " << e.getFullDescription() << '\n';
        return 1;
    }
    catch(const std::exception& e)
    {
        std::cerr << "std::exception during tests: " << e.what() << '\n';
        return 1;
    }
}
