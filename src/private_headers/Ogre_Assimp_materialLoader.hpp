#pragma once

#include "Ogre_Assimp_textureImporter.hpp"

#include <OgreHlmsDatablock.h>
#include <OgreHlmsPbs.h>
#include <OgreIdString.h>

#include <assimp/scene.h>

#include <atomic>
#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

namespace Ogre_Assimp
{
    class materialLoader
    {
    public:
        materialLoader(textureImporter& texImporter, bool quietMode = false);

        void setQuietMode(bool quietMode) { mQuietMode = quietMode; }
        void setSourceName(const std::string& sourceName) { mSourceName = sourceName; }

        size_t getImportId() const { return mId; }

        void loadMaterials(const aiScene* scene);

        Ogre::HlmsDatablock* getDatablock(unsigned int materialIndex) const;
        Ogre::HlmsDatablock* getDatablockWithoutNormalMap(unsigned int materialIndex);
        Ogre::HlmsDatablock* getDatablockForMesh(unsigned int materialIndex,
                                                 bool supportsNormalMap,
                                                 unsigned int availableUvChannels);
        std::string getDatablockName(unsigned int materialIndex) const;
        std::string getDatablockNameWithoutNormalMap(unsigned int materialIndex);
        std::string getDatablockNameForMesh(unsigned int materialIndex,
                                            bool supportsNormalMap,
                                            unsigned int availableUvChannels);
        bool materialHasNormalMap(unsigned int materialIndex) const;

        Ogre::HlmsDatablock* getDatablockByIndex(size_t index) const;
        size_t getDatablockCount() const { return mAssignedDatablocks.size(); }

        size_t getCreatedDatablockCount() const { return mCreatedDatablocks.size(); }
        void releaseCreatedDatablocksSince(size_t keepCount);
        void releaseAllDatablocks();

    private:
        Ogre::HlmsPbs* getHlmsPbs() const;
        std::string makeUniqueDatablockName(const std::string& baseName) const;
        Ogre::HlmsDatablock* createMaterialDatablock(const aiMaterial* mat, unsigned int materialIndex);
        Ogre::HlmsDatablock* createFallbackDatablock();
        void bindTextureSlot(Ogre::HlmsPbsDatablock* datablock,
                             const TextureBinding& binding,
                             Ogre::PbsTextureTypes pbsType);

        textureImporter& mTextureImporter;
        bool mQuietMode = false;
        std::string mSourceName;
        size_t mId = 0;

        static std::atomic<size_t> mNextId;

        std::vector<Ogre::HlmsDatablock*> mMaterialDatablocks;
        std::vector<std::string> mMaterialDatablockNames;
        std::vector<bool> mMaterialHasNormalMap;
        std::vector<Ogre::HlmsDatablock*> mAssignedDatablocks;
        std::unordered_map<std::string, Ogre::HlmsDatablock*> mAdaptedClones;
        std::unordered_map<std::string, std::string> mAdaptedCloneNames;
        Ogre::HlmsDatablock* mFallbackDatablock = nullptr;
        std::string mFallbackDatablockName;
        std::vector<Ogre::IdString> mCreatedDatablocks;
    };
} // namespace Ogre_Assimp
