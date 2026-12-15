#include "Ogre_Assimp_materialLoader.hpp"
#include "Ogre_Assimp_common.hpp"

#include <OgreHlms.h>
#include <OgreHlmsManager.h>
#include <OgreHlmsPbsDatablock.h>
#include <OgreRoot.h>

#include <assimp/GltfMaterial.h>
#include <assimp/material.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace Ogre_Assimp
{
    std::atomic<size_t> materialLoader::mNextId{ 1 };

    namespace
    {
        bool tryGetMaterialColor(const aiMaterial* mat,
                                 const char* key,
                                 unsigned int type,
                                 unsigned int idx,
                                 aiColor4D& outColor)
        {
            if(!mat)
                return false;

            if(mat->Get(key, type, idx, outColor) == AI_SUCCESS)
                return true;

            aiColor3D c3;
            if(mat->Get(key, type, idx, c3) == AI_SUCCESS)
            {
                outColor = aiColor4D(c3.r, c3.g, c3.b, 1.0f);
                return true;
            }
            return false;
        }

        bool tryGetMaterialFloat(const aiMaterial* mat,
                                 const char* key,
                                 unsigned int type,
                                 unsigned int idx,
                                 float& outVal)
        {
            if(!mat)
                return false;
            ai_real realVal = 0;
            if(mat->Get(key, type, idx, realVal) == AI_SUCCESS)
            {
                outVal = static_cast<float>(realVal);
                return true;
            }
            return false;
        }

        bool tryGetMaterialInt(const aiMaterial* mat,
                               const char* key,
                               unsigned int type,
                               unsigned int idx,
                               int& outVal)
        {
            if(!mat)
                return false;
            if(mat->Get(key, type, idx, outVal) == AI_SUCCESS)
                return true;
            bool boolVal = false;
            if(mat->Get(key, type, idx, boolVal) == AI_SUCCESS)
            {
                outVal = boolVal ? 1 : 0;
                return true;
            }
            return false;
        }
    } // namespace

    materialLoader::materialLoader(textureImporter& texImporter, bool quietMode)
        : mTextureImporter(texImporter)
        , mQuietMode(quietMode)
        , mId(mNextId.fetch_add(1))
    {
    }

    Ogre::HlmsPbs* materialLoader::getHlmsPbs() const
    {
        auto* root = Ogre::Root::getSingletonPtr();
        if(!root)
            return nullptr;
        auto* hlmsMgr = root->getHlmsManager();
        if(!hlmsMgr)
            return nullptr;
        auto* hlms = hlmsMgr->getHlms(Ogre::HLMS_PBS);
        return dynamic_cast<Ogre::HlmsPbs*>(hlms);
    }

    std::string materialLoader::makeUniqueDatablockName(const std::string& baseName) const
    {
        auto* pbs = getHlmsPbs();
        std::string candidate = baseName;
        if(!pbs)
            return candidate;

        unsigned int suffix = 1;
        while(pbs->getDatablock(Ogre::IdString(candidate)) != nullptr)
        {
            candidate = baseName + "_dup" + std::to_string(suffix++);
        }
        return candidate;
    }

    void materialLoader::bindTextureSlot(Ogre::HlmsPbsDatablock* datablock,
                                         const TextureBinding& binding,
                                         Ogre::PbsTextureTypes pbsType)
    {
        if(!datablock || !binding.texture)
            return;

        datablock->setTexture(pbsType, binding.texture, &binding.sampler);
        if(pbsType < Ogre::NUM_PBSM_SOURCES)
        {
            const Ogre::uint8 uvIdx = static_cast<Ogre::uint8>(std::min<unsigned int>(binding.uvIndex, 7u));
            datablock->setTextureUvSource(pbsType, uvIdx);
        }
    }

    void materialLoader::loadMaterials(const aiScene* scene)
    {
        mMaterialDatablocks.clear();
        mMaterialDatablockNames.clear();
        mMaterialHasNormalMap.clear();
        mAssignedDatablocks.clear();
        mAdaptedClones.clear();
        mAdaptedCloneNames.clear();
        mFallbackDatablock = nullptr;
        mFallbackDatablockName.clear();

        if(!scene)
            return;

        if(scene->mNumMaterials == 0)
        {
            Ogre::HlmsDatablock* fallback = createFallbackDatablock();
            if(fallback)
                mAssignedDatablocks.push_back(fallback);
            return;
        }

        mMaterialDatablocks.resize(scene->mNumMaterials, nullptr);
        mMaterialDatablockNames.resize(scene->mNumMaterials);
        mMaterialHasNormalMap.resize(scene->mNumMaterials, false);

        for(unsigned int i = 0; i < scene->mNumMaterials; ++i)
        {
            const aiMaterial* mat = scene->mMaterials[i];
            Ogre::HlmsDatablock* db = createMaterialDatablock(mat, i);
            mMaterialDatablocks[i] = db;
            if(db)
                mAssignedDatablocks.push_back(db);
        }
    }

    Ogre::HlmsDatablock* materialLoader::createFallbackDatablock()
    {
        if(mFallbackDatablock)
            return mFallbackDatablock;

        auto* pbs = getHlmsPbs();
        if(!pbs)
            return nullptr;

        const std::string dbName = makeUniqueDatablockName(
            "Assimp_mat_" + std::to_string(mId) + "_default");
        auto* rawDb = pbs->createDatablock(
            Ogre::IdString(dbName),
            dbName,
            Ogre::HlmsMacroblock(),
            Ogre::HlmsBlendblock(),
            Ogre::HlmsParamVec());
        auto* pbsDb = dynamic_cast<Ogre::HlmsPbsDatablock*>(rawDb);
        if(pbsDb)
        {
            pbsDb->setWorkflow(Ogre::HlmsPbsDatablock::MetallicWorkflow);
            pbsDb->setDiffuse(Ogre::Vector3(0.8f, 0.8f, 0.8f));
            pbsDb->setMetalness(0.0f);
            pbsDb->setRoughness(0.6f);
        }

        if(rawDb)
            mCreatedDatablocks.push_back(rawDb->getName());
        mFallbackDatablock = rawDb;
        mFallbackDatablockName = dbName;
        return mFallbackDatablock;
    }

    Ogre::HlmsDatablock* materialLoader::createMaterialDatablock(const aiMaterial* mat,
                                                                 unsigned int materialIndex)
    {
        auto* pbs = getHlmsPbs();
        if(!pbs)
        {
            OgreLogError("HlmsPbs is not registered in Ogre::HlmsManager; cannot create material datablock.");
            return nullptr;
        }

        if(!mat)
            return createFallbackDatablock();

        aiString aiName;
        std::string rawMatName = "material";
        if(mat->Get(AI_MATKEY_NAME, aiName) == AI_SUCCESS && aiName.length > 0)
            rawMatName = aiName.C_Str();

        const std::string baseName =
            "Assimp_mat_" + std::to_string(mId) + "_" + std::to_string(materialIndex) + "_" + sanitizeName(rawMatName);
        const std::string dbName = makeUniqueDatablockName(baseName);

        Ogre::HlmsDatablock* rawDb = pbs->createDatablock(
            Ogre::IdString(dbName),
            dbName,
            Ogre::HlmsMacroblock(),
            Ogre::HlmsBlendblock(),
            Ogre::HlmsParamVec());
        if(!rawDb)
            return nullptr;

        mCreatedDatablocks.push_back(rawDb->getName());
        if(materialIndex < mMaterialDatablockNames.size())
            mMaterialDatablockNames[materialIndex] = dbName;
        auto* datablock = dynamic_cast<Ogre::HlmsPbsDatablock*>(rawDb);
        if(!datablock)
            return rawDb;

        int shadingModel = aiShadingMode_Gouraud;
        tryGetMaterialInt(mat, AI_MATKEY_SHADING_MODEL, shadingModel);

        int gltfUnlit = 0;
        tryGetMaterialInt(mat, "$mat.gltf.unlit", 0, 0, gltfUnlit);
        const bool isUnlit = (shadingModel == aiShadingMode_Unlit) || (gltfUnlit != 0);

        aiColor4D baseColor(1.0f, 1.0f, 1.0f, 1.0f);
        const bool hasBaseColorFactor =
            tryGetMaterialColor(mat, AI_MATKEY_BASE_COLOR, baseColor) ||
            tryGetMaterialColor(mat, AI_MATKEY_COLOR_DIFFUSE, baseColor);

        float metalness = 0.0f;
        const bool hasMetallicFactor = tryGetMaterialFloat(mat, AI_MATKEY_METALLIC_FACTOR, metalness);
        float roughness = 0.5f;
        const bool hasRoughnessFactor = tryGetMaterialFloat(mat, AI_MATKEY_ROUGHNESS_FACTOR, roughness);
        float glossiness = 1.0f;
        const bool hasGlossinessFactor = tryGetMaterialFloat(mat, AI_MATKEY_GLOSSINESS_FACTOR, glossiness);

        const bool hasGltfMrTex = textureImporter::hasMaterialTexture(mat, aiTextureType_GLTF_METALLIC_ROUGHNESS);
        const bool hasMetalTex = textureImporter::hasMaterialTexture(mat, aiTextureType_METALNESS);
        const bool hasRoughTex = textureImporter::hasMaterialTexture(mat, aiTextureType_DIFFUSE_ROUGHNESS);
        const bool hasBaseColorTex = textureImporter::hasMaterialTexture(mat, aiTextureType_BASE_COLOR);

        const bool isMetallicWorkflow = !isUnlit && !hasGlossinessFactor &&
                                        (hasMetallicFactor || hasRoughnessFactor || hasGltfMrTex ||
                                         hasMetalTex || hasRoughTex || hasBaseColorTex ||
                                         shadingModel == aiShadingMode_PBR_BRDF);

        // Alpha mode / opacity handling metadata
        aiString alphaMode;
        const bool hasAlphaMode = (mat->Get(AI_MATKEY_GLTF_ALPHAMODE, alphaMode) == AI_SUCCESS);
        const std::string alphaModeStr = hasAlphaMode ? std::string(alphaMode.C_Str()) : std::string();

        float alphaCutoff = 0.5f;
        tryGetMaterialFloat(mat, AI_MATKEY_GLTF_ALPHACUTOFF, alphaCutoff);

        float opacity = 1.0f;
        const bool hasOpacity = tryGetMaterialFloat(mat, AI_MATKEY_OPACITY, opacity);

        auto loadBaseColorTexture = [&]() -> TextureBinding {
            TextureBinding b = mTextureImporter.loadMaterialTexture(
                mat, aiTextureType_BASE_COLOR, 0, Ogre::PBSM_DIFFUSE);
            if(!b.texture)
            {
                b = mTextureImporter.loadMaterialTexture(
                    mat, aiTextureType_DIFFUSE, 0, Ogre::PBSM_DIFFUSE);
            }
            return b;
        };

        if(isUnlit)
        {
            datablock->setWorkflow(Ogre::HlmsPbsDatablock::SpecularWorkflow);
            datablock->setDiffuse(Ogre::Vector3::ZERO);
            datablock->setSpecular(Ogre::Vector3::ZERO);
            datablock->setRoughness(1.0f);
            datablock->setEmissive(Ogre::Vector3(baseColor.r, baseColor.g, baseColor.b));

            TextureBinding unlitEmissive = mTextureImporter.loadMaterialTexture(
                mat, aiTextureType_BASE_COLOR, 0, Ogre::PBSM_EMISSIVE);
            if(!unlitEmissive.texture)
            {
                unlitEmissive = mTextureImporter.loadMaterialTexture(
                    mat, aiTextureType_DIFFUSE, 0, Ogre::PBSM_EMISSIVE);
            }
            bindTextureSlot(datablock, unlitEmissive, Ogre::PBSM_EMISSIVE);

            // Also bind diffuse map when alpha testing/blending needs diffuse texture alpha;
            // kD is ZERO so diffuse lighting contributes 0 while texture alpha works cleanly.
            if(alphaModeStr == "MASK" || alphaModeStr == "BLEND" ||
               (hasOpacity && opacity < 0.999f) ||
               textureImporter::hasMaterialTexture(mat, aiTextureType_OPACITY))
            {
                TextureBinding alphaSource = loadBaseColorTexture();
                if(!alphaSource.texture)
                {
                    alphaSource = mTextureImporter.loadMaterialTexture(
                        mat, aiTextureType_OPACITY, 0, Ogre::PBSM_DIFFUSE);
                }
                bindTextureSlot(datablock, alphaSource, Ogre::PBSM_DIFFUSE);
            }
        }
        else if(isMetallicWorkflow)
        {
            datablock->setWorkflow(Ogre::HlmsPbsDatablock::MetallicWorkflow);
            datablock->setDiffuse(Ogre::Vector3(baseColor.r, baseColor.g, baseColor.b));

            TextureBinding baseTex = loadBaseColorTexture();
            bindTextureSlot(datablock, baseTex, Ogre::PBSM_DIFFUSE);

            if(!hasMetallicFactor)
                metalness = (hasGltfMrTex || hasMetalTex) ? 1.0f : 0.0f;
            if(!hasRoughnessFactor)
                roughness = (hasGltfMrTex || hasRoughTex) ? 1.0f : 0.5f;

            datablock->setMetalness(std::clamp(metalness, 0.0f, 1.0f));
            datablock->setRoughness(std::clamp(roughness, 0.02f, 1.0f));

            if(hasGltfMrTex)
            {
                // glTF metallicRoughness texture: G (channel 1) = roughness, B (channel 2) = metalness
                TextureBinding roughTex = mTextureImporter.loadMaterialTexture(
                    mat, aiTextureType_GLTF_METALLIC_ROUGHNESS, 0, Ogre::PBSM_ROUGHNESS, 1);
                bindTextureSlot(datablock, roughTex, Ogre::PBSM_ROUGHNESS);

                TextureBinding metalTex = mTextureImporter.loadMaterialTexture(
                    mat, aiTextureType_GLTF_METALLIC_ROUGHNESS, 0, Ogre::PBSM_METALLIC, 2);
                bindTextureSlot(datablock, metalTex, Ogre::PBSM_METALLIC);
            }
            else
            {
                if(hasRoughTex)
                {
                    TextureBinding roughTex = mTextureImporter.loadMaterialTexture(
                        mat, aiTextureType_DIFFUSE_ROUGHNESS, 0, Ogre::PBSM_ROUGHNESS, 0);
                    bindTextureSlot(datablock, roughTex, Ogre::PBSM_ROUGHNESS);
                }
                if(hasMetalTex)
                {
                    TextureBinding metalTex = mTextureImporter.loadMaterialTexture(
                        mat, aiTextureType_METALNESS, 0, Ogre::PBSM_METALLIC, 0);
                    bindTextureSlot(datablock, metalTex, Ogre::PBSM_METALLIC);
                }
            }
        }
        else
        {
            // Specular / Glossiness or Classic Phong/Lambert
            datablock->setWorkflow(Ogre::HlmsPbsDatablock::SpecularWorkflow);

            if(!hasBaseColorFactor)
                baseColor = aiColor4D(1.0f, 1.0f, 1.0f, 1.0f);
            datablock->setDiffuse(Ogre::Vector3(baseColor.r, baseColor.g, baseColor.b));

            TextureBinding diffTex = loadBaseColorTexture();
            bindTextureSlot(datablock, diffTex, Ogre::PBSM_DIFFUSE);

            aiColor4D specColor(0.0f, 0.0f, 0.0f, 1.0f);
            const bool hasSpecColor = tryGetMaterialColor(mat, AI_MATKEY_COLOR_SPECULAR, specColor);
            const bool hasSpecTex = textureImporter::hasMaterialTexture(mat, aiTextureType_SPECULAR);
            if(hasSpecColor)
                datablock->setSpecular(Ogre::Vector3(specColor.r, specColor.g, specColor.b));
            else if(hasSpecTex || hasGlossinessFactor)
                datablock->setSpecular(Ogre::Vector3(1.0f, 1.0f, 1.0f));
            else
                datablock->setSpecular(Ogre::Vector3(0.04f, 0.04f, 0.04f));

            if(hasSpecTex)
            {
                TextureBinding specTex = mTextureImporter.loadMaterialTexture(
                    mat, aiTextureType_SPECULAR, 0, Ogre::PBSM_SPECULAR);
                bindTextureSlot(datablock, specTex, Ogre::PBSM_SPECULAR);
            }

            if(hasGlossinessFactor)
            {
                datablock->setRoughness(std::clamp(1.0f - glossiness, 0.02f, 1.0f));
            }
            else
            {
                float shininess = 0.0f;
                if(tryGetMaterialFloat(mat, AI_MATKEY_SHININESS, shininess) && shininess >= 0.0f)
                {
                    const float convertedRough = std::sqrt(2.0f / (shininess + 2.0f));
                    datablock->setRoughness(std::clamp(convertedRough, 0.04f, 1.0f));
                }
                else
                {
                    datablock->setRoughness(0.7f);
                }
            }

            if(textureImporter::hasMaterialTexture(mat, aiTextureType_SHININESS))
            {
                TextureBinding shinyTex = mTextureImporter.loadMaterialTexture(
                    mat, aiTextureType_SHININESS, 0, Ogre::PBSM_ROUGHNESS, 0, true);
                bindTextureSlot(datablock, shinyTex, Ogre::PBSM_ROUGHNESS);
            }
        }

        // Normal map (supported for all lit materials)
        if(!isUnlit)
        {
            TextureBinding normalTex = mTextureImporter.loadMaterialTexture(
                mat, aiTextureType_NORMALS, 0, Ogre::PBSM_NORMAL);
            if(!normalTex.texture)
            {
                normalTex = mTextureImporter.loadMaterialTexture(
                    mat, aiTextureType_NORMAL_CAMERA, 0, Ogre::PBSM_NORMAL);
            }
            if(normalTex.texture)
            {
                bindTextureSlot(datablock, normalTex, Ogre::PBSM_NORMAL);
                mMaterialHasNormalMap[materialIndex] = true;

                float normalScale = 1.0f;
                if(tryGetMaterialFloat(mat, AI_MATKEY_GLTF_TEXTURE_SCALE(aiTextureType_NORMALS, 0), normalScale))
                {
                    datablock->setNormalMapWeight(normalScale);
                }
            }
        }

        // Emissive (non-unlit materials)
        if(!isUnlit)
        {
            aiColor4D emissiveColor(0.0f, 0.0f, 0.0f, 1.0f);
            const bool hasEmissiveColor = tryGetMaterialColor(mat, AI_MATKEY_COLOR_EMISSIVE, emissiveColor);
            float emissiveIntensity = 1.0f;
            tryGetMaterialFloat(mat, AI_MATKEY_EMISSIVE_INTENSITY, emissiveIntensity);

            TextureBinding emissiveTex = mTextureImporter.loadMaterialTexture(
                mat, aiTextureType_EMISSIVE, 0, Ogre::PBSM_EMISSIVE);
            if(!emissiveTex.texture)
            {
                emissiveTex = mTextureImporter.loadMaterialTexture(
                    mat, aiTextureType_EMISSION_COLOR, 0, Ogre::PBSM_EMISSIVE);
            }

            if(emissiveTex.texture)
            {
                bindTextureSlot(datablock, emissiveTex, Ogre::PBSM_EMISSIVE);
                if(!hasEmissiveColor)
                    emissiveColor = aiColor4D(1.0f, 1.0f, 1.0f, 1.0f);
            }

            if(hasEmissiveColor || emissiveTex.texture)
            {
                datablock->setEmissive(Ogre::Vector3(
                    emissiveColor.r * emissiveIntensity,
                    emissiveColor.g * emissiveIntensity,
                    emissiveColor.b * emissiveIntensity));
            }
        }

        // Clear coat
        if(!isUnlit)
        {
            float clearCoat = 0.0f;
            if(tryGetMaterialFloat(mat, AI_MATKEY_CLEARCOAT_FACTOR, clearCoat) && clearCoat > 0.0f)
            {
                datablock->setClearCoat(std::clamp(clearCoat, 0.0f, 1.0f));
                float clearCoatRoughness = 0.0f;
                tryGetMaterialFloat(mat, AI_MATKEY_CLEARCOAT_ROUGHNESS_FACTOR, clearCoatRoughness);
                datablock->setClearCoatRoughness(std::clamp(clearCoatRoughness, 0.02f, 1.0f));
            }
        }

        const float resolvedAlpha = [&]() -> float {
            if(hasAlphaMode)
                return std::clamp(hasBaseColorFactor ? baseColor.a : opacity, 0.0f, 1.0f);
            if(hasBaseColorFactor && hasOpacity && std::abs(baseColor.a - opacity) < 1e-4f)
                return std::clamp(opacity, 0.0f, 1.0f);
            return std::clamp(baseColor.a * opacity, 0.0f, 1.0f);
        }();

        // Alpha / transparency
        if(alphaModeStr == "MASK")
        {
            datablock->setAlphaTest(Ogre::CMPF_GREATER_EQUAL);
            datablock->setAlphaTestThreshold(std::clamp(alphaCutoff, 0.0f, 1.0f));
        }
        else if(alphaModeStr == "BLEND")
        {
            datablock->setTransparency(resolvedAlpha, Ogre::HlmsPbsDatablock::Transparent, true);
        }
        else if(alphaModeStr != "OPAQUE")
        {
            const bool hasOpacityTex = textureImporter::hasMaterialTexture(mat, aiTextureType_OPACITY);
            if(resolvedAlpha < 0.999f || hasOpacityTex)
            {
                if(hasOpacityTex && !datablock->getTexture(Ogre::PBSM_DIFFUSE))
                {
                    TextureBinding opacityTex = mTextureImporter.loadMaterialTexture(
                        mat, aiTextureType_OPACITY, 0, Ogre::PBSM_DIFFUSE);
                    bindTextureSlot(datablock, opacityTex, Ogre::PBSM_DIFFUSE);
                }
                datablock->setTransparency(resolvedAlpha, Ogre::HlmsPbsDatablock::Transparent, true);
            }
        }

        // Two-sided culling / lighting
        int twoSided = 0;
        if(tryGetMaterialInt(mat, AI_MATKEY_TWOSIDED, twoSided) && twoSided != 0)
        {
            datablock->setTwoSidedLighting(true);
        }

        OgreLogInfo("Created HlmsPbsDatablock '" + dbName + "'", mQuietMode);
        return rawDb;
    }

    Ogre::HlmsDatablock* materialLoader::getDatablock(unsigned int materialIndex) const
    {
        if(materialIndex < mMaterialDatablocks.size() && mMaterialDatablocks[materialIndex])
            return mMaterialDatablocks[materialIndex];
        return mFallbackDatablock;
    }

    bool materialLoader::materialHasNormalMap(unsigned int materialIndex) const
    {
        if(materialIndex < mMaterialHasNormalMap.size())
            return mMaterialHasNormalMap[materialIndex];
        return false;
    }

    Ogre::HlmsDatablock* materialLoader::getDatablockForMesh(unsigned int materialIndex,
                                                              bool supportsNormalMap,
                                                              unsigned int availableUvChannels)
    {
        Ogre::HlmsDatablock* origDb = getDatablock(materialIndex);
        auto* origPbs = dynamic_cast<Ogre::HlmsPbsDatablock*>(origDb);
        if(!origDb || !origPbs)
            return origDb;

        std::vector<Ogre::PbsTextureTypes> slotsToClear;
        for(int s = 0; s < Ogre::NUM_PBSM_SOURCES; ++s)
        {
            const auto slot = static_cast<Ogre::PbsTextureTypes>(s);
            if(!origPbs->getTexture(slot))
                continue;
            const bool normalUnsupported = (!supportsNormalMap && slot == Ogre::PBSM_NORMAL);
            const bool uvUnsupported =
                (availableUvChannels == 0) ||
                (origPbs->getTextureUvSource(slot) >= availableUvChannels);
            if(normalUnsupported || uvUnsupported)
                slotsToClear.push_back(slot);
        }

        if(slotsToClear.empty())
            return origDb;

        const std::string key = std::to_string(materialIndex) + "_" +
                                (supportsNormalMap ? "1" : "0") + "_" +
                                std::to_string(availableUvChannels);
        auto found = mAdaptedClones.find(key);
        if(found != mAdaptedClones.end())
            return found->second;

        const std::string baseOrig =
            (materialIndex < mMaterialDatablockNames.size() && !mMaterialDatablockNames[materialIndex].empty())
                ? mMaterialDatablockNames[materialIndex]
                : ("Assimp_mat_" + std::to_string(mId) + "_" + std::to_string(materialIndex));
        const std::string cloneBase =
            baseOrig + (!supportsNormalMap ? "_noNormalMap" : "") + "_uv" + std::to_string(availableUvChannels);
        const std::string cloneName = makeUniqueDatablockName(cloneBase);

        Ogre::HlmsDatablock* cloned = origDb->clone(cloneName);
        if(!cloned)
            return origDb;

        mCreatedDatablocks.push_back(cloned->getName());
        if(auto* clonePbs = dynamic_cast<Ogre::HlmsPbsDatablock*>(cloned))
        {
            for(Ogre::PbsTextureTypes slot : slotsToClear)
                clonePbs->setTexture(slot, static_cast<Ogre::TextureGpu*>(nullptr));
        }

        mAdaptedClones[key] = cloned;
        mAdaptedCloneNames[key] = cloneName;
        return cloned;
    }

    Ogre::HlmsDatablock* materialLoader::getDatablockWithoutNormalMap(unsigned int materialIndex)
    {
        return getDatablockForMesh(materialIndex, false, 8u);
    }

    std::string materialLoader::getDatablockName(unsigned int materialIndex) const
    {
        if(materialIndex < mMaterialDatablockNames.size() && !mMaterialDatablockNames[materialIndex].empty())
            return mMaterialDatablockNames[materialIndex];
        return mFallbackDatablockName;
    }

    std::string materialLoader::getDatablockNameForMesh(unsigned int materialIndex,
                                                        bool supportsNormalMap,
                                                        unsigned int availableUvChannels)
    {
        Ogre::HlmsDatablock* db = getDatablockForMesh(materialIndex, supportsNormalMap, availableUvChannels);
        if(db == getDatablock(materialIndex))
            return getDatablockName(materialIndex);

        const std::string key = std::to_string(materialIndex) + "_" +
                                (supportsNormalMap ? "1" : "0") + "_" +
                                std::to_string(availableUvChannels);
        auto it = mAdaptedCloneNames.find(key);
        if(it != mAdaptedCloneNames.end())
            return it->second;
        return getDatablockName(materialIndex);
    }

    std::string materialLoader::getDatablockNameWithoutNormalMap(unsigned int materialIndex)
    {
        return getDatablockNameForMesh(materialIndex, false, 8u);
    }

    Ogre::HlmsDatablock* materialLoader::getDatablockByIndex(size_t index) const
    {
        if(index < mAssignedDatablocks.size())
            return mAssignedDatablocks[index];
        return nullptr;
    }

    void materialLoader::releaseCreatedDatablocksSince(size_t keepCount)
    {
        if(keepCount >= mCreatedDatablocks.size())
            return;

        if(auto* pbs = getHlmsPbs())
        {
            for(size_t i = mCreatedDatablocks.size(); i > keepCount; --i)
            {
                const Ogre::IdString id = mCreatedDatablocks[i - 1];
                if(pbs->getDatablock(id) != nullptr)
                {
                    pbs->destroyDatablock(id);
                }
            }
        }

        mCreatedDatablocks.resize(keepCount);
        if(keepCount == 0)
        {
            mMaterialDatablocks.clear();
            mMaterialDatablockNames.clear();
            mMaterialHasNormalMap.clear();
            mAssignedDatablocks.clear();
            mAdaptedClones.clear();
            mAdaptedCloneNames.clear();
            mFallbackDatablock = nullptr;
            mFallbackDatablockName.clear();
        }
    }

    void materialLoader::releaseAllDatablocks()
    {
        releaseCreatedDatablocksSince(0);
    }
} // namespace Ogre_Assimp
